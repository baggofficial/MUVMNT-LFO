// Embedded in a Max 9 v8.codebox. All Live API work runs on the low priority queue.
//
// Live gives a plug-in no way to ask which device it is, nor to receive a number. So the plug-ins announce themselves over
// UDP on this computer (see Source/LiveLink.h) and this script finds out which device in Live's Set each one is: it asks one
// instance to report a distinctive latency for a moment and looks at which device's latency_in_samples changed. Once an
// instance and a device are matched, the correction for that device is sent to that instance.
inlets = 1;
outlets = 4; // 0: UDP out (rawbytes), 1: port for udpreceive, 2: status line, 3: detail line
const maxDelay = 1048576;
const probeMin = 9, probeMax = 255, probeTimeout = 1500, probePoll = 50, probeRenew = 400;
const tickMs = 1000, instanceLapse = 6000, maxAttempts = 3, retryMs = 2000;
const observers = new Map();
let watching;
let selfDevice, song;
const objects = new Map();
let visited;
let pending = false;
const refresh = new Task(scan, this);
const ticker = new Task(tick, this);
const prober = new Task(poll, this);

const instances = new Map(); // instance id -> {own: its real latency, seen: time of its last hello}
const links = new Map();     // device id -> instance id
const values = new Map();    // device id -> the correction last worked out for it
const failures = new Map();  // instance id -> failed attempts
let probeRun = null;
let nextProbe = 0;
let active = false;
let announced = false;
let standingDown = false;
const listenPort = 47432, idlePort = 47439;

// ---- UDP --------------------------------------------------------------------------------------------------------------

function send(text) {
    const bytes = [];
    for (let i = 0; i < text.length; ++i) bytes.push(text.charCodeAt(i) & 127);
    outlet(0, 'rawbytes', ...bytes);
}

// A datagram from a plug-in arrives as a list of bytes.
function rawbytes() {
    let text = '';
    for (let i = 0; i < arguments.length; ++i) text += String.fromCharCode(Number(arguments[i]) & 127);
    receive(text);
}

function list() { rawbytes.apply(null, arguments); }
function anything() { if (typeof messagename !== 'undefined' && messagename === 'rawbytes') rawbytes.apply(null, arguments); }

function receive(text) {
    const m = /^mvl hello (\d+) (\d+)$/.exec(text.trim());
    if (!m) return;
    const id = Number(m[1]);
    const known = instances.has(id);
    instances.set(id, {own: Number(m[2]), seen: Date.now()});
    if (!known) bang();
}

// ---- Live API ---------------------------------------------------------------------------------------------------------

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
        if (!initial && !probeRun) bang();
        initial = false;
    });
    observer.id = Number(api.id);
    observers.set(tag, observer);
    observer.property = key;
}

function latencyOf(id) {
    const n = Number(obj(id).get('latency_in_samples'));
    return Number.isInteger(n) ? n : null;
}

// Other copies of this device in the Set. The copy with the lowest id that is switched on does the work.
function noteCompanion(d, id, stats) {
    if (/^MUVMNT Live Sync/i.test(d.getstring('name')) || /^MUVMNT Live Sync/i.test(d.getstring('class_display_name'))) {
        watch(d, 'is_active');
        stats.companions.push({id, on: Number(d.get('is_active')) !== 0});
    }
}

