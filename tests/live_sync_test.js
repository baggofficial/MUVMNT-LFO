// Run with node tests/live_sync_test.js. Exercise the embedded Max logic with a fake Live Set and fake plug-in instances.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const vm = require('node:vm');
const source = fs.readFileSync(__dirname + '/../MaxForLive/companion.js', 'utf8');
const device = fs.readFileSync(__dirname + '/../MaxForLive/MUVMNT Live Sync.amxd');
assert.equal(device.readUInt32LE(28), device.length - 32);
const patch = JSON.parse(device.subarray(32, -1)).patcher;
assert.equal(patch.boxes.find(b => b.box.maxclass === 'v8.codebox').box.code, source);
const texts = patch.boxes.map(b => b.box.text).filter(Boolean);
assert.ok(texts.includes('udpsend 127.0.0.1 47431'));
assert.ok(texts.some(t => t.startsWith('udpreceive 47432')));
assert.ok(!texts.some(t => t.startsWith('live.remote~')));

const lfo = (delay = 0) => ({class_name:'PluginDevice', class_display_name:'MUVMNT LFO', latency_in_samples:delay, is_active:1});
const bytes = text => [...text].map(c => c.charCodeAt(0));

// A fake Live Set plus fake plug-ins. plugins: instance id -> {device, own, probe, pdc}.
function world(model, plugins) {
    const sent = [];
    let clock = 1000;
    const state = {model, plugins, sent, ports: [], ignoreProbes: false};
    const context = vm.createContext({
        LiveAPI: class {
            constructor(callback, path) { this.id = path === 'this_device' ? 100 : path === 'live_set' ? 101 : 0; }
            get(key) { return model[this.id][key]; }
            set(key, v) { model[this.id][key] = v; }
            getstring(key) { return String(this.get(key)); }
        },
        Task: class { constructor(f) { this.run = f; } cancel() {} schedule() {} },
        Date: {now: () => clock},
        outlet(port, ...args) {
            if (port === 2) state.status = args[1];
            if (port === 3) state.detail = args[1];
            if (port === 1) state.ports.push(args[0] + ' ' + args[1]);
            if (port !== 0) return;
            assert.equal(args[0], 'rawbytes');
            const text = String.fromCharCode(...args.slice(1));
            sent.push(text);
            const words = text.split(' ');
            if (words[1] === 'who') for (const id of Object.keys(plugins)) hello(id);
            else if (words[1] === 'probe') {
                const p = plugins[words[2]];
                if (p && !state.ignoreProbes) { p.probe = Number(words[3]); model[p.device].latency_in_samples = p.probe; }
            } else if (words[1] === 'end') {
                for (const [id, p] of Object.entries(plugins))
                    if (words[2] === '0' || words[2] === id) { p.probe = null; model[p.device].latency_in_samples = p.own; }
            } else if (words[1] === 'pdc') plugins[words[2]].pdc = Number(words[3]);
        }
    });
    const hello = id => context.rawbytes(...bytes(`mvl hello ${id} ${plugins[id].own}`));
    vm.runInContext(source, context);
    state.context = context;
    state.advance = ms => { clock += ms; };
    // run a scan, then probe polls until the probe has finished (or a limit is reached), then scan again
    state.settle = (limit = 400) => {
        context.scan();
        for (let i = 0; i < limit && vm.runInContext('probeRun !== null', context); ++i) { clock += 50; context.poll(); }
        context.scan();
    };
    return state;
}

function chainModel() {
    return {
        100:{is_active:1}, 101:{tracks:[1, 2], return_tracks:[], is_playing:0},
        1:{devices:[3, 4, 5, 6]}, 2:{devices:[7]}, 3:{latency_in_samples:441},
        4:lfo(882), 5:{can_have_chains:1, chains:[8, 9], latency_in_samples:110},
        6:lfo(), 7:lfo(), 8:{devices:[10, 11]}, 9:{devices:[12]},
        10:{latency_in_samples:110}, 11:lfo(), 12:lfo()
    };
}
const pdcOf = w => Object.fromEntries(Object.values(w.plugins).map(p => [p.device, p.pdc]));
const pdcMessages = w => w.sent.filter(t => t.startsWith('mvl pdc'));

{ // every instance is matched to its own device, and gets the delay before that device
    const plugins = {};
    [4, 6, 7, 11, 12].forEach((d, i) => plugins[5000 + i * 37] = {device:d, own:d === 4 ? 882 : 0});
    const w = world(chainModel(), plugins);
    w.settle();
    assert.deepEqual(pdcOf(w), {4:441, 6:1433, 7:0, 11:1433, 12:1323});
    assert.equal(w.status, '5 linked    /    1433 samples max');
    for (const p of Object.values(plugins)) assert.equal(w.model[p.device].latency_in_samples, p.own, 'latencies restored after probing');
    assert.ok(w.sent.filter(t => t.startsWith('mvl probe')).length >= 10, 'each instance is probed twice');

    // nothing changes: no new corrections, but the tick renews them
    w.sent.length = 0;
    w.context.scan();
    assert.deepEqual(pdcMessages(w), []);
    w.context.tick();
    assert.equal(pdcMessages(w).length, 5);

    // a latency changes upstream: only the instances after it are told
    w.sent.length = 0;
    w.model[3].latency_in_samples = 0;
    w.context.scan();
    assert.deepEqual(pdcOf(w), {4:0, 6:992, 7:0, 11:992, 12:882});
    assert.equal(pdcMessages(w).length, 4);

    // removing a device drops its link and the others stay
    w.model[1].devices = [3, 4];
    w.context.scan();
    assert.equal(w.status, '2 linked    /    0 samples max');

    // paused: corrections go back to zero and are no longer renewed
    w.model[100].is_active = 0;
    w.sent.length = 0;
    w.context.scan();
    assert.equal(w.status, 'Paused');
    assert.equal(pdcMessages(w).filter(t => t.endsWith(' 0')).length, 2);
    w.sent.length = 0;
    w.context.tick();
    assert.deepEqual(pdcMessages(w), []);
}

