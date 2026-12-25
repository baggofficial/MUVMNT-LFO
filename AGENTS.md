# MUVMNT LFO: notes for a coding agent

A free VST3 volume-shaping / sidechain LFO plugin (JUCE 8.0.6, CMake, C++17). Public repo: github.com/baggofficial/MUVMNT-LFO, branch `main`.
The owner tests in FL Studio on an Apple Silicon Mac, has a strong sound-design background (long-time Serum user), and judges changes
by ear and by looking at the graph.

## Rules the owner has set

- **Commit or push only when told to.** Check `git status` and the file list first. `[skip ci]` only for docs-only pushes.
- **No AI attribution** in commit messages or PR text: no Co-Authored-By, no "Generated with" lines.
- **Ask before installing** a build into the owner's VST3 folder (procedure below).
- **Don't release** until told to.
- This file and anything in the repo is public: no personal details, private paths or private audio. Never copy or commit the owner's audio files.
- Keep the plugin light. Latency only where the user opts in (Adaptive, Linear phase). Pre-duck is 3 ms by default (owner decision) but only costs latency while the Trigger is on.
- A transient of the kick must stay untouched by the ducked sound (see "Kick start" below). Don't weaken that without saying so.
- Report plainly what was tested and what was not. A passing test is not the same as having heard it in the DAW.
- Don't build the parked "Multiband clip lines" idea (undecided).

## State

The latest release is the `v0.1.12-beta` prerelease (MIDI trigger). The owner's main host is FL Studio; Live work is parked until there is feedback.

## MUVMNT Live Sync (Ableton Live companion)

User-facing behaviour and what it covers are in `docs/guide.md`. Why it exists: Live can give a beat-synced plug-in a clock that runs ahead of the audio reaching it after devices with lookahead, and reporting our own latency does not tell us that delay.

- `MaxForLive/companion.js` is embedded in a Max 9 `v8.codebox` by `MaxForLive/build.py`. Rebuild the `.amxd` after JS or patch changes, and update the copy Live has loaded.
- `Source/LiveLink.h` is a per-process UDP hub on 127.0.0.1, only created inside Live (test rigs pass `talkToCompanion = false`). The message format is at the top of that file.
- The companion finds each instance by asking it to report a distinctive latency and watching `latency_in_samples` in the Live Object Model. It probes only while Live is stopped. The plug-in subtracts the correction from the host position in Sync mode; it never changes its own audio delay, and nothing is saved with the project.
- Dead ends, so nobody retries them: a VST3 parameter is invisible to Max until the user runs Configure; `selected_preset_index` cannot carry data; Live made no `IAudioPresentationLatency` queries in testing.
- Not tested: Windows, firewalls that block loopback UDP, several Live instances at once, sidechain routing, tempo automation. A return track in the owner's demo Set ducked 8 ms early and the cause was not found.
- Testing in Live uses a temporary build with its own bundle id and plug-in code; remove it afterwards and rescan.

## Where things are

| File | What |
|---|---|
| `Source/PluginProcessor.*` | The class, the block loop, latency, bypass, Ring mod |
| `Source/Processor*.cpp` | The rest of the processor by topic: Parameters, Render (Full Band / Multiband), Trigger, Align (and Adaptive), Recording (graph data), State (curves, undo, saving) |
| `Source/ParamUtils.h` | Use `params::set` / `toggle` / `reset` to change a setting as one gesture |
| `Source/EnvelopeEditor.*` | The curve graph: waveforms, kick outline, Pre-duck line, effect pictures, mouse editing |
| `Source/PluginEditor.*`, `MultibandPanel.*` | Window layout, top bar, multiband tab |
| `Source/TriggerPanel.h`, `AlignPanel.h`, `KickFxPanel.h`, `PresetMenu.*` | Dropdown panels |
| `Source/KickToCurve.h` | Auto curve (Simple / Detailed / Maximize); `forTrigger` shapes it when the trigger is on |
| `Source/TriggerDetector.h`, `AutoAlign.h`, `SpectralDuck.h`, `ZeroPhase.h`, `Crossover.h`, `Envelope.h` | Pure C++, no JUCE |
| `tests/` | `audio_test.cpp` (headless plugin tests), `snapshot.cpp` (renders the UI to PNG and checks layout), `monkey.cpp` (random actions), `bench.cpp`, two pure unit tests |

## Build and test

For the Max companion, run from the repo root. The Node test also checks that the packaged script matches its source.