function readChain(parent, start, targets, stats) {
    watch(parent, 'devices');
    let delay = start;
    for (const id of ids(parent, 'devices')) {
        const d = obj(id);
        const kind = d.getstring('class_name');
        noteCompanion(d, id, stats);
        if (kind === 'PluginDevice') {
            const name = d.getstring('class_display_name');
            if (/^MUVMNT LFO/i.test(name) || /^MUVMNT LFO/i.test(d.getstring('name'))) {
                watch(d, 'is_active');
                if (delay > maxDelay) ++stats.skipped;
                else targets.set(id, {delay, on: Number(d.get('is_active')) !== 0});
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

// ---- Matching instances to devices ----------------------------------------------------------------------------------

function startProbe(devices, ids2) {
    const baseline = new Map(devices.map(d => [d, latencyOf(d)]));
    const used = new Set(baseline.values());
    const pick = () => {
        for (let v = probeMin; v <= probeMax; ++v) if (!used.has(v)) { used.add(v); return v; }
        return null;
    };
    const assigns = [];
    for (const inst of ids2) {
        const value = pick();
        if (value !== null) assigns.push({inst, value, device: null});
    }
    if (!assigns.length) return;
    const now = Date.now();
    probeRun = {devices, baseline, assigns, used, phase: 'identify', started: now, renewed: 0, restored: 0};
    renewProbes(now);
    prober.schedule(probePoll);
}

function renewProbes(now) {
    probeRun.renewed = now;
    for (const a of probeRun.assigns) if (a.device !== 'skip') send('mvl probe ' + a.inst + ' ' + a.value);
}

// The devices that now report this latency but did not report it before.
function answering(a) {
    return probeRun.devices.filter(d => latencyOf(d) === a.value && probeRun.baseline.get(d) !== a.value);
}

function poll() {
    if (!probeRun) return;
    const now = Date.now();
    const run = probeRun;
    if (run.phase === 'restore') {
        const back = run.devices.every(d => latencyOf(d) === run.baseline.get(d));
        if (back || now - run.restored > probeTimeout) {
            probeRun = null;
            bang();
        } else prober.schedule(probePoll);
        return;
    }
    const hits = run.assigns.map(a => answering(a));
    // An answer counts when exactly one device gave it and no other instance got the same device.
    const clear = hits.map(h => h.length === 1 && hits.filter(o => o.length === 1 && o[0] === h[0]).length === 1);
    const done = run.assigns.every((a, i) => clear[i]) || now - run.started > probeTimeout;
    if (!done) {
        if (now - run.renewed > probeRenew) renewProbes(now);
        prober.schedule(probePoll);
        return;
    }
    if (run.phase === 'identify') {
        // Ask the instances that answered once more with another number, to be sure.
        const next = [];
        run.assigns.forEach((a, i) => {
            if (!clear[i]) { failures.set(a.inst, (failures.get(a.inst) || 0) + 1); send('mvl end ' + a.inst); return; }
            const device = hits[i][0];
            let value = null;
            for (let v = probeMin; v <= probeMax; ++v) if (!run.used.has(v)) { value = v; break; }
            if (value === null) { send('mvl end ' + a.inst); return; }
            run.used.add(value);
            next.push({inst: a.inst, value, device, first: a.value});
        });
        if (!next.length) return finish(now);
        run.assigns = next;
        run.phase = 'confirm';
        run.started = now;
        renewProbes(now);
        prober.schedule(probePoll);
        return;
    }
    // confirm
    run.assigns.forEach((a, i) => {
        if (hits[i].length === 1 && hits[i][0] === a.device) {
            links.set(a.device, a.inst);
            failures.delete(a.inst);
        } else failures.set(a.inst, (failures.get(a.inst) || 0) + 1);
    });
    finish(now);
}

function finish(now) {
    send('mvl end 0');
    const run = probeRun;
    run.phase = 'restore';
    run.restored = now;
    nextProbe = now + retryMs;
    prober.schedule(probePoll);
}

// ---- Scanning and sending -------------------------------------------------------------------------------------------

function scan() {
    pending = false;
    if (!announced) {
        announced = true;
        ticker.schedule(tickMs);
        send('mvl who');
    }
    watching = new Set();
    visited = new Set();
    const targets = new Map();
    const stats = {skipped: 0, companions: []};
    try {
        if (!selfDevice) selfDevice = new LiveAPI(null, 'this_device');
        const self = selfDevice;
        if (!Number(self.id)) return;
        watch(self, 'is_active');
        active = Number(self.get('is_active')) !== 0;
        if (!active) {
            for (const [device, inst] of links) send('mvl pdc ' + inst + ' 0');
            values.clear();
            outlet(2, 'set', 'Paused');
            outlet(3, 'set', 'Enable to follow latency');
            return;
        }
        if (!song) song = new LiveAPI(null, 'live_set');
        watch(song, 'tracks');
        watch(song, 'is_playing');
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
        // The Main track is only searched for other copies of this device.
        watch(song, 'master_track');
        for (const id of ids(song, 'master_track')) {
            const main = obj(id);
            watch(main, 'devices');
            for (const device of ids(main, 'devices')) noteCompanion(obj(device), device, stats);
        }

        const selfId = Number(self.id);
        const first = stats.companions.filter(c => c.on).map(c => c.id).sort((a, b) => a - b)[0];
        const standDown = first !== undefined && first < selfId;
        if (standDown !== standingDown) {
            standingDown = standDown;
            // A second copy listening on the same port could take the plug-ins' replies from the first.
            outlet(1, 'port', standDown ? idlePort : listenPort);
        }
        if (standDown) {
            links.clear();
            values.clear();
            outlet(2, 'set', 'Inactive');
            outlet(3, 'set', 'Another MUVMNT Live Sync is already running');
            return;
        }

        for (const [device, inst] of links)
            if (!targets.has(device) || !instances.has(inst)) links.delete(device);
        for (const device of values.keys()) if (!links.has(device)) values.delete(device);
        for (const [device, inst] of links) {
            const samples = targets.get(device).delay;
            if (values.get(device) !== samples) send('mvl pdc ' + inst + ' ' + samples);
            values.set(device, samples);
        }

        const linkedInstances = new Set(links.values());
        const freeDevices = [...targets].filter(([id, t]) => !links.has(id) && t.on).map(([id]) => id);
        const freeInstances = [...instances.keys()].filter(i => !linkedInstances.has(i) && (failures.get(i) || 0) < maxAttempts);
        const playing = Number(song.get('is_playing')) !== 0;
        const waiting = freeDevices.length && freeInstances.length;
        if (waiting && !probeRun && !playing && Date.now() >= nextProbe) startProbe(freeDevices, freeInstances);

        let peak = 0;
        for (const device of links.keys()) peak = Math.max(peak, targets.get(device).delay);
        const off = [...targets].filter(([id, t]) => !t.on).length;
        const unlinked = targets.size - links.size - off;
        outlet(2, 'set', links.size + ' linked    /    ' + peak + ' samples max');
        outlet(3, 'set',
            stats.skipped ? stats.skipped + ' outside supported range' :
            probeRun ? 'Linking…' :
            unlinked && !instances.size ? unlinked + ' not linked. Update MUVMNT LFO.' :
            unlinked && playing ? unlinked + ' not linked. Stop playback to link.' :
            unlinked ? unlinked + ' not linked yet' :
            off ? off + ' switched off' :
            links.size ? 'Following device latency' : 'Add MUVMNT LFO to a track');
    } catch (e) {
        links.clear();
        values.clear();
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

// Once a second: ask who is there, keep the corrections alive (an instance drops one that is not renewed)
// and forget instances that stopped answering.
function tick() {
    const now = Date.now();
    send('mvl who');
    for (const [id, i] of instances) if (now - i.seen > instanceLapse) instances.delete(id);
    for (const [device, inst] of links) if (!instances.has(inst)) { links.delete(device); values.delete(device); }
    if (active)
        for (const [device, inst] of links) if (values.has(device)) send('mvl pdc ' + inst + ' ' + values.get(device));
    ticker.schedule(tickMs);
}