{ // while Live plays nothing is probed; when it stops, linking starts
    const w = world(chainModel(), {5000:{device:4, own:882}, 5001:{device:6, own:0}});
    w.model[101].is_playing = 1;
    w.settle();
    assert.deepEqual(w.sent.filter(t => t.startsWith('mvl probe')), []);
    assert.match(w.detail, /Stop playback/);
    w.model[101].is_playing = 0;
    w.settle();
    assert.deepEqual(pdcOf(w), {4:441, 6:1433});
}

{ // a probe number never equals a latency a candidate device already has
    const m = chainModel();
    m[6].latency_in_samples = 9; m[7].latency_in_samples = 10;
    const w = world(m, {5000:{device:6, own:9}, 5001:{device:7, own:10}});
    w.settle();
    const probes = w.sent.filter(t => t.startsWith('mvl probe')).map(t => Number(t.split(' ')[3]));
    assert.ok(probes.every(v => v !== 9 && v !== 10 && v >= 9 && v <= 255));
    assert.deepEqual(pdcOf(w), {6:1433, 7:0});
}

{ // an instance that never answers a probe is not linked, and is not retried forever
    const w = world(chainModel(), {5000:{device:4, own:882}});
    w.ignoreProbes = true;
    w.settle();
    assert.equal(w.status.startsWith('0 linked'), true);
    for (let i = 0; i < 6; ++i) { w.advance(5000); w.context.tick(); w.settle(); }
    const probes = w.sent.filter(t => t.startsWith('mvl probe')).length;
    for (let i = 0; i < 4; ++i) { w.advance(5000); w.context.tick(); w.settle(); }
    assert.equal(w.sent.filter(t => t.startsWith('mvl probe')).length, probes, 'gives up after a few tries');
    assert.equal(w.plugins[5000].pdc, undefined);
}

{ // devices without a plug-in answering (older builds) say so; a switched-off device waits
    const w = world(chainModel(), {});
    w.settle();
    assert.match(w.detail, /Update MUVMNT LFO/);
    const m = chainModel();
    m[6].is_active = 0;
    const v = world(m, {5000:{device:4, own:882}});
    v.settle();
    assert.equal(v.status.startsWith('1 linked'), true);
}

{ // an instance that stops answering loses its link
    const w = world(chainModel(), {5000:{device:4, own:882}});
    w.settle();
    assert.equal(w.status.startsWith('1 linked'), true);
    delete w.plugins[5000];
    w.advance(7000);
    w.context.tick();
    w.context.scan();
    assert.equal(w.status.startsWith('0 linked'), true);
}

{ // groups follow their slowest child; returns follow the slowest track in the Set
    const m = chainModel();
    m[101].tracks = [1, 2, 20, 21, 22];
    m[101].return_tracks = [30];
    Object.assign(m, {
        20:{is_foldable:1, devices:[23, 24]}, 21:{group_track:20, devices:[25]}, 22:{group_track:20, devices:[26]},
        23:lfo(), 24:{latency_in_samples:50}, 25:{latency_in_samples:300}, 26:{latency_in_samples:700},
        30:{devices:[31]}, 31:lfo()
    });
    const w = world(m, {5000:{device:23, own:0}, 5001:{device:31, own:0}});
    w.settle();
    assert.deepEqual(pdcOf(w), {23:700, 31:1433});
}

{ // a device with no readable latency pauses everything rather than guessing
    const m = chainModel();
    delete m[3].latency_in_samples;
    const w = world(m, {5000:{device:4, own:882}});
    w.settle();
    assert.equal(w.status, 'Correction paused');
}

{ // a second copy of the device: the one with the lowest id that is switched on works, the other stands down
    const withOther = (id, on) => {
        const m = chainModel();
        m[101].master_track = 102;
        m[102] = {devices:[id]};
        m[id] = {class_name:'MaxDevice', name:'MUVMNT Live Sync', is_active:on};
        return m;
    };
    const lower = world(withOther(50, 1), {5000:{device:4, own:882}});
    lower.settle();
    assert.equal(lower.status, 'Inactive');
    assert.match(lower.detail, /already running/);
    assert.deepEqual(lower.sent.filter(t => t.startsWith('mvl probe') || t.startsWith('mvl pdc') || t.startsWith('mvl end')), []);
    assert.deepEqual(lower.ports, ['port 47439']);
    lower.model[50].is_active = 0; // the other copy is switched off: this one takes over
    lower.settle();
    assert.equal(lower.status.startsWith('1 linked'), true);
    assert.deepEqual(lower.ports, ['port 47439', 'port 47432']);

    const higher = world(withOther(150, 1), {5000:{device:4, own:882}});
    higher.settle();
    assert.equal(higher.status.startsWith('1 linked'), true, 'the copy with the lowest id keeps working');
    assert.deepEqual(higher.ports, []);

    const off = world(withOther(50, 0), {5000:{device:4, own:882}});
    off.settle();
    assert.equal(off.status.startsWith('1 linked'), true, 'a copy that is switched off does not count');
}

{ // messages that are not ours are ignored
    const w = world(chainModel(), {});
    w.context.rawbytes(...bytes('mvl hello x y'));
    w.context.rawbytes(...bytes('hello'));
    assert.equal(vm.runInContext('instances.size', w.context), 0);
}
console.log('Live Sync patch, matching, routing, latency updates, release and fallback passed');