```bash
python3 MaxForLive/build.py
node tests/live_sync_test.js
```

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DFREELFO_BENCH=ON   # only needed when files are added or the folder is new
```

```bash
cmake --build build --target FreeLfoTool_VST3 LfoAudioTest LfoSnap LfoMonkey -j8
```

```bash
./build/LfoAudioTest_artefacts/Release/LfoAudioTest
```

```bash
mkdir -p /tmp/lfo-snap
./build/LfoSnap_artefacts/Release/LfoSnap /tmp/lfo-snap > /tmp/lfo-snap.log 2>&1 && tail /tmp/lfo-snap.log
grep -c FAILED /tmp/lfo-snap.log
```

```bash
./build/LfoMonkey_artefacts/Release/LfoMonkey 7
```

```bash
clang++ -std=c++17 tests/envelope_test.cpp -o /tmp/envtest && /tmp/envtest && clang++ -std=c++17 tests/crossover_test.cpp -o /tmp/xotest && /tmp/xotest
```

- "the audio thread never stalls waiting for the editor" is timing-based and can fail once on a busy machine; rerun before chasing it.
- After a UI change, open the PNGs from LfoSnap and look. The smallest window is 880 x 500; panels must fit it.
- When the check count changes, update it in `docs/development.md`. When behaviour changes, update `docs/guide.md` (and the README if it is mentioned there).
- The two pure tests are compiled by CI with no include paths. CI also builds with MSVC on Windows (no `M_PI`; 1 MB stack, so keep large objects on the heap).

## Installing a local build (after the owner says yes)

Back up, copy, verify:

```bash
D="$HOME/Library/Audio/Plug-Ins/VST3/MUVMNT LFO.vst3"; B=/tmp/lfo-vst3-backup; mkdir -p $B && rm -rf "$B/MUVMNT LFO.vst3" && ditto "$D" "$B/MUVMNT LFO.vst3" && ditto "build/FreeLfoTool_artefacts/Release/VST3/MUVMNT LFO.vst3" "$D" && cmp "build/FreeLfoTool_artefacts/Release/VST3/MUVMNT LFO.vst3/Contents/MacOS/MUVMNT LFO" "$D/Contents/MacOS/MUVMNT LFO" && echo installed
```

FL Studio has to be reopened to load the new build.

## Releasing (only when told to)

Use the files from the passed CI build on `main`, create a **prerelease** with `gh release create --target <full commit SHA>`, then update the README links.
Bump the version in the feature commit, not separately (saves CI minutes).

## How the newer features work

- **MIDI trigger (`midiTrig`, appended parameter):** `trigBegin` returns true when the sidechain trigger works or `midiTrig` is on, so every trigger path (rest at full level, play once, Pre-duck, kick-line pins, Auto Curve's `forTrigger`) is shared. `collectNoteOns` (in `processActive`) lists the block's note-on positions from the raw bytes (one per sample, max 512, note-offs and velocity 0 ignored) and keeps notes that fall after the block for the next one, delayed by the same amount the trigger's sidechain is: Linear phase latency minus Pre-duck, or Adaptive's look-ahead minus Pre-duck, else 0. `processSingle` and `processMultiband` take `midiOffset` and fire a hit at that sample (backdate 0.3 ms, the quick duck's lag). MIDI retrigger (Hz) stands aside while any trigger is on. Pre-duck (3 ms default) applies whenever either trigger is on. Tests: section 9c of `LfoAudioTest`. Not decided: a note range or channel filter (issue 1).

- **Trigger:** a kick in the sidechain starts the curve. Detection is below 150 Hz unless **Full band** is on. **Pre-duck** delays the audio (latency reported).
- **Kick start:** a kick is found slightly late, so the plugin looks back up to 25 ms, dates the curve to the kick's real start, shows the lag, and
  **Auto pre-duck** sets Pre-duck to lag + 2.5 ms. The quick duck holds for 5 ms. `testKickOverlap` checks the sound is 60 dB down from the kick's first sample.
  It needs Pre-duck at or above that value, and a kick above the threshold.
- **Adaptive:** 200 ms look-ahead, re-runs Auto align on each kick and replaces the Delay setting. Not used in Linear phase.
- Preserve the saved parameter IDs `spectraAmt` and `spectraLen` for Spectral duck. Kick FX contains Spectral duck and Ring mod. Align contains Auto align, Delay and Adaptive.
- **Spectral duck:** eight band-passes, 30 to 400 Hz, cut in proportion to the kick's level per band. **Length** is a window after each kick.
- **Ring mod:** gain `1 - amount * env(|kick|) * window`; Smooth sets the follower, Sensitivity scales the kick, Length is the window (top of range = no limit).
- **Multiband kick view:** whole kick by default; the band view is filtered zero-phase from the raw sidechain so it isn't late.
- **Undo** covers the curves and the Pre-duck line.

## Not yet verified

- The kick-start proof used synthetic kicks only, not the owner's samples (layered kicks with a gap over about 6 ms inside are the weak spot).
- In FL Studio: Adaptive's latency switching and compensation, an offline bounce against real-time playback, and opening a 0.1.7 project.
- Nothing uncommitted has been built on Windows.
