// Embedded in a Max 9 v8.codebox. All Live API work runs on the low priority queue.
inlets = 1;
outlets = 4;
const capacity = 32;
const scale = 1048576;
const slots = Array(capacity).fill(null);
const observers = new Map();
let watching;
let selfDevice, song;
const objects = new Map();
let visited;
let pending = false;
const refresh = new Task(scan, this);
// A disabled Max device stops sending remote values immediately. Release
// first, then clear only our own formerly mapped controls on the Live thread.
let released = [];
const reset = new Task(function () {
    for (const id of released) {
        const p = obj(id);
        if (Number(p.id) === id && p.getstring('original_name') === 'MUVMNT PDC' &&
            Number(p.get('is_enabled')) && Number(p.get('value')) !== 0)
            p.set('value', 0);
    }
    released = [];
}, this);

function bang() {
    if (!pending) {
        pending = true;
        refresh.schedule(100);
    }
}

function obj(id) {
    // Bind by numeric ID. Repeated path-based LiveAPI construction leaves
    // path listeners behind when devices change positions in a large Set.
    visited.add(id);
    if (!objects.has(id)) {
        const api = new LiveAPI(null);
        api.id = id;
        objects.set(id, api);
    }
    return objects.get(id);
}

function ids(api, key) {
    return [].concat(api.get(key)).map(Number).filter(n => n > 0);
}

// A new observer immediately delivers its current value. Ignore that first notification.
function watch(api, key) {
    const tag = api.id + '/' + key;
    watching.add(tag);
    if (observers.has(tag)) return;
    let initial = true;
    const observer = new LiveAPI(function () {
        if (!initial) bang();
        initial = false;
    });
    observer.id = Number(api.id);
    observers.set(tag, observer);
    observer.property = key;
}

function readChain(parent, start, targets, stats) {
    watch(parent, 'devices');
    let delay = start;
    for (const id of ids(parent, 'devices')) {
        const d = obj(id);
        const kind = d.getstring('class_name');
        if (kind === 'PluginDevice') {
            watch(d, 'parameters');
            const name = d.getstring('class_display_name');
            if (/^MUVMNT LFO/i.test(name) || /^MUVMNT LFO/i.test(d.getstring('name'))) {
                const param = ids(d, 'parameters').find(p => obj(p).getstring('original_name') === 'MUVMNT PDC');
                if (!param) ++stats.unlinked;
                else if (delay > scale) ++stats.skipped;
                else targets.set(param, delay);
            }
        }
        // Parallel chains start at the rack input. Downstream devices use the
        // rack's reported aggregate latency, never the sum of its branches.
        if (Number(d.get('can_have_chains'))) {
            watch(d, 'chains');
            for (const chain of ids(d, 'chains')) readChain(obj(chain), delay, targets, stats);
        }
        watch(d, 'latency_in_samples');
        const raw = d.get('latency_in_samples');
        const n = Number(raw);
        if (raw == null || String(raw) === '' || !Number.isInteger(n) || n < 0)
            throw Error('Device latency unavailable');
        delay += n;
    }
    return delay;
}

function applyTargets(targets) {
    // Release first so reordering or deleting devices never redirects a stale value.
    slots.forEach((s, i) => {
        if (s && !targets.has(s.id)) {
            outlet(0, i, 0);
            slots[i] = null;
        }
    });
    let count = 0, peak = 0;
    for (const [id, samples] of targets) {
        let i = slots.findIndex(s => s && s.id === id);
        if (i < 0) i = slots.indexOf(null);
        if (i < 0) continue;
        if (!slots[i]) outlet(0, i, id);
        if (!slots[i] || slots[i].samples !== samples) outlet(1, i, samples / scale);
        slots[i] = {id, samples};
        peak = Math.max(peak, samples);
        ++count;
    }
    return {count, peak};
}

function scan() {
    pending = false;
    watching = new Set();
    visited = new Set();
    const targets = new Map();
    const stats = {unlinked: 0, skipped: 0};
    try {
        if (!selfDevice) selfDevice = new LiveAPI(null, 'this_device');
        const self = selfDevice;
        if (!Number(self.id)) return;
        watch(self, 'is_active');
        const active = Number(self.get('is_active'));
        if (!active) {
            released.push(...slots.filter(Boolean).map(s => s.id));
            applyTargets(targets);
            reset.schedule(150);
            outlet(2, 'set', 'Paused');
            outlet(3, 'set', 'Enable to follow latency');
            return;
        }
        reset.cancel();
        released = [];
        if (!song) song = new LiveAPI(null, 'live_set');
        watch(song, 'tracks');
        const trackIds = ids(song, 'tracks');
        const children = new Map();
        for (const id of trackIds) {
            const track = obj(id);
            watch(track, 'group_track');
            const parent = ids(track, 'group_track')[0];
            if (parent) children.set(parent, (children.get(parent) || []).concat(id));
        }
        // Live aligns a group's children before the group's own chain, so the
        // audio reaches a group delayed by its slowest child.
        const ends = new Map();
        const trackEnd = id => {
            if (!ends.has(id)) {
                ends.set(id, 0);
                const track = obj(id);
                let start = 0;
                if (Number(track.get('is_foldable')))
                    for (const child of children.get(id) || []) start = Math.max(start, trackEnd(child));
                ends.set(id, readChain(track, start, targets, stats));
            }
            return ends.get(id);
        };
        let latest = 0;
        for (const id of trackIds) latest = Math.max(latest, trackEnd(id));
        // Live delays every return's input to the slowest track in the Set, whatever
        // the send levels are (tested: a latent track at -inf still sets the delay).
        watch(song, 'return_tracks');
        for (const id of ids(song, 'return_tracks')) readChain(obj(id), latest, targets, stats);
        const {count, peak} = applyTargets(targets);
        const skipped = stats.skipped + targets.size - count;
        outlet(2, 'set', count + ' linked    /    ' + peak + ' samples max');
        outlet(3, 'set', skipped ? skipped + ' outside supported range' :
            stats.unlinked ? stats.unlinked + ' unlinked. Configure MUVMNT PDC.' :
            count ? 'Following device latency' : 'Add MUVMNT LFO to a track');
    } catch (e) {
        applyTargets(new Map());
        outlet(2, 'set', 'Correction paused');
        outlet(3, 'set', String(e.message));
    }
    for (const id of objects.keys())
        if (!visited.has(id)) objects.delete(id);
    for (const [key, obs] of observers) {
        if (!watching.has(key)) {
            obs.property = '';
            observers.delete(key);
        }
    }
}
