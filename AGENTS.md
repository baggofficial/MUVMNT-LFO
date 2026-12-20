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

## Handover (19 December 2026)

**State: MUVMNT Live Sync is done and released as v0.1.11-beta** (auto-link over local UDP, duplicate-device check, tests, README). Outstanding: nobody has tried it on Windows or behind a firewall, the 8 ms early return in the owner's demo Set is unexplained, and the notes below about the beta and the working tree are history. The owner's main host is FL Studio, so Live work is parked until there is feedback.

- Released: `v0.1.11-beta` (CI run 50516763171 passed). The device was replaced on the release afterwards with the duplicate-check build (commit `113cde4`); the VST3 zips are unchanged.
- Test setup used in Live is in the bullets below (temporary dev copy with its own bundle id and plug-in code; remove it afterwards and rescan).
- **Auto-link investigation (Live 12.4.17 Trial, tested in Live):** every route that avoids Configure failed. (1) A fresh VST3 shows only "Device On" in the LOM `parameters`; a plugin's parameter is invisible to Max until the user runs Configure. (2) `PluginDevice.selected_preset_index` works without Configure, but Live reports `presets=["Default"]` even when the plugin exposes 1729 JUCE programs, so the index cannot carry data. (3) Live auto-populates parameters only below a plugin parameter-count threshold (Options.txt `PluginAutoPopulateThreshold`); our 73 real parameters (2151 with JUCE's MIDI-CC emulation, `JUCE_VST3_EMULATE_MIDI_CC_WITH_PARAMETERS=0` removes those) were not auto-populated. The default threshold is unknown; getting under it would need fewer parameters. (4) Live does deliver track name and colour to the plugin (`AudioProcessor::updateTrackProperties`), so a name+colour match against a file the companion writes is possible, but ambiguous for duplicate names or two instances on one track. (5) The Live PDC delay itself is only readable by the companion (`latency_in_samples`). Untested: lower threshold via a Live device preset with the parameter pre-configured.
- **Audio check in Live 12.4.17 (done):** tone through Limiter (Lookahead preset) then a dev MUVMNT copy, 167 bpm, 1/4 Sync. Offline export, solo per track. Unlinked: curve about 5 ms early versus a no-latency reference. Linked (Configure + PDC click, companion on Main): max sample difference 2 (16-bit dither) over the whole 27-bar clip. After deleting the Limiter the PDC value returned to 0 and the export still matched. Not done: real-time playback, FL Studio rerun, groups/returns/sidechain/racks, tempo changes.
- **Second Live check (done):** offline exports with one Limiter (256 samples) and two (512) before the dev copy matched the reference at 167 and 120 bpm (max diff 2). Real time (Resampling input, solo track, record): companion on = matches reference; companion off = 11.5 ms early. One early take right after linking looked uncorrected and did not repeat. Third check: two instances on one track ([A][Limiter][B]) got 0 and 256 and exported to within 2 of the reference; the first export right after configuring B was still uncorrected (5.5 ms early) and a re-export a minute later was correct, the same settling delay as the odd real-time take. A track inside a group links normally. Returns are now supported: Live delays a return's input to the slowest track in the Set whatever the send levels are (a limiter track at -inf still set it), so the companion uses the max of all track ends. Tested: two Limiters on a sending track -> 512 on the return, export within 2 of the reference. With no latent track the return still ducked 8.0 ms (353 samples) early while the companion read 3 samples; deleting the Serum track and the Rainstorm track did not change it, and the source was not found (a Track Delay of 8 ms is a guess; the LOM may not expose it). Other demo-set tracks were not bisected. Groups are now supported: the companion starts a group's chain at the largest end delay of its child tracks (Live aligns children before the group chain). Tested in Live: child [Limiter] + MUVMNT on the group gives 256 and exports to within 2 of the single-instance reference; with the companion off it is 5 ms early. Not tested: sidechain, racks, tempo automation. The old `Live Sync` device on Main is left in the Set. Test tracks and dev copies were removed.
- Local artifacts under ignored `build/` include `MUVMNT Live Sync Preview.zip` (Apple Silicon VST3, companion, instructions) and `LiveTimingTest/Live-12.4.17-measurements.csv` (probe measurements). Rebuild from source after changes. Avoid shipping diagnostic builds. Prior install permission covered temporary test builds only.

