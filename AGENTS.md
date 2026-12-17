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

## State at handover (13 December 2026)

- Last release: v0.1.7-beta. `CMakeLists.txt` says 0.1.8, which is **not released**.
- Last pushed commit: `9fad513`. CI passed for it.
- **Uncommitted work in the tree** (built, tests passed, installed locally, not yet committed, not run through CI, so not built on Windows):
  - Performance: Adaptive's per-kick comparison is now cheap (signals are low-passed and thinned as they arrive); the Multiband band
    picture only filters the shown band and only the new stretch.
  - Graph pictures of what Spectral duck (blue strip) and Ring mod (purple line) do, while the Kick FX panel is open.
  - Ring mod **Length** and **Sensitivity**. Delay greys out while Adaptive is in force.
  - New **Kick FX** dropdown (`KickFxPanel.h`); Align keeps Auto align, Delay and Adaptive.
  - "Spectra" renamed to **Spectral duck** (`SpectralDuck.h`). Parameter IDs are still `spectraAmt` / `spectraLen`; keep them, saved projects use them.
- Waiting on the owner: how the Kick FX panel, the name "Spectral duck" and Ring Length feel in FL Studio.

## Where things are

| File | What |
|---|---|
| `Source/PluginProcessor.*` | Audio thread, parameters, state, trigger, Adaptive, Ring mod, the recordings the graph draws |
| `Source/EnvelopeEditor.*` | The curve graph: waveforms, kick outline, Pre-duck line, effect pictures, mouse editing |
| `Source/PluginEditor.*`, `MultibandPanel.*` | Window layout, top bar, multiband tab |
| `Source/TriggerPanel.h`, `AlignPanel.h`, `KickFxPanel.h`, `PresetMenu.*` | Dropdown panels |
| `Source/KickToCurve.h` | Auto curve (Simple / Detailed / Maximize); `forTrigger` shapes it when the trigger is on |
| `Source/TriggerDetector.h`, `AutoAlign.h`, `SpectralDuck.h`, `ZeroPhase.h`, `Crossover.h`, `Envelope.h` | Pure C++, no JUCE |
| `tests/` | `audio_test.cpp` (headless plugin tests), `snapshot.cpp` (renders the UI to PNG and checks layout), `monkey.cpp` (random actions), `bench.cpp`, two pure unit tests |

## Build and test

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
./build/LfoSnap_artefacts/Release/LfoSnap /tmp/lfo-snap > /tmp/lfo-snap.log; grep -c FAILED /tmp/lfo-snap.log
```

```bash
./build/LfoMonkey_artefacts/Release/LfoMonkey 7
```

```bash
clang++ -std=c++17 tests/envelope_test.cpp -o /tmp/envtest && /tmp/envtest && clang++ -std=c++17 tests/crossover_test.cpp -o /tmp/xotest && /tmp/xotest
```

- At handover: 583 audio checks pass, 0 snapshot FAILED, Monkey seeds 7 and 11 OK.
- "the audio thread never stalls waiting for the editor" is timing-based and can fail once on a busy machine; rerun before chasing it.
- After a UI change, open the PNGs from LfoSnap and look. The smallest window is 880 x 500; panels must fit it.
- When the check count changes, update it in `README.md`. Update the README when behaviour changes.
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

- **Trigger:** a kick in the sidechain starts the curve. Detection is below 150 Hz unless **Full band** is on. **Pre-duck** delays the audio (latency reported).
- **Kick start:** a kick is found slightly late, so the plugin looks back up to 25 ms, dates the curve to the kick's real start, shows the lag, and
  **Auto pre-duck** sets Pre-duck to lag + 2.5 ms. The quick duck holds for 5 ms. `testKickOverlap` checks the sound is 60 dB down from the kick's first sample.
  It needs Pre-duck at or above that value, and a kick above the threshold.
- **Adaptive:** 200 ms look-ahead, re-runs Auto align on each kick and replaces the Delay setting. Not used in Linear phase.
- **Spectral duck:** eight band-passes, 30 to 400 Hz, cut in proportion to the kick's level per band. **Length** is a window after each kick.
- **Ring mod:** gain `1 - amount * env(|kick|) * window`; Smooth sets the follower, Sensitivity scales the kick, Length is the window (top of range = no limit).
- **Multiband kick view:** whole kick by default; the band view is filtered zero-phase from the raw sidechain so it isn't late.
- **Undo** covers the curves and the Pre-duck line.

## Not yet verified

- The kick-start proof used synthetic kicks only, not the owner's samples (layered kicks with a gap over about 6 ms inside are the weak spot).
- In FL Studio: Adaptive's latency switching and compensation, an offline bounce against real-time playback, and opening a 0.1.7 project.
- Nothing uncommitted has been built on Windows.
