# MUVMNT LFO

[![Latest release](https://img.shields.io/github/v/release/baggofficial/MUVMNT-LFO?include_prereleases&label=release&color=f2c94c)](https://github.com/baggofficial/MUVMNT-LFO/releases)
[![Build status](https://img.shields.io/github/actions/workflow/status/baggofficial/MUVMNT-LFO/build.yml?branch=main&label=build)](https://github.com/baggofficial/MUVMNT-LFO/actions/workflows/build.yml)
[![Platforms: Windows and macOS](https://img.shields.io/badge/platform-Windows%20%7C%20macOS-4c8eda)](#install)
[![Format: VST3](https://img.shields.io/badge/format-VST3-8a63d2)](#install)
[![Language: C++17](https://img.shields.io/badge/C%2B%2B-17-f34b7d)](#for-developers)
[![Framework: JUCE 8](https://img.shields.io/badge/framework-JUCE%208-8dc63f)](https://juce.com)
[![License: AGPL-3.0](https://img.shields.io/badge/license-AGPL--3.0-3da35d)](https://github.com/baggofficial/MUVMNT-LFO/blob/main/LICENSE)

MUVMNT LFO is a free, open-source VST3 for sidechaining and rhythmic volume shaping on Windows and macOS. Draw a curve to duck the bass on every beat, or route in a kick and let each hit start the curve. The default Full Band mode adds no latency. Made by [BAGG](#about-bagg).

## Download

### [Download for Windows](https://github.com/baggofficial/MUVMNT-LFO/releases/download/v0.1.12-beta/MUVMNT-LFO-v0.1.12-beta-windows-vst3.zip) &nbsp;·&nbsp; [Download for macOS](https://github.com/baggofficial/MUVMNT-LFO/releases/download/v0.1.12-beta/MUVMNT-LFO-v0.1.12-beta-macos-vst3.zip)

**0.1.12 beta** · [Installation](#install) · [FL Studio setup](#sidechain-your-kick-fl-studio) · [User guide](#using-it) · [Release notes](https://github.com/baggofficial/MUVMNT-LFO/releases/tag/v0.1.12-beta) · [Other versions](https://github.com/baggofficial/MUVMNT-LFO/releases)

![Full Band with a blue point selected on the rising curve over the grey input and pitch-coloured output](docs/images/single-dark.png)

**New in 0.1.12** — A [MIDI trigger](#midi-trigger) lets MIDI notes start the curve, in Sync, Hz and Multiband. Audio processing and latency are unchanged unless you switch it on.

## Features

- [**Full Band and Multiband**](#which-mode-should-i-use) — One curve for the whole signal or separate curves for two or three frequency bands.
- [**Sync, Hz and MIDI**](#timing-and-midi) — Tempo sync, free-running modulation and MIDI retrigger in Full Band Hz mode.
- [**Audio and MIDI trigger**](#sidechain-trigger) — Follows off-grid kicks or MIDI notes, with optional Pre-duck to clear the attack.
- [**Auto Curve**](#auto-curve) — Builds editable curves from your kick and bass. [Maximize](#maximize-full-band) accounts for peaks and cancellation.
- [**Phase alignment**](#align) — Matches bass timing and polarity to the kick, once or on every hit.
- [**Spectral duck and Ring mod**](#kick-fx) — Cuts competing frequencies from 30 to 400 Hz or modulates gain with the kick waveform.

![Multiband with draggable crossover frequencies and band levels above the selected band's curve](docs/images/multiband-dark.png)

<details>
<summary><b>More screenshots · Dynamic EQ, kick overlap, summed output, presets and light mode</b></summary>

**Dynamic EQ** uses a fixed gentle slope at each split.

![Multiband with Dynamic EQ selected and the frequency response shown above the curve](docs/images/multiband-dyneq-dark.png)

**Kick overlap** marks where the kick and bass are both loud.

![Gold hatching where the sidechain kick overlaps the ducked bass](docs/images/kick-overlap-dark.png)

**Kick + output** shows where the two signals together exceed full scale.

![Red marks on peaks where the sum of the kick and output exceeds full scale](docs/images/kick-output-dark.png)

**Multiband presets** let you change all bands at once or just the selected curve.

![Preset menu with all-band presets on the left and individual shapes on the right](docs/images/presets-dark.png)

**Light mode** is available from the half-moon button in the top bar.

![Full Band in the light theme](docs/images/single-light.png)

</details>

## Install

**Windows (VST3, 64-bit)**
1. [Download the Windows file](https://github.com/baggofficial/MUVMNT-LFO/releases/download/v0.1.12-beta/MUVMNT-LFO-v0.1.12-beta-windows-vst3.zip) and unzip it.
2. Copy the `MUVMNT LFO.vst3` folder to `C:\Program Files\Common Files\VST3\`.
3. Rescan plugins in your DAW.

**macOS (VST3, macOS 11 or newer, Apple Silicon and Intel)**

The Mac version passes the automated tests, but has only been **tried a bit by hand**: in FL Studio on an Apple Silicon Mac.
1. [Download the macOS file](https://github.com/baggofficial/MUVMNT-LFO/releases/download/v0.1.12-beta/MUVMNT-LFO-v0.1.12-beta-macos-vst3.zip) and unzip it.
2. Copy `MUVMNT LFO.vst3` to `~/Library/Audio/Plug-Ins/VST3/` (in Finder: **Go > Go to Folder**).
3. Apple has not notarised the build, so macOS is likely to block it. If you trust the download, remove the block in Terminal:
   ```bash
   xattr -dr com.apple.quarantine "$HOME/Library/Audio/Plug-Ins/VST3/MUVMNT LFO.vst3"
   ```
   If macOS still blocks it, open **System Settings > Privacy & Security**, scroll down to the message about `MUVMNT LFO.vst3` and click **Open Anyway**. You may need to do this more than once, once for each file inside the plugin. Older macOS versions call it System Preferences > Security & Privacy. [This video](https://www.youtube.com/watch?v=HSGumpXMFK8) shows the steps.
4. Rescan plugins in your DAW.

Logic Pro and GarageBand can't load it, because they need Audio Units. AU, AAX and CLAP are not available yet.

## Sidechain your kick (FL Studio)

The walkthrough shows an earlier version of the editor. The routing steps are the same in 0.1.12.

![Routing the kick to MUVMNT LFO in FL Studio and checking for the gold kick waveform during playback](docs/images/sidechain-setup-fl-studio.webp)

1. In the mixer, select your **kick's** track. Then right-click the routing arrow at the bottom of the track you want to duck, such as your bass, and choose **Sidechain to this track**.
2. Add **MUVMNT LFO** to the bass track.
3. In the plugin's wrapper settings, open **Processing**. Under **Connections**, set **2. Sidechain** to your kick, and check that the dot beside it is lit.
4. Press play with the plugin window open. Your kick appears on the graph in gold.

In other DAWs, route your kick into the plugin's sidechain input in the same way. Only FL Studio has been tried by hand.

By default the sidechain only shows your kick and feeds **Auto Curve**, and the curve follows your DAW's tempo. To make each kick start the curve instead, switch on the [sidechain trigger](#sidechain-trigger).

### Ableton Live Sync companion (development build)

Live can report a beat position that leads the audio after a plug-in with lookahead. [MUVMNT Live Sync](MaxForLive/MUVMNT%20Live%20Sync.amxd) is an optional Max for Live audio effect for Live 12 with Max 9 that corrects this. **It needs a MUVMNT LFO build that includes the link (this development version).** Download the device from the [release page](https://github.com/baggofficial/MUVMNT-LFO/releases/tag/v0.1.12-beta) or build it with `python3 MaxForLive/build.py`.

1. Keep Delay Compensation on. Drop one copy of the Max device on Main. That's all: there's nothing to configure or click, and new MUVMNT LFO instances are picked up by themselves.
2. The device shows how many instances are linked. Linking happens while Live is stopped, so stop playback after adding an instance and give it a few seconds. Don't change the chain during an export.
3. Save the device in your default Live template if you want it in every new Set. If two copies are in the Set, the one with the lowest ID that is switched on works and the other shows "Inactive".

**How it finds the instances.** Live can't tell a plug-in which device it is. So MUVMNT LFO (only when it runs inside Live) and the Max device talk over UDP on your own computer (ports 47431 and 47432; the plug-in listens on 127.0.0.1 only). The device asks one instance at a time to briefly report a different latency to Live, sees which device in the Set changed, and then sends that instance its correction. Latency reported to Live returns to normal right after. If the device is removed or switched off, the instances drop the correction by themselves within a few seconds. A firewall that blocks local UDP would stop the link, and then MUVMNT LFO behaves as it does without the device.

<details>
<summary>Tested in Live 12.4.17 on macOS</summary>

<br>

A 1 kHz tone went through Limiter lookahead devices, then MUVMNT, and I compared offline exports with a MUVMNT that has no earlier device.

- **Without the companion** the curve ducked early by the full upstream delay: 5 ms after one Limiter, 11.6 ms after two.
- **With the companion** the exports matched the reference to within 2 sample-values (16-bit rounding), at 167 and 120 bpm, and again after the Limiter was removed.
- **Real time:** a recording through Live's Resampling input showed the same on/off difference. One early take made right after linking showed no correction and did not repeat, so wait a few seconds after changing a chain.
- **Two instances on one track:** one before and one after a Limiter got 0 and 256 samples, and the export matched.
- **Group track:** MUVMNT on a group follows its slowest child. With a Limiter on the child it matched, and with the companion off it ducked 5 ms early.
- **Return track:** Live delays a return to match the slowest track in the Set, whatever the send levels are, and the companion does the same. With two Limiters on a track it matched. With no latent track the return still ducked 8 ms early and the companion could not see why, so returns can be off when something delays audio without reporting it.
- **Not checked:** other Live versions, Windows, racks and automated tempo.

</details>

The companion reads nearby device latencies in samples and adjusts the Sync clock for Full Band and Multiband. It adds no audio delay. The effect leaves Phase Offset, Hz, sidechain Trigger and other hosts’ timing alone. 

**What is and isn't covered (first version):**

- Any number of instances, on audio and MIDI tracks, serial paths inside racks, Group tracks (after the slowest child) and Return tracks (after the slowest track in the Set).
- **Not covered:**
  - **Main track:** a MUVMNT on Main is skipped.
  - **Drum Rack return chains** and the sidechain *Audio From* latency are not followed.
  - **Track Delay:** the mixer's Track Delay setting is not read.
  - **Routing between tracks:** other tracks routed into a group, and one track feeding another through its output routing, are not followed.
  - **Sidechain routing:** the sidechain input is not followed.
  - **Tempo automation:** tempo changes during the delay are ignored.
  - **Returns:** a latency that Live applies without reporting it can leave a return off by a few ms.
  - **Other hosts:** other Live versions, Windows and macOS Intel builds are untested.

Use the sidechain Trigger for actual kick timing when routing is complex.

To rebuild the self-contained device, run `python3 MaxForLive/build.py`. Run `node tests/live_sync_test.js` to check the packaged script and simulated device chains.

### Sidechain trigger

Use **Trigger** when the kick falls between beats or skips a beat. Open **Trigger** above the graph and switch on **Sidechain trigger**. Play the quietest kick you want to catch and drag the yellow **Threshold** marker just below its peak.

![Trigger panel with an 8 ms Pre-duck setting and the gold KICK line near the start of the curve](docs/images/trigger-dark.png)

The example uses 8 ms of Pre-duck. Use **Auto pre-duck** to set it for your own kick.

- **Sidechain trigger** is off by default. When enabled, each detected kick starts the curve in any rate mode. The curve plays once and waits for the next kick.
- **Threshold** sets the level a kick has to reach. The meter works even with Trigger off. Double-click the marker to reset it.
- **Hold-off:** the shortest time between two kicks (5 to 500 ms). The default 60 ms suits 1/16 rolls at up to about 200 bpm.
- **Pre-duck** (0 to 30 ms, 3 ms by default) delays the sound so the curve can start before the kick, which keeps the first milliseconds of the kick clear. Set it to 0 for no delay at all. Your DAW receives the delay for compensation. In Linear phase it uses the existing delay.
- **KICK line** marks the estimated start of the kick. Drag the handle at the top to set Pre-duck or double-click it to reset. Try the **Pre-duck pump** preset, or draw a fall from full volume to silence inside the tinted area. A shorter cycle gives you more room to draw.
- **Double-click the dashed line** to pin a point at zero. Drag it vertically to adjust the level or double-click it to remove it. While Trigger waits for a kick, the playhead rests at the start of the cycle.
- The lamp in the panel and on the **Trigger** key flashes on every kick it finds.

How the curve plays: the **Rate** sets how long the whole curve takes (a note value follows your tempo, or Hz). A curve always ends at the height it starts at, so the default pump ends with a drop back to 0 that sets up the next loop. That closing drop is not played: the curve plays up to the point before it and holds there (full level, for the default pump). A curve whose last stretch rises or stays level (like **Late rise** or **Pre-duck pump**) plays all the way. Offset still moves the start. In Multiband every band restarts together, each with its own curve and rate.

The detector adds no latency. By default it listens mainly below 150 Hz, so hats are less likely to set it off. Turn on **Full band** if your kick is mostly click and the sidechain carries only the kick. Set **Threshold** below the quietest hit you want to catch. With no sidechain connected, the plugin runs as if Trigger were off.

**Keeping the attack clear.** Detection takes time, especially with a soft attack. The plugin looks back up to 25 ms to estimate when each kick started. **Auto pre-duck** adds 2.5 ms to the measured lag so the sound can duck before the kick reaches the output. The quick dip holds for 5 ms, even with a long **Smooth** setting. With Pre-duck off, some of the sound can still overlap the attack.

A pinned point follows Pre-duck and the cycle length even with the editor closed. Check the gold waveform against the KICK line on layered kicks. A gap of more than about 6 ms between the click and the body can throw off the estimate.

### MIDI trigger

Switch on **MIDI trigger** in the same panel to start the curve from MIDI notes instead of, or as well as, a kick. Every note-on starts the curve once, in Sync, Hz and Multiband, and then it waits for the next note. Use it for ghost notes or a kick pattern that doesn't line up with the grid. Send the notes to the track's MIDI input. A chord counts as one hit and note-offs are ignored. It uses the same Pre-duck as the sidechain trigger (3 ms by default, and the only latency it adds). The older **MIDI retrigger** (Full Band Hz mode) keeps looping instead of playing once, and stands aside while a trigger is on.

**In FL Studio**, MIDI doesn't reach an effect plugin by default, so send it through a port:

1. **Make the notes.** In the Channel Rack, add a **MIDI Out** channel (the + button, then MIDI Out). In its settings, set **Port** to a number, for example 1. Draw your ghost notes for it in the Piano Roll. The pitch doesn't matter, because every note-on counts.
2. **Let the plugin listen.** Open MUVMNT LFO in the Mixer insert. Click the small gear or arrow icon at the top left of the plugin window, which opens FL's plugin wrapper settings. Go to the **MIDI** tab and set **Input port** to the same number as the MIDI Out channel.
3. **Switch it on.** In the plugin, click **MIDI trigger** in the Trigger panel. Press play. The curve should fire on each note and rest at full level in between.

### Align

If the low end sounds thin when the kick and bass play together, route the kick to the sidechain and open **Align**. Play a section where the bass overlaps the kick’s tail.

![Align panel with Auto align, a manual delay of 3.40 ms and Adaptive switched off](docs/images/align-dark.png)

- **Auto align** listens for a second, then sets the delay and polarity once. It compares the kick’s tail and the bass below 150 Hz and chooses the shortest delay that performs nearly as well as the best match.
- **Delay** moves the bass back by 0 to 20 ms while the curve keeps its timing. To flip the input polarity manually, click **Ø** below the gain knobs.
- **Adaptive** repeats the measurement on each kick as the bass changes notes. The panel shows the latest result and greys out manual Delay while Adaptive controls it.

Adaptive uses the Trigger panel’s **Threshold**, **Hold-off** and **Full band** settings even when Trigger is off. Alignment always compares the low end. It analyses 180 ms after each hit and crossfades to the new settings over 10 ms.

**Adaptive adds 200 ms of latency** and reports it to your DAW. It’s off by default and unavailable in Linear phase. In Sync mode the curve stays aligned with the delayed audio. Pre-duck uses the same look-ahead without adding more latency, even with Trigger off. Double-click the dashed KICK line to pin a point to it.

### Kick FX

Both effects follow the sidechain kick and add no latency. Use them with a curve, or leave the curve flat at full level to hear the effects on their own.

**Spectral duck** listens to eight overlapping bands between 30 and 400 Hz. It cuts most where the kick is strongest and leaves bands more than 18 dB below the strongest one alone. The cut happens before the curve applies its gain, so the filters can't bring the bass back through a fully closed curve. **Length** runs from 30 to 500 ms (150 ms by default). The cut holds for the first half and fades over the second.

**Ring mod** turns the sound down as the kick waveform gets louder. **Amount** sets the depth. At minimum **Smooth**, the sound comes back between individual swings of the waveform. Turn it up to follow the kick's overall envelope. Lower **Sensitivity** to let more of the sound through during a quiet tail. **Length** limits the effect to a window with the same fade as Spectral duck, or follows the whole kick at the maximum setting.

Open **Kick FX** during playback to see both effects. The blue strip shows the strength of the spectral cut, including the Amount setting. The purple line shows Ring mod’s gain on the same scale as the curve.

![Kick FX during playback with Spectral duck at 75% and Ring mod at 65%, showing the blue strip and purple gain trace](docs/images/kick-fx-dark.png)

## Using it

[Sidechain setup](#sidechain-your-kick-fl-studio) · [Auto Curve](#auto-curve) · [Full Band and Multiband](#which-mode-should-i-use) · [Troubleshooting](#troubleshooting)

For a kick on every beat, start in **Full band** with **Rate** set to **1/4**. At **100% Depth**, the bottom of the graph is silence and the top is full volume. Drag a point on the rising part of the curve to the right to bring the bass back later.

Double-click to add a point. Drag the point to move it or use its blue Bézier handles to bend the curve. The selected point fills blue. A gold ring marks a point pinned to the KICK line. Click empty space to hide the controls and click the curve to show them again.

**Presets** includes 20 factory shapes and 8 all-band presets. You can save your own and copy curves between instances.

### Timing and MIDI

**Rate** sets the length of one cycle. Sync follows your song from 8 bars down to 1/64, with dotted and triplet options. Hz runs freely from 0.01 to 40 Hz. Switching between them keeps the closest available speed.

In Full Band Hz mode, **MIDI retrigger** restarts the curve on each MIDI note-on. This lets a separate MIDI pattern control the rhythm without an audio sidechain. When [Sidechain trigger](#sidechain-trigger) is active, audio hits take priority.

**Depth** blends in the curve. **Smooth** softens abrupt changes. **Offset** shifts the curve within the cycle. **Scope opacity** changes only how strongly the waveforms show up.

<details>
<summary><b>All controls</b></summary>

| Do this | To get this |
|---|---|
| Double-click empty space | Add a point |
| Drag a point | Move it. The first and last points share the same height |
| Double-click a point | Delete it (the first and last points stay) |
| Double-click the first or last point | Toggle easy-ease (flat tangents) |
| Drag a handle | Bend the curve; the opposite handle follows on smooth points |
| Shift while dragging a handle | Break the handles apart |
| Double-click a handle | Join the two handles again: the one you click stays, and the other lines up with it (as far as the graph allows). A handle that has become too short to see comes back |
| Option/Alt or Ctrl while dragging a handle | Snap the handle's tip to the grid |
| Hold Option/Alt while dragging or adding a point | Snap to the grid (reversed if the **Snap** button is on) |
| Magnet button (top bar) | **Snap** to the grid, on or off |
| Drag the number next to the magnet | Set the number of grid lines (2 to 64) |
| Click empty space / click the curve | Hide / show all points and handles |
| **Bezier handles** switch | Switch between handles and Simple mode (the curve is converted) |
| Drag a diamond (Simple mode) | Bend that segment; double-click to straighten |
| Ctrl/Cmd+Z, Shift+Ctrl/Cmd+Z or Ctrl+Y, or the top-bar arrows | Undo / redo curve edits (last 50 steps) |
| **Presets** | Pick or save a curve, copy or paste |
| **Reset Curve** | Restore the current curve to its default |
| Double-click or right-click a knob | Type an exact value. Try `1/8` or `1 bar` for Rate, or `37.5%` for Depth, Offset and Scope opacity. Right-click also has Reset and your DAW's options, such as automation, if it provides them |
| Ctrl/Cmd-click or Alt-click a knob | Reset it |
| **Trigger** (top bar, left of the curve tools) | Open the sidechain trigger panel: on / off, threshold, hold-off |
| **Note / Hz** switch (left of Rate) | Rate synced to the song, or in Hz. In Full Band, Hz mode adds a **MIDI retrigger** switch |
| **•** / **3** (right of Rate, in Sync) | Dotted / triplet |
| **Simple** / **Detailed** / **Maximize** under Auto Curve | Make a curve from the sidechain kick (Maximize: Full Band only) |
| Eye button (top bar) | Hide / show the curve. It keeps shaping the sound, and can't be edited while hidden |
| Playhead button (top bar) | Hide / show the line that moves across the graph |
| **+** button (top bar) | Show the kick and the output added together |
| Two-waves button (top bar) | Turn the red cancellation warning on or off |
| Kick-wave button (top bar) | How the sidechain kick is drawn: in Multiband the whole kick (default), the selected band's part, or hidden; in Full Band shown or hidden |
| **Full Band / Multiband** | One curve for the whole sound, or one per band |
| Click the end-of-cycle meter | Show or hide the end-zone bar |
| Small knobs under the meters | Input / output gain; double-click, Ctrl/Cmd-click or Alt-click resets to 0 dB, right-click for options |
| **Ø IN** | Reverse the input's polarity (filled while on) |
| **Clipper** (Multiband) | Cycle the output clipper: Off / Soft / Hard |
| **Active** | Toggle processing. Switch it off to hear the dry signal |
| Half-moon button | Light / dark theme |
| **60 / 30 fps** | Window animation speed; 30 uses less CPU. The sound is not affected |
| Drag the bottom-right corner | Resize the window (880x500 to 2000x1300) |

The theme, frame rate and window size are remembered.

</details>

### Auto Curve

1. Route your kick into the plugin's sidechain ([how to in FL Studio](#sidechain-your-kick-fl-studio)).
2. Set **Rate** so one cycle holds one hit (usually 1/4 for a kick on every beat).
3. While the project plays, press **Simple**, **Detailed** or **Maximize**.

It reads the audio once, when you press: the last full cycle of the kick and, for Detailed and Maximize, your sound over the last four cycles. It doesn't keep following the audio. It changes only the curve (in Multiband, only the selected band), and one undo brings the old one back. Treat the result as a starting point and adjust it by ear.

| | Simple | Detailed |
|---|---|---|
| Looks at | the kick only | the kick **and** your sound |
| Curve | 3 to 6 points: down while the kick is strong, then one smooth rise | up to 16 points: follows how much room is left, including dips where both are loud again |
| Gives you | a predictable duck with plenty of room for the kick | more of your sound, mostly when it is plucked, rhythmic or fading in. With a steady, loud sound the two keep about the same amount |
| Watch out for | ducking more than needed | it's fitted to the last four cycles, so press it again where the notes or rhythm change. It's also more detailed to edit by hand |

- **Levels:** Simple and Detailed duck fully at the kick's loudest moment (at 100% Depth). Detailed measures the kick and your sound each against its own peak, so send levels don't matter; it assumes the two are about equally loud in your mix. If your sound is silent, it assumes full level. It compares peaks, not frequencies or perceived loudness, so it can't guarantee against clipping or masking.
- **The end of the cycle:** curves for a single hit end with a short drop just before the loop point. If the kick is still ringing there, Detailed stays at the room it leaves instead of jumping to full first. If a sharp kick on the beat seems to start a few milliseconds early, Simple stays silent up to the loop point, while Detailed ends its drop right at it.
- **Other settings:** Depth, Smooth, Offset and Rate stay as they are. Lower Depth for gentler ducking, and remember that Smooth delays the shape.
- **Long kicks and several hits (Detailed only):** it can handle kicks still ringing when the next one comes (many hard-techno kicks and 808s at fast tempos) and up to four hits per cycle. A kick that stays loud leaves little room, so your sound stays well down and rises late. With a kick on every beat, a 1/4 rate is still the most accurate.
- **Window:** it only records while the plugin window is open.
- **When it refuses:** it says why and changes nothing. Reasons include no sidechain, silence, less than a full cycle recorded since the window opened or the rate or offset changed, a hit still ringing at the loop point, too little kick in the selected band, or a signal that never fades enough or has more than one hit per cycle. Detailed accepts some of the last two (see above), but still refuses a kick that never dies down, a steady bass line, more than four hits, or hits too close together to follow with 16 points.

#### Maximize (Full Band)

Use **Maximize** when the kick and bass play the same pattern for a few beats. It checks how the two signals add together at different bass levels over the last four cycles. This takes their timing, phase and relative levels into account.

For a single kick it holds the curve down for the first 30 ms, then brings the bass back wherever there’s room. If the bass would clash with the kick again later, the curve dips just before that clash. It smooths over very short gaps between waveform peaks to avoid rapid changes in gain.

- **Peak** — The aim is to keep the sum close to the louder signal’s own peak.
- **Cancellation** — Where the kick is clearly audible, the aim is to keep it within about 2 dB of its original level.
- **Polarity** — If flipping **Ø IN** would keep at least 8% more of the recorded sound’s energy, a tip suggests trying it. Nothing changes automatically. If you flip it, play a few beats and press **Maximize** again.
- **Changing notes** — A clash on any of the recorded beats can limit the curve at that point. Try **Detailed** too if the bass changes phase or rhythm on every beat.
- **Long kicks and several hits:** when it can't shape these itself, it uses Detailed's method and says so.
- **Press it again** after changing the notes, levels, kick timing or polarity, once a few beats have played.
- **Limits:** it hears the two as they reach the plugin, in mono. It doesn't allow for Smooth, and below full Depth your sound may not be ducked far enough to stay within the peak limit. Later changes in your mix aren't included, so check your meters and use your ears.

<details>
<summary><b>Multiband</b></summary>

- **Select and split:** click a coloured region to edit that band. Move a split by dragging its line, slope box or frequency. With two bands the split goes up to 12 kHz; with three, the low split stops at 1 kHz.
- **Slopes (Crossover only):** click a slope box to choose 6, 12, 24, 48, 72 or 96 dB/octave for each split.
- **Spectrum:** the grey fill is the input; the blue line is the output after ducking. The strip also shows each band's filter response.
- **Band volume:** drag a band's line up or down (-12 to +6 dB, Shift for fine control; double-click, Ctrl/Cmd-click or Alt-click resets it). It sets the balance without changing the curves. Presets and Reset Curve leave it alone, and your DAW can automate it.
- **Solo:** press **S** beside a band's name. Several bands can be soloed.
- **Linking:** the chain beside Rate, Depth, Smooth or Offset makes every band use one value, copied from the one you're viewing. Your DAW then lists it as "All Bands ..."; it is the Mid parameter (Low with two bands), so automate it with the link on.
- **All-band presets:** one click sets every band's curve and the band count (a 2-band preset leaves the mid curve alone). Rates, depths and splits stay put.
- **Defaults:** a house-style pump where the lows stay ducked longest and the highs recover fastest.

</details>

<details>
<summary><b>Waveforms, meters and gain</b></summary>

- **Waveforms:** the input is drawn faintly, folded onto the LFO cycle, with the plugin's output over it. In Full Band the output is coloured by pitch (a rough estimate: red lows through to blue highs); in Multiband, by band. **Scope opacity** sets how strong they are. A grey line shows the actual gain after Depth, Smooth and Offset.
- **Sidechain and overlap** — The gold outline shows the kick. Gold hatching marks where the kick and ducked output are both loud relative to their own peaks. Hiding the kick also hides the gold hatching. These display controls leave the audio unchanged.
- **Multiband kick view** — The kick button cycles between the whole kick, the selected band and a hidden outline. The hatching always compares matching bands. The filtered picture stays aligned with the kick, though a sharp hit can spread slightly on either side.

- **Red hatching (cancelling):** off until you switch on the phase warning button. It marks where adding the kick to the output makes the sum at least 2 dB weaker than the louder of the two alone, so polarity, timing and phase count. Red replaces gold. In Multiband it compares the whole output with the whole kick, so it can come from a band other than the one shown.
- **Kick + output:** the **+** button shows the output and the sidechain added together, as mono, as they reach the plugin (in Multiband, the whole output and the whole kick). Red lines above and below the graph mark where the sum goes past full scale. That doesn't necessarily mean your final mix clips.
- **Hide curve:** the eye button hides the curve, points and handles so the audio is easier to see.
- **While stopped:** when your DAW stops, the graph keeps what was recorded with the window open. Sounds you preview while stopped are still shaped, but the graph doesn't move.
- **End-of-cycle meter:** shows where the output waveform is when the curve drops; the large arrow is the newest cycle. Near the centre is safe. Yellow, orange or red means the wave is still swinging, which can click: duck harder at the end, ease the fall or add some Smooth. Click it for an **end-zone bar** showing the range over the last 4% of the cycle. In Multiband it follows the selected band.
- **IN / OUT meters:** peak meters up to 0 dB in Full Band and +6 dB in Multiband, where adding bands and boosting them can go over. The red lamp lights for two seconds on any peak above 0 dBFS.
- **Gain knobs:** -24 to +24 dB. Input gain comes before everything else; output gain comes before the clipper.
- **Ø IN:** flips the input's polarity, not the sidechain's. You'll only hear it where the sound plays with another one, such as a bass under a kick. It adds no delay and switches without clicks.
- **Clipper:** Soft (linear up to -2 dB, then a smooth shoulder) or Hard (flat at 0 dB). It's off by default. It doesn't oversample, so loud high frequencies clipped hard can fold back as aliasing (a 10 kHz tone 1 dB over the ceiling gives about -26 dB of it); bass and kicks barely do.

</details>

## Which mode should I use?

Start with **Full Band**. Switch to **Multiband** if you need different ducking for the lows, mids and highs. The plugin reports zero latency until you turn on the Trigger, which brings its 3 ms **Pre-duck** (set it to 0 for none). Only **Pre-duck**, **Adaptive** and **Linear phase** add host-compensated delay.

| You want | Try |
|---|---|
| Classic sidechain pumping on one sound | Full Band |
| Hard, clean ducking of only the lows | Multiband, Crossover |
| Gentle movement on a full mix, keeping drums close to the original | Multiband, Dynamic EQ |
| Hard band ducking with kicks and transients keeping their shape at the splits, when latency is fine (mixing, not recording) | Multiband, Linear phase |
| Blending with a dry copy outside the plugin | Full Band |

<details>
<summary><b>The trade-offs in detail</b></summary>

### Full Band

With the optional processing off, one gain curve shapes the whole signal without filtering or adding latency. As with any volume shaper (and with each band in Multiband):

- **Clicks:** a very fast drop or rise can click, especially on bass and 808s. Ease the edge or add some Smooth.
- **Too much Smooth** rounds off the shape and delays it, so the pump feels less tight.
- **Very fast, deep movement** (fast Hz rates, hard gates) changes the tone as well as the volume.
- **It ducks everything together**, so hats and vocals in the same audio dip with the bass.

### Multiband: Crossover (default)

**Good for:** the clearest separation, such as ducking the lows hard while barely touching the highs.

- **Phase shifts even with flat curves** near the splits (except at 6 dB). No latency is reported, because the shift differs by frequency and your DAW can't compensate for it.
- **Drums can feel a bit softer**, often subtly. Compare with bypass, which skips the filters (Depth 0 doesn't).
- **Peaks can get higher** even with nothing ducked: about 4 to 6.5 dB in a test with a clipped 55 Hz bass (no rise at 6 dB). Watch the OUT meter, lower OUT, or use the Clipper, which adds distortion when it works.
- **Parallel blending can cancel frequencies** (every slope except 6 dB), including a dry duplicate or an outside wet/dry mix. Use Depth instead if you want less effect.
- **Steeper slopes** separate better but shift more and use more CPU. Around a 150 Hz split the delay is roughly 3 ms at 24 dB, up to about 8 ms at 48 dB and 19 ms at 96 dB; at 2.5 kHz and 24 dB it's about 0.2 ms. **24 dB is a good starting point.** The 6 dB bands overlap a lot.

### Multiband: Dynamic EQ

**Good for:** staying close to the original, especially on full mixes and drums. It works like an EQ that moves with your curves.

- **Flat curves leave the audio untouched**, bit for bit (band volumes and gain knobs at 0 dB, Clipper and Ø IN off), with no added latency.
- **It still shifts phase when the bands are at different levels**, like any EQ.
- **The bands are less separate:** the slope is fixed and gentle (about 12 dB/octave).
- **It ducks less deeply.** With a 200 Hz split and the low band fully ducked, 60 Hz drops about 21 dB (42 dB in Crossover at 24 dB) and 100 Hz about 12 dB (25 dB). For nearly no low end, use Crossover or raise the split, which affects more of the sound above it.
- **Keep three-band splits far apart**, or the mid band gets weaker and less focused.

### Multiband: Linear phase

**Good for:** the Crossover's clean separation without its phase shift, so kicks, drums and bass keep their shape where the bands meet. Best while mixing.

- **Adds latency:** about 48 ms at any sample rate. The plugin tells your DAW, which delays your other tracks to match, so everything stays in time. The LFO, the sidechain and bypass are all delayed by the same amount, so the ducking still lands on the beat.
- **Switching latency** can cause a short gap. Some DAWs only adjust compensation when playback stops. Pre-duck and Adaptive can also add latency in the other modes. In Linear phase, Pre-duck uses the existing delay and Adaptive is unavailable.
- **Monitoring through the plugin feels late** while you record or play live. Switch to Crossover for that.
- **Flat curves give back the input exactly**, only later (band volumes and gain knobs at 0 dB, Clipper and Ø IN off).
- **The same slopes** as Crossover (6 to 96 dB/octave), and about the same CPU as Crossover at 96 dB.
- **Steep slopes can ring a little just before a sharp hit** near a split (pre-ringing), as linear-phase filters do. Gentler slopes ring less, so if you hear a soft swell just before the kick, try a gentler slope or move the split.

### Band volumes

They work in every type, after the ducking. In Dynamic EQ they reach further into neighbouring bands, and unequal volumes shift phase even with flat curves. Boosting raises your peaks, so watch the OUT meter.

Trust your ears: match the volume and compare with bypass while the whole track plays.

</details>

## Performance

If you're short on CPU, try **30 fps** in the top bar or close the window. The audio keeps running at the same sample rate. Leaving a delay active during bypass still costs some CPU because the plugin keeps the delay buffers up to date.

<details>
<summary><b>Measurements</b></summary>

**Audio processing**, as a share of one CPU core, measured with 0.1.8 on an Apple Silicon Mac (stereo, Release build, 512-sample blocks). It excludes drawing the window. "Editor open" means only the extra audio analysis that feeds the displays.

| Mode | 44.1 kHz | 48 kHz | 96 kHz | 192 kHz |
|---|---|---|---|---|
| Full Band, editor closed | 0.033% | 0.034% | 0.068% | 0.136% |
| Full Band, editor open | 0.082% | 0.087% | 0.180% | 0.376% |
| Multiband 24 dB/oct, editor closed | 0.206% | 0.225% | 0.449% | 0.903% |
| Multiband 96 dB/oct, editor closed | 0.503% | 0.546% | 1.091% | 2.178% |
| Multiband 96 dB/oct, editor open | 0.606% | 0.663% | 1.280% | 2.492% |
| Multiband Dynamic EQ, editor closed | 0.116% | 0.126% | 0.253% | 0.504% |
| Multiband Dynamic EQ, editor open | 0.215% | 0.231% | 0.443% | 0.848% |
| Multiband Linear phase, editor closed | 0.506% | 0.586% | 1.215% | 2.464% |
| Multiband Linear phase, editor open | 0.593% | 0.673% | 1.341% | 2.707% |

The table excludes sidechain analysis. With a stereo kick on the sidechain, the Full Band audio thread used about **0.18%** of one core in a separate run. Turning on Spectral duck alone at 100% and 150 ms brought that to **0.42%**, or **0.29%** with Adaptive alone. These are averages from `LfoBench` at 48 kHz with 512-sample blocks and the editor's analysis enabled. They exclude drawing.

With 32-sample blocks at 48 kHz, Full Band used 0.052% of a core with the editor closed. These figures come from one machine and will differ on yours.

**The open window:** in an earlier test on an Apple M1 Pro with audio running, a test program showing it at the default size used about **24% of one core in Full Band** and **30% in 3-band Multiband** at 60 fps, or about 15 to 16% and 24% at 30 fps (whole process, audio included; two runs each, with other programs running). Closing the window removes this cost. It has **not been measured on Windows**, which draws differently.

**Size:** the macOS VST3 is about 6 MB for Apple Silicon. The download holds both Apple Silicon and Intel versions and is about 10 MB unzipped.

</details>

<details>
<summary><b>Test measurements in pictures · level, distortion, kick start, crossover, Spectral duck</b></summary>

The audio tests also measure the plugin the way an audio engineer would: level in against level out, distortion, aliasing, latency, and how a kick is handled. Set `LFO_PLOTS_DIR` and the test program writes the data; [make_report.py](tests/make_report.py) turns it into one HTML page (standard Python only), and can write the charts below as SVG files.

```bash
LFO_PLOTS_DIR=out ./build/LfoAudioTest_artefacts/Release/LfoAudioTest
python3 tests/make_report.py out docs/images/measurements
```

**Level and distortion.** With flat curves, output level follows input level in a straight line from -100 to 0 dBFS in every mode (error 0.0000 dB), and the neutral distortion plus noise is -149 to -152 dB, the limit of 32-bit audio. A sweep through the plugin is one clean diagonal line:

![Spectrogram of a sweep through the plugin with the clipper off: one clean diagonal line](docs/images/measurements/sweep_neutral.png)

**The output clipper does not oversample.** A 1 dB overdriven sweep shows harmonics and, where they pass the top of the spectrum, aliasing that folds back down. Bass and kicks barely alias; loud high frequencies do.

![Spectrogram of a sweep through the soft clipper, 1 dB over the ceiling, with harmonics and aliasing](docs/images/measurements/sweep_soft.png)

![Spectrum of a 10 kHz tone through the soft and hard clipper, with aliasing peaks](docs/images/measurements/m-tone-clipper.svg)

**Kick start.** The kick (green) and how loud the sound is (1 = full level, 0 = silent), in the first milliseconds of a kick. The red line is the sound without Pre-duck: it plays at full level until the detector finds the kick (0.33 ms in here), so a little leaks through. The blue line is the sound with Pre-duck: it is held back by a few milliseconds (the DAW makes up for the delay), so it is already silent when the kick starts. The default is 3 ms. A kick whose body comes late is found later and needs more:

![Sound level around a click + body kick, with and without Pre-duck](docs/images/measurements/m-kickstart-0.svg)

![Sound level around a kick whose body comes 4 ms after the click, with and without Pre-duck](docs/images/measurements/m-kickstart-4.svg)

**Trigger detection.** What the detector hears and where it fires, for a slow-attack kick:

![A slow-attack kick, what the trigger detector hears, and where it fires](docs/images/measurements/m-trigger-2.svg)

**Crossover and Linear phase.** The bands for every slope, and a click through Crossover (same timing, smeared phase) against Linear phase (one clean, delayed spike):

![Low and high band at every crossover slope](docs/images/measurements/m-crossover-bands.svg)

![A click through Crossover and Linear phase](docs/images/measurements/m-impulse.svg)

**Spectral duck.** It cuts the kick's frequencies in a saw wave and leaves the rest, and the Length sets how long the cut lasts:

![Spectrum of a saw under a kick with Spectral duck off and on](docs/images/measurements/m-spectral-duck-spectrum.svg)

![How quickly the sound returns after the kick for three Length settings](docs/images/measurements/m-spectral-duck-length.svg)

</details>

## Troubleshooting

| Problem | Try |
|---|---|
| The plugin isn't in my DAW | Copy the whole `MUVMNT LFO.vst3` folder (Windows) or file (macOS) to the VST3 folder in [Install](#install), then rescan. In FL Studio: **Options > Manage plugins > Find installed plugins** |
| macOS says the plugin can't be opened or is damaged | Run the `xattr` command in [Install](#install), or click **Open Anyway** in System Settings > Privacy & Security (the same step explains it), then rescan |
| The kick doesn't show up | Check the [sidechain steps](#sidechain-your-kick-fl-studio): the dot beside the sidechain input must be lit, the project must be playing, and the plugin window must be open |
| Auto Curve says it can't make a curve | The message says why. See **When it refuses** under Auto Curve in [Using it](#using-it) |
| The graph doesn't move | It only records while the window is open, and it holds the last picture when your DAW is stopped |
| The sound clicks | Ease the steep part of the curve or add some Smooth |
| [A click slips through when FL Studio loops to bar 1](https://github.com/baggofficial/MUVMNT-LFO/issues/6) | If the first hit should be silent, bring the curve down to 0% just before the end and hold it there through the loop point |
| [Reset curve is hard to read after switching themes](https://github.com/baggofficial/MUVMNT-LFO/issues/5) | If two plugin windows were open, close and reopen the affected window to refresh its colours |
| The peaks got higher in Multiband | Normal with Crossover, see [the trade-offs](#which-mode-should-i-use). Lower OUT or use the Clipper |

## Report a bug or suggest something

Open an [issue](https://github.com/baggofficial/MUVMNT-LFO/issues/new). It helps to include:

- the version you have, such as `v0.1.12-beta` (the name of the release you downloaded it from)
- your DAW and its version, and Windows or macOS
- what you did, what you expected and what happened instead
- a screenshot of the plugin, if it's about what you see

## Known limitations

- **Tested by hand primarily in FL Studio on Windows 10,** and a bit in FL Studio on an Apple Silicon Mac. Intel Macs and other DAWs (such as Ableton, Reaper and Bitwig) have not been tried by hand.
- **The sidechain trigger is basic.** It finds kicks by level (the part below about 150 Hz), so it needs a sidechain with the kick in it, and a threshold that suits it. Very quiet or very slow-attack kicks are found late, and kicks closer together than the hold-off count as one. MIDI notes can start the curve too (see [MIDI trigger](#midi-trigger)), but every note counts: there is no note range or channel filter yet.
- **Auto Curve only knows recent audio** (one cycle of the kick, four of your sound for Detailed and Maximize), and Simple only handles one fading hit per cycle. Maximize works in Full Band only.
- **The hatching is a guide.** The gold overlap doesn't compare frequencies in Full Band or how loud the two are in your mix, and gets patchier with low notes at very short cycles. The red marker looks at the whole signal as mono, at the plugin: it can miss cancellation at one frequency that louder sound covers, or in stereo, and can't see later changes in your mix. Trust your ears.
- **Structural switches dip the audio** for about 8 ms: tab, Multiband type, band count and slopes.
- **Bypass** pauses the phase in Hz mode and stays on the beat in Sync. Active delay buffers keep running so old audio does not replay when you switch back on.
- **Not built yet:** a full preset browser (folders, rename), copying whole Multiband setups, and AU, AAX or CLAP.

### Planned

Ideas and plans live in [Issues](https://github.com/baggofficial/MUVMNT-LFO/issues): [choosing which MIDI notes trigger the curve](https://github.com/baggofficial/MUVMNT-LFO/issues/1) (audio and MIDI triggering are built in), [saving and loading whole setups as presets](https://github.com/baggofficial/MUVMNT-LFO/issues/2), [calmer clipping lines in Multiband](https://github.com/baggofficial/MUVMNT-LFO/issues/3) and [swing in Sync mode](https://github.com/baggofficial/MUVMNT-LFO/issues/4).

## Engineering and design decisions

Full Band adds no latency by default. Turning on the Trigger adds its Pre-duck (3 ms by default). Pre-duck, Adaptive and Linear phase report their latency to the DAW. When Adaptive is active, Pre-duck reuses its look-ahead, so enabling both adds no extra delay.

| Design principle | How it works in MUVMNT LFO |
|---|---|
| Separation of concerns | The [curve editor](Source/EnvelopeEditor.cpp) handles drawing and mouse input. The [processor](Source/PluginProcessor.cpp) keeps the curve running even when the editor is closed. |
| Framework independence | The [curve model](Source/Envelope.h), [crossover filters](Source/Crossover.h) and [kick detector](Source/TriggerDetector.h) can run independently of the plugin framework. |
| Real-time programming | The processor preallocates audio buffers. If the editor is updating a curve, the audio thread uses the previous version and tries again on the next block without waiting. |
| Data-oriented design | The editor works with Bézier points and handles. For playback, the processor converts the curve into a lookup table with 2,048 intervals and interpolates between entries. |
| Defensive programming | The processor removes NaN and infinite values before they reach the audio filters and [validates saved data](Source/SavedText.h) before parsing it. |
| Backward compatibility | Parameter IDs stay stable when controls change names. Older projects get default values for settings added in later versions. |

### How we test those decisions

| Method | Example |
|---|---|
| Unit testing | [Curve tests](tests/envelope_test.cpp) and [crossover tests](tests/crossover_test.cpp) check the maths without loading a DAW. |
| Integration testing | A [test host](tests/fake_host.h) simulates DAW playback while the [audio tests](tests/audio_test.cpp) feed the processor synthetic audio, MIDI and automation. |
| Regression testing | A test compares MIDI retriggering with 64, 512 and 4,096 samples per block. It catches a bug where only the first note in each block restarted the LFO. |
| Null testing | After smoothing settles, Full Band at unity gain must match the input bit for bit with other processing off. This catches even tiny rounding errors that leave gain just below 100%. |
| Fuzz testing | Tests randomise parameters on every block across different sample rates and buffer sizes. |
| Stress and concurrency testing | [LfoMonkey](tests/monkey.cpp) edits curves, resizes windows and reloads projects at random while audio runs on a separate thread. |
| Memory allocation testing | The test suite counts C++ heap allocations on the audio thread during playback, including bypass transitions and sidechain processing. |

## For developers

<details>
<summary><b>Design rules the tests check</b></summary>

- **The LFO can only turn things down.** Its gain is `1 - depth x (1 - curve)`, always between 0 and 1. Only the gain knobs and band volumes can add level.
- **100% is a perfect null.** In Full Band, with the curve at 100% or Depth at 0 (gain knobs at 0 dB, Ø IN, Align and Kick FX off), the output matches the input bit for bit, including after settings change and settle.
- **A closed curve gives silence** at full Depth once smoothing has settled. With enough Pre-duck, synthetic kick tests check at least 60 dB of attenuation from the first audible sample, including repeated hits with Spectral duck enabled.
- **No clicks.** Jumps in the LFO value (new rate, mode, offset or depth, a transport jump or MIDI restart) glide over a few milliseconds, even with Smooth at 0. Solo and band changes fade, split moves glide, and structural switches dip for about 8 ms.
- **Block size doesn't change the result:** 8192-sample and 1-sample blocks give the same audio.
- **Multiband is transparent.** With flat curves and band volumes at 0 dB, Crossover keeps the input's level within 0.001 dB (only phase shifts, and not at 6 dB). Dynamic EQ matches the input bit for bit (Clipper and Ø IN off). Linear phase matches the input exactly, delayed by its latency.
- **Damaged projects are refused.** Saved text is checked before it is read, and anything incomplete or unexpected changes nothing. This also protects JUCE 8.0.6's XML reader from text that can make it read past its end.
- **The filters stay stable.** The crossover is stable at every supported slope, split and sample rate (22 to 192 kHz). Invalid values (NaN and infinity) in the input audio are removed before they reach the filters, and if a filter does become unstable, it is detected and reset.
- **Real-time safe:** no memory allocation on the audio thread, non-blocking curve handover, and flush-to-zero against denormals.

</details>

<details>
<summary><b>Under the hood</b></summary>

- **Curve:** cubic bezier segments (plus an optional exponential bend for Simple mode), baked into a 2048-entry table on each edit. The audio thread uses a try-lock and never waits. If a pinned point moves, it recalculates table entries as playback reaches them.
- **Timing:** in Sync, the phase comes from the host's song position, so it is sample-accurate and survives jumps. In Hz mode, or with the transport stopped, it runs freely.
- **Sidechain trigger:** the sidechain is summed to mono, low-passed at 150 Hz by default (one pole), rectified, and followed by an envelope that rises at once and falls over 20 ms. A hit is the sample where it is above the threshold and has risen to twice its recent low point, so a kick on the tail of the one before still counts. After a hit it waits for the hold-off and for the level to fall below half of that kick's peak. It runs per sample inside the existing gain loop (about a dozen operations a sample), so a hit lands on its exact sample whatever the block size, and there is no look-ahead. A hit restarts each curve's own phase; the curve plays to its end (or to the point before a closing drop) and then holds. Pre-duck delays the audio through a ring buffer (and the dry sound, so bypass stays in time); in Linear phase the trigger listens to the sidechain delayed by the Linear phase latency minus the pre-duck instead.
- **MIDI trigger (`midiTrig`, appended parameter):** `trigBegin` returns true when the sidechain trigger works or `midiTrig` is on, so every trigger path (rest at full level, play once, Pre-duck, kick-line pins, Auto Curve's `forTrigger`) is shared. `collectNoteOns` (in `processActive`) lists the block's note-on positions from the raw bytes (one per sample, max 512, note-offs and velocity 0 ignored) and keeps notes that fall after the block for the next one, delayed by the same amount the trigger's sidechain is: Linear phase latency minus Pre-duck, or Adaptive's look-ahead minus Pre-duck, else 0. `processSingle` and `processMultiband` take `midiOffset` and fire a hit at that sample (backdate 0.3 ms, the quick duck's lag). MIDI retrigger (Hz) stands aside while any trigger is on. Pre-duck (3 ms default) applies whenever either trigger is on. Tests: section 9c of `LfoAudioTest`. Not decided: a note range or channel filter (issue 1).
- **Crossover:** Linkwitz-Riley filters from cascaded double-precision Butterworth biquads (first-order at 6 dB). With three bands, the low band passes through an allpass copy of the upper split to keep the sum flat.
- **Linear phase:** one symmetric FIR low-pass per split with the Linkwitz-Riley magnitude (1 / (1 + (f/fc)^n)) and no phase shift, about 4,100 taps (Kaiser window) at 48 kHz. Low = LP1, mid = LP2 − LP1, high = input − LP2, so the bands sum to the input exactly. Runs as uniformly partitioned FFT convolution in 256-sample blocks (both channels in one complex FFT); moving a split designs new filters and crossfades to them over one block.
- **Dynamic EQ:** one 2nd-order state-variable filter per split. Band gains only change how filter outputs mix with the input, so they can move every sample without destabilising anything. In tests, no gain combination boosts a tone by more than 0.01 dB.
- **Smoothing:** a one-pole smoother that lands exactly on its target, which keeps the null intact.
- **Drawing:** static layers are cached, and everything that moves shares one display-synced clock at 60 or 30 fps (the spectrum is always 30). The graph stops redrawing when no audio arrives and nothing changes.

</details>

<details>
<summary><b>Testing</b></summary>

Everything runs offline, without a DAW or sound card. A small **fake DAW** feeds the real plugin code a 130 bpm transport and renders audio through it.

| Program | What it checks | How to run |
|---|---|---|
| `LfoAudioTest` | **686 audio checks** covering null and silence, level in against level out, distortion and latency measurements, all three Multiband types, clicks on 29 kinds of change, block sizes, stability, bad input, fuzzing, timing, MIDI, sidechain, the sidechain and MIDI triggers, Align, Ring mod, Spectral duck and Adaptive (also at 44.1 to 192 kHz and odd block sizes, and in saved projects), kick attacks with Spectral duck, pinned points with the editor closed, split automation across block sizes, bypass with delays, gain, polarity, clipper, meters, Auto Curve (including Maximize), the held graph and mix-check views, saving and loading (including damaged data), real-time safety and CPU worst cases | `build/LfoAudioTest_artefacts/Release/LfoAudioTest` |
| `tests/envelope_test.cpp` | The curve model, presets, Auto Curve fitter, overlap marker and saved-text check | `clang++ -std=c++17 tests/envelope_test.cpp -o envtest && ./envtest` |
| `tests/crossover_test.cpp` | Crossover maths for all slopes, mixed slopes and drawn responses | `clang++ -std=c++17 tests/crossover_test.cpp -o xotest && ./xotest` |
| `LfoMonkey` | Random UI actions, automation and project loads while audio runs on another thread. Most useful with sanitizers | `build/LfoMonkey_artefacts/Release/LfoMonkey [seed] [actions]` |
| `LfoBench` | CPU per block, plus quick sanity checks | `build/LfoBench_artefacts/Release/LfoBench` |
| `LfoSnap` | Renders the editor to PNGs and tests it with synthetic mouse events. Add `readme` to make the README's screenshots instead, from a made-up test sound | `build/LfoSnap_artefacts/Release/LfoSnap <output-folder> [readme]` |

The programs that need JUCE are built with `-DFREELFO_BENCH=ON`. On every push, GitHub Actions builds for Windows and macOS and runs `LfoAudioTest` (on macOS for Apple Silicon and, through Rosetta, Intel). Timing limits are relaxed there because shared machines are noisy.

</details>

<details>
<summary><b>Building from source</b></summary>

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

</details>

<details>
<summary><b>Project layout</b></summary>

```
Source/
  PluginProcessor.*     audio engine: single band, multiband, smoothing, declick, state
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

</details>

## About BAGG

BAGG is a Danish electronic music producer making bass-heavy music across bass house, dubstep, hybrid trap, drum & bass, hardstyle and hard techno. If you enjoy the plugin, have a listen.

[Website](https://thebaggpack.com/music) · [Spotify](https://open.spotify.com/artist/6TKPGIjpbGko3z9jzdQwCH) · [Apple Music](https://music.apple.com/us/artist/bagg/1552540536) · [SoundCloud](https://soundcloud.com/bagggggg) · [YouTube](https://www.youtube.com/channel/UCci5FR_zW4qKQq0wezdbmMg) · [Instagram](https://www.instagram.com/bagg.beats/)

## License and credits

MUVMNT LFO is independent and has no connection to the makers of LFO Tool, ShaperBox, VolumeShaper or Kickstart.

MUVMNT LFO is open source under the [GNU Affero General Public License v3](LICENSE) (AGPL-3.0), the same license JUCE 8 is offered under. You can use, study, modify and share it, and if you distribute a modified version you must share its source under the same license.

It is an independent, from-scratch implementation inspired by the workflow of Xfer Records' LFOTool and the volume shaper in Cableguys' ShaperBox, and contains no code from either. Those products belong to their respective owners.

VST is a trademark of Steinberg Media Technologies GmbH. The VST3 SDK is used through JUCE.

The interface fonts are [IBM Plex Sans Condensed and IBM Plex Mono](https://github.com/IBM/plex) by IBM, and [Inter](https://rsms.me/inter/) by Rasmus Andersson, all bundled under the SIL Open Font License 1.1 (see the license files in `Assets/Fonts/`).