### Why the companion exists

Live can align track audio while a beat-synced plug-in receives a clock ahead of the audio reaching it. See [Ableton's Delay Compensation FAQ](https://help.ableton.com/hc/en-us/articles/209072409-Delay-Compensation-FAQ). Reporting our own latency with `setLatencySamples` does not tell us the delay upstream.

- Tested Live 12.4.17 Trial on Apple Silicon at 44.1 kHz, 167 BPM. A VST3 probe exposed Steinberg's optional `IAudioPresentationLatency` through JUCE's `VST3ClientExtensions::queryIAudioProcessor`. A simulated host successfully queried it and sent values. Live made **zero interface queries and zero latency callbacks** in this test. Finding the interface ID in a host executable proves little.
- A pulse generated on the beat passed through successive 441-sample delays. The measured offsets against host PPQ were 0, 441, 882, 1323 and 1764 samples (0–40 ms), including with Live Delay Compensation enabled. Toggling compensation didn't correct that clock. This is evidence for the tested chain and Live version only.
- Sidechain Trigger already starts from received audio hits. Inferring latency from kick position could erase deliberate groove. Preserve Trigger, free-running Hz, MIDI retrigger, user Phase Offset and the plug-in's own Adaptive, Linear phase and Pre-duck timing.

### Working implementation and limitations

- `MaxForLive/companion.js` is embedded in a Max 9 `v8.codebox` by `MaxForLive/build.py`. The self-contained `MUVMNT Live Sync.amxd` passes stereo audio straight through. Regenerate it after JS or patch changes. Update the copy loaded by Live too.
- One companion on Main watches tracks, devices, rack chains, exposed parameters and [device latency in samples](https://docs.cycling74.com/apiref/lom/device/). It defers changes by 100 ms, sums preceding device delays per path, and uses the rack's aggregate latency downstream. Each target excludes its own latency. Keep the cached numeric Live API IDs. Earlier repeated path-based lookups produced Live log errors during edits. They didn't recur in the final test.
- **Auto-link (built, Dec 2026).** No Configure or PDC click. Found by inspecting Cableguys PDC AutoFix (their JS plus a native in-process Max external; their plug-ins register with it and it matches LOM devices to instances with a latency probe). Ours is independent: no external. `Source/LiveLink.h` has a per-process hub (`juce::SharedResourcePointer`, thread on a `DatagramSocket` at 127.0.0.1:47431, only created when `liveHost` and `talkToCompanion`; unit-test Rigs pass false). Messages (one ASCII line per datagram): `mvl who`, `mvl probe <id> <samples>`, `mvl end <id|0>`, `mvl pdc <id> <samples>`; plug-in answers `mvl hello <id> <ownLatency>` to 47432. The companion (`udpsend`/`udpreceive @outputformat rawbytes`, bytes as lists) asks one instance to report a distinctive latency (9-255, not equal to any candidate's current one), polls `latency_in_samples` in the LOM to find the device, confirms with a second value, sends `end`, then sends `pdc` and renews it every second. The probe only changes the reported latency (`reportedLatency()`), never the real one used by the dry delay. Probes lapse after 2.5 s, a `pdc` after 4 s (so deleting the companion releases the value). It probes only while Live is stopped. `liveDelaySamples()` is the channel value or 0. The old `livePdc` parameter and the editor's PDC button were removed (nobody had the beta). Verified in Live 12.4.17: two instances with no setup got linked, a track after a 256-sample Limiter exported to within 2 sample-values of the no-latency track. Not tested: Windows, firewalls that block loopback UDP, several Live instances at once, playback glitches while probing in a busy Set (probing is stopped-only), duplicate companions are handled: every copy lists the other copies (tracks, returns, Main), and one with a higher id than a switched-on copy stands down (status Inactive, no UDP, and it points its udpreceive at an idle port 47439 so it cannot take the plug-ins' replies). Checked in Live with two copies on Main, and takeover after deleting the first.
- The old 32 `live.remote~` slot route was removed from the device. The processor subtracts `samples * bpm / (60 * sampleRate)` from the playing host PPQ before the existing timing logic. Saved plug-in state resets the manual correction to zero.
- **Current workaround** — expand Live's plug-in panel, enable Configure, click the Live-only PDC button in MUVMNT, then exit Configure. The lamp indicates a nonzero correction. [Save as Default Configuration](https://help.ableton.com/hc/en-us/articles/209073089-Saving-plug-in-parameter-configurations) helps future instances but changes the user's default and leaves existing instances unresolved. Don't change defaults on the user's behalf.
- The companion can be deleted at any time: instances drop the correction within about 4 s.
- Current scope is regular audio and MIDI tracks, including paths inside racks. Main targets are skipped; group tracks follow their slowest child; return tracks follow the slowest track in the Set (other tracks routed into a group are not counted). The companion itself belongs on Main. Track delays, cross-track routing, sidechain alignment, monitoring exceptions and tempo changes during a delay are unresolved. Do not silently assume their offsets.

### What to investigate next

1. **Solve discovery and addressing first.** Live automatically configures up to 64 parameters. The Dev VST3 reported 2,152 including JUCE's MIDI parameters. Live showed no exposed PDC control until Configure. Check whether a supported Live/Max or VST3 API can address an unconfigured parameter. Test on a fresh instance with no saved default. Keep the working manual path until a replacement is proven.
2. If direct access fails, investigate another way to associate a Max device ID with the corresponding VST3 instance and deliver its own sample count. No alternative has been validated. Track names alone are ambiguous. A shared connection still needs per-instance identity. Avoid blocking, allocations and I/O on the audio thread. Preserve existing parameter IDs, automation and saved projects.
3. Prove it with two identically named instances **at different points** in one chain, equal track names, insertion before/after loading the companion, duplication, moves, deletion, undo, Set reload and changing lookahead. Check direct companion deletion, bypass, duplicate companions and stale mappings. Aim to clear stale corrections automatically. Verify the audio against a latency-free reference during playback and offline export.
4. Test groups, returns, sidechains, racks, tempo changes and sample rates separately. Check FL Studio on Mac and Windows for regressions. Document unsupported cases. Keep the owner's install, commit and release rules above.

### What was verified

- In Live, a companion on Main controlled a separate test track. Limiter lookahead changes gave 64, 128 and 256 samples. Two limiters gave 512 or 384 depending on settings. Removing upstream devices returned the control to zero. Two configured instances followed the same change and both reset on switch-off. The final observer revision was retested at 64 → 128 → 256 → 128 → 0 samples. These were parameter readbacks and receiver logs. A corrected audio bounce in Live has **not** been null-tested or auditioned.
- Headless tests compare compensated audio with a reference at a 1,764-sample offset in Full Band and all three Multiband engines, and check Hz, non-Live gating and saved state. The Node test checks the packaged script against simulated chains. The 880 × 500 Live header PNG was inspected. The updated build hasn't been tested in FL Studio or on Windows. The owner reports the earlier plug-in worked well in FL Studio on both platforms.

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

- Live Sync run on macOS — 632 audio checks passed, 0 failed. Node tests passed. LfoSnap completed with 0 FAILED with display access. Check the executable exit status too. Two sandboxed runs crashed in JUCE popup positioning with zero FAILED lines. Monkey and pure unit tests were not rerun for this change.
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
