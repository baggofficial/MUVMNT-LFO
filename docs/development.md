# Developing MUVMNT LFO

[Back to the README](../README.md)

## Engineering and design decisions

Full Band adds no latency by default. Turning on the Trigger adds its Pre-duck (3 ms by default). Pre-duck, Adaptive and Linear phase report their latency to the DAW. When Adaptive is active, Pre-duck reuses its look-ahead, so enabling both adds no extra delay.

| Design principle | How it works in MUVMNT LFO |
|---|---|
| Separation of concerns | The [curve editor](../Source/EnvelopeEditor.cpp) handles drawing and mouse input. The [processor](../Source/PluginProcessor.cpp) keeps the curve running even when the editor is closed. |
| Framework independence | The [curve model](../Source/Envelope.h), [crossover filters](../Source/Crossover.h) and [kick detector](../Source/TriggerDetector.h) can run independently of the plugin framework. |
| Real-time programming | The processor preallocates audio buffers. If the editor is updating a curve, the audio thread uses the previous version and tries again on the next block without waiting. |
| Data-oriented design | The editor works with Bézier points and handles. For playback, the processor converts the curve into a lookup table with 2,048 intervals and interpolates between entries. |
| Defensive programming | The processor removes NaN and infinite values before they reach the audio filters and [validates saved data](../Source/SavedText.h) before parsing it. |
| Backward compatibility | Parameter IDs stay stable when controls change names. Older projects get default values for settings added in later versions. |

### How we test those decisions

| Method | Example |
|---|---|
| Unit testing | [Curve tests](../tests/envelope_test.cpp) and [crossover tests](../tests/crossover_test.cpp) check the maths without loading a DAW. |
| Integration testing | A [test host](../tests/fake_host.h) simulates DAW playback while the [audio tests](../tests/audio_test.cpp) feed the processor synthetic audio, MIDI and automation. |
| Regression testing | A test compares MIDI retriggering with 64, 512 and 4,096 samples per block. It catches a bug where only the first note in each block restarted the LFO. |
| Null testing | After smoothing settles, Full Band at unity gain must match the input bit for bit with other processing off. This catches even tiny rounding errors that leave gain just below 100%. |
| Fuzz testing | Tests randomise parameters on every block across different sample rates and buffer sizes. |
| Stress and concurrency testing | [LfoMonkey](../tests/monkey.cpp) edits curves, resizes windows and reloads projects at random while audio runs on a separate thread. |
| Memory allocation testing | The test suite counts C++ heap allocations on the audio thread during playback, including bypass transitions and sidechain processing. |


### Design rules the tests check

- **The LFO can only turn things down.** Its gain is `1 - depth x (1 - curve)`, always between 0 and 1. Only the gain knobs and band volumes can add level.
- **100% is a perfect null.** In Full Band, with the curve at 100% or Depth at 0 (gain knobs at 0 dB, Ø IN, Align and Kick FX off), the output matches the input bit for bit, including after settings change and settle.
- **A closed curve gives silence** at full Depth once smoothing has settled. With enough Pre-duck, synthetic kick tests check at least 60 dB of attenuation from the first audible sample, including repeated hits with Spectral duck enabled.
- **No clicks.** Jumps in the LFO value (new rate, mode, offset or depth, a transport jump or MIDI restart) glide over a few milliseconds, even with Smooth at 0. Solo and band changes fade, split moves glide, and structural switches dip for about 8 ms.
- **Block size doesn't change the result:** 8192-sample and 1-sample blocks give the same audio.
- **Multiband is transparent.** With flat curves and band volumes at 0 dB, Crossover keeps the input's level within 0.001 dB (only phase shifts, and not at 6 dB). Dynamic EQ matches the input bit for bit (Clipper and Ø IN off). Linear phase matches the input exactly, delayed by its latency.
- **Damaged projects are refused.** Saved text is checked before it is read, and anything incomplete or unexpected changes nothing. This also protects JUCE 8.0.6's XML reader from text that can make it read past its end.
- **The filters stay stable.** The crossover is stable at every supported slope, split and sample rate (22 to 192 kHz). Invalid values (NaN and infinity) in the input audio are removed before they reach the filters, and if a filter does become unstable, it is detected and reset.
- **Real-time safe:** no memory allocation on the audio thread, non-blocking curve handover, and flush-to-zero against denormals.


### Under the hood

