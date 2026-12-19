// Run with node tests/live_sync_test.js. Exercise the embedded Max logic with a fake Live Set.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const vm = require('node:vm');
const source = fs.readFileSync(__dirname + '/../MaxForLive/companion.js', 'utf8');
const device = fs.readFileSync(__dirname + '/../MaxForLive/MUVMNT Live Sync.amxd');
assert.equal(device.readUInt32LE(28), device.length - 32);
const patch = JSON.parse(device.subarray(32, -1)).patcher;
assert.equal(patch.boxes.find(b => b.box.maxclass === 'v8.codebox').box.code, source);
assert.equal(patch.boxes.filter(b => b.box.text?.startsWith('live.remote~')).length, 32);

const lfo = (param, delay = 0) => ({class_name:'PluginDevice', class_display_name:'MUVMNT LFO',
                                  parameters:[param], latency_in_samples:delay});
const model = {
    100:{is_active:1}, 101:{tracks:[1, 2]},
    1:{devices:[3, 4, 5, 6]}, 2:{devices:[7]}, 3:{latency_in_samples:441},
    4:lfo(14, 882), 5:{can_have_chains:1, chains:[8, 9], latency_in_samples:110},
    6:lfo(16), 7:lfo(17), 8:{devices:[10, 11]}, 9:{devices:[12]},
    10:{latency_in_samples:110}, 11:lfo(18), 12:lfo(19),
    14:{original_name:'MUVMNT PDC'}, 16:{original_name:'MUVMNT PDC'},
    17:{original_name:'Phase Offset'}, 18:{original_name:'MUVMNT PDC'},
    19:{original_name:'MUVMNT PDC'}
};
const events = [];
const context = vm.createContext({
    LiveAPI: class {
        constructor(callback, path) { this.id = path === 'this_device' ? 100 : path === 'live_set' ? 101 : 0; }
        get(key) { return model[this.id][key]; }
        set(key, v) { model[this.id][key] = v; }
        getstring(key) { return String(this.get(key)); }
    },
    Task: class { constructor(f) { this.run = f; } cancel() {} schedule() {} },
    outlet(...args) { events.push(args); }
});
vm.runInContext(source, context);
const scan = () => {
    events.length = 0;
    context.scan();
    return events.filter(e => e[0] < 2);
};
const values = () => scan().filter(e => e[0] === 1).map(e => e[2]*1048576);
assert.deepEqual(values(), [441, 1433, 1323, 1433]);
// A group chain starts after its slowest child (300 vs 700 samples here); unchanged targets send nothing.
model[101].tracks = [1, 2, 20, 21, 22];
model[1].group_track = 0;
Object.assign(model, {
    20:{is_foldable:1, devices:[23, 24]}, 21:{group_track:20, devices:[25]}, 22:{group_track:20, devices:[26]},
    23:lfo(27), 24:{latency_in_samples:50}, 25:{latency_in_samples:300}, 26:{latency_in_samples:700},
    27:{original_name:'MUVMNT PDC'}
});
assert.deepEqual(values(), [700]);
// A return starts after the slowest track in the Set (here the 1433 samples of track 1), send levels ignored.
model[101].return_tracks = [30];
Object.assign(model, {30:{devices:[31]}, 31:lfo(32), 32:{original_name:'MUVMNT PDC'}});
assert.deepEqual(values(), [1433]);
model[101].return_tracks = [];
model[101].tracks = [1, 2];
assert.deepEqual(scan(), [[0, 4, 0], [0, 5, 0]]);
assert.deepEqual(scan(), []);
model[3].latency_in_samples = 0;
assert.deepEqual(values(), [0, 992, 882, 992]);
model[1].devices = [6, 4];
assert.deepEqual(scan(), [[0, 1, 0], [0, 2, 0], [1, 3, 0]]);
model[100].is_active = 0;
model[14].is_enabled = 1;
model[14].value = 0.125;
assert.deepEqual(scan(), [[0, 0, 0], [0, 3, 0]]);
vm.runInContext('reset.run()', context);
assert.equal(model[14].value, 0);
model[100].is_active = 1;
model[1].devices = [3, 4];
delete model[3].latency_in_samples;
assert.deepEqual(scan(), []);
assert.equal(events[0][2], 'Correction paused');
console.log('Live Sync patch, routing, latency updates, release and fallback passed');