- **Curve:** cubic bezier segments (plus an optional exponential bend for Simple mode), baked into a 2048-entry table on each edit. The audio thread uses a try-lock and never waits. If a pinned point moves, it recalculates table entries as playback reaches them.
- **Timing:** in Sync, the phase comes from the host's song position, so it is sample-accurate and survives jumps. In Hz mode, or with the transport stopped, it runs freely.
- **Sidechain trigger:** the sidechain is summed to mono, low-passed at 150 Hz by default (one pole), rectified, and followed by an envelope that rises at once and falls over 20 ms. A hit is the sample where it is above the threshold and has risen to twice its recent low point, so a kick on the tail of the one before still counts. After a hit it waits for the hold-off and for the level to fall below half of that kick's peak. It runs per sample inside the existing gain loop (about a dozen operations a sample), so a hit lands on its exact sample whatever the block size, and there is no look-ahead. A hit restarts each curve's own phase; the curve plays to its end (or to the point before a closing drop) and then holds. Pre-duck delays the audio through a ring buffer (and the dry sound, so bypass stays in time); in Linear phase the trigger listens to the sidechain delayed by the Linear phase latency minus the pre-duck instead.
- **MIDI trigger (`midiTrig`, appended parameter):** `trigBegin` returns true when the sidechain trigger works or `midiTrig` is on, so every trigger path (rest at full level, play once, Pre-duck, kick-line pins, Auto Curve's `forTrigger`) is shared. `collectNoteOns` (in `processActive`) lists the block's note-on positions from the raw bytes (one per sample, max 512, note-offs and velocity 0 ignored) and keeps notes that fall after the block for the next one, delayed by the same amount the trigger's sidechain is: Linear phase latency minus Pre-duck, or Adaptive's look-ahead minus Pre-duck, else 0. `processSingle` and `processMultiband` take `midiOffset` and fire a hit at that sample (backdate 0.3 ms, the quick duck's lag). MIDI retrigger (Hz) stands aside while any trigger is on. Pre-duck (3 ms default) applies whenever either trigger is on. Tests: section 9c of `LfoAudioTest`. Not decided: a note range or channel filter (issue 1).
- **Crossover:** Linkwitz-Riley filters from cascaded double-precision Butterworth biquads (first-order at 6 dB). With three bands, the low band passes through an allpass copy of the upper split to keep the sum flat.
- **Linear phase:** one symmetric FIR low-pass per split with the Linkwitz-Riley magnitude (1 / (1 + (f/fc)^n)) and no phase shift, about 4,100 taps (Kaiser window) at 48 kHz. Low = LP1, mid = LP2 − LP1, high = input − LP2, so the bands sum to the input exactly. Runs as uniformly partitioned FFT convolution in 256-sample blocks (both channels in one complex FFT); moving a split designs new filters and crossfades to them over one block.
- **Dynamic EQ:** one 2nd-order state-variable filter per split. Band gains only change how filter outputs mix with the input, so they can move every sample without destabilising anything. In tests, no gain combination boosts a tone by more than 0.01 dB.
- **Smoothing:** a one-pole smoother that lands exactly on its target, which keeps the null intact.
- **Drawing:** static layers are cached, and everything that moves shares one display-synced clock at 60 or 30 fps (the spectrum is always 30). The graph stops redrawing when no audio arrives and nothing changes.


### Testing

Everything runs offline, without a DAW or sound card. A small **fake DAW** feeds the real plugin code a 130 bpm transport and renders audio through it.

| Program | What it checks | How to run |
|---|---|---|
| `LfoAudioTest` | **688 audio checks** covering null and silence, level in against level out, distortion and latency measurements, all three Multiband types, clicks on 29 kinds of change, block sizes, stability, bad input, fuzzing, timing, MIDI, sidechain, the sidechain and MIDI triggers, Align, Ring mod, Spectral duck and Adaptive (also at 44.1 to 192 kHz and odd block sizes, and in saved projects), kick attacks with Spectral duck, pinned points with the editor closed, split automation across block sizes, bypass with delays, gain, polarity, clipper, meters, Auto Curve (including Maximize), the held graph and mix-check views, saving and loading (including damaged data), real-time safety and CPU worst cases | `build/LfoAudioTest_artefacts/Release/LfoAudioTest` |
| `tests/envelope_test.cpp` | The curve model, presets, Auto Curve fitter, overlap marker and saved-text check | `clang++ -std=c++17 tests/envelope_test.cpp -o envtest && ./envtest` |
| `tests/crossover_test.cpp` | Crossover maths for all slopes, mixed slopes and drawn responses | `clang++ -std=c++17 tests/crossover_test.cpp -o xotest && ./xotest` |
| `LfoMonkey` | Random UI actions, automation and project loads while audio runs on another thread. Most useful with sanitizers | `build/LfoMonkey_artefacts/Release/LfoMonkey [seed] [actions]` |
| `LfoBench` | CPU per block, plus quick sanity checks | `build/LfoBench_artefacts/Release/LfoBench` |
| `LfoSnap` | Renders the editor to PNGs and tests it with synthetic mouse events. Add `readme` to make the README's screenshots instead, from a made-up test sound | `build/LfoSnap_artefacts/Release/LfoSnap <output-folder> [readme]` |

The programs that need JUCE are built with `-DFREELFO_BENCH=ON`. On every push, GitHub Actions builds for Windows and macOS runs the two unit tests and the Live Sync companion test (`node tests/live_sync_test.js`), and runs `LfoAudioTest` (on macOS for Apple Silicon and, through Rosetta, Intel). Timing limits are relaxed there because shared machines are noisy.


### Building from source

You need CMake 3.22 or newer, a C++17 compiler (Xcode command line tools, or Visual Studio with the C++ workload) and, the first time, an internet connection so CMake can download JUCE 8.

```bash
# plugin (VST3) and standalone app
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --parallel

# the same, plus the test programs
cmake -B build -DCMAKE_BUILD_TYPE=Release -DFREELFO_BENCH=ON
cmake --build build --config Release --parallel
build/LfoAudioTest_artefacts/Release/LfoAudioTest
```

On Windows, add `-A x64` to the configure step and use the `.exe` paths. Output goes to `build/FreeLfoTool_artefacts/Release/`.


### Project layout

```
Source/
  PluginProcessor.*     the audio engine: the block loop, latency, bypass, structure switches
  ProcessorParameters.cpp  the parameter list and the linked controls' names
  ProcessorRender.cpp   the Full Band and Multiband render paths
  ProcessorTrigger.cpp  sidechain and MIDI trigger
  ProcessorAlign.cpp    delay lines, Align and Adaptive
  ProcessorRecording.cpp   what the graph draws
  ProcessorState.cpp    curves, undo, Auto Curve, saving and loading
  ProcessorDsp.h        small helpers shared by those files
  ParamUtils.h          changing a setting as one gesture
  LiveLink.h            the link to the Max for Live companion
  Envelope.h            the curve model (no JUCE; unit-testable)
  Crossover.h           the Linkwitz-Riley band splitter (no JUCE; unit-testable)
  DynamicEq.h           the zero-latency Dynamic EQ multiband type (no JUCE)
  LinearPhaseCrossover.h the Linear phase multiband type: FIR filters on FFTs (no JUCE)
  TriggerDetector.h     finds kicks in the sidechain for the trigger (no JUCE)
  AutoAlign.h           compares kick and bass timing for Align and Adaptive
  AlignPanel.h          delay, polarity measurement and Adaptive controls
  KickFxPanel.h         Spectral duck and Ring mod controls
  SpectralDuck.h        frequency-selective ducking from the sidechain kick
  ZeroPhase.h           FFT for the time-aligned Multiband kick display
  TriggerPanel.h        the Trigger key and its panel: switch, threshold meter, hold-off
  ControlStrip.h        the layout of the knobs, the Rate group and Auto Curve under the graph, shared by both tabs
  Theme.h               colours, sizes and typography for both themes
  KickToCurve.h         "curve from kick": the sidechain analysis (no JUCE; unit-testable)
  SavedText.h           checks saved project text before JUCE reads it (no JUCE; unit-testable)
  Overlap.h             where the kick and the output compete or cancel, for the hatching (no JUCE; unit-testable)
  Headroom.h            how far Maximize may open the curve (no JUCE)
  Spectrum.h            FFT analyser for the live spectrum (no JUCE; allocation-free)
  PluginEditor.*        the window: top bar, Full Band / Multiband selector, knobs
  EnvelopeEditor.*      the curve editor (points, handles, snapping, drawing)
  MultibandPanel.*      the frequency strip and the multiband tab
  LevelMeter.h          the IN / OUT peak meters (segmented bars with a clip lamp)
  PaperLookAndFeel.h    how everything is drawn: knobs, menus and the custom controls
  Presets.h             the factory curves and multiband presets (no JUCE)
  PresetMenu.*          the Presets popup and your saved presets
  Fonts.h               the bundled fonts: Inter, IBM Plex Sans Condensed and IBM Plex Mono
Assets/Fonts/           the font files (Regular and SemiBold of each), plus their licenses
tests/                  the test programs and the shared fake DAW
docs/images/            screenshots used in this README
.github/workflows/      CI: builds and tests on Windows and macOS
```

