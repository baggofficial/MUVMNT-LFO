# MUVMNT LFO: free LFO Tool, Kickstart and ShaperBox alternative (sidechain VST3 plugin)

[![Latest release](https://img.shields.io/github/v/release/baggofficial/MUVMNT-LFO?include_prereleases&label=release&color=f2c94c)](https://github.com/baggofficial/MUVMNT-LFO/releases)
[![Build status](https://img.shields.io/github/actions/workflow/status/baggofficial/MUVMNT-LFO/build.yml?branch=main&label=build)](https://github.com/baggofficial/MUVMNT-LFO/actions/workflows/build.yml)
[![Platforms: Windows and macOS](https://img.shields.io/badge/platform-Windows%20%7C%20macOS-4c8eda)](#install)
[![Format: VST3](https://img.shields.io/badge/format-VST3-8a63d2)](#install)
[![Language: C++17](https://img.shields.io/badge/C%2B%2B-17-f34b7d)](#for-developers)
[![Framework: JUCE 8](https://img.shields.io/badge/framework-JUCE%208-8dc63f)](https://juce.com)
[![License: AGPL-3.0](https://img.shields.io/badge/license-AGPL--3.0-3da35d)](https://github.com/baggofficial/MUVMNT-LFO/blob/main/LICENSE)

A **free, open-source VST3 plugin** for sidechain-style pumping and ducking, for Windows and macOS. If you've been looking for a **free alternative to LFO Tool, Kickstart or ShaperBox**, this is one. Draw a volume curve and the plugin ducks your bass, pads or synths along it, locked to your DAW's tempo, as a **fake sidechain with no compressor**. Use it as a volume shaper for pumping, gating, tremolo and rhythmic patterns. **Multiband mode** gives the lows, mids and highs their own curves, and **Auto Curve** builds the curve from your kick. Tested in FL Studio.

Made by [**BAGG**](#about-bagg)

## Download

### [Download for Windows](https://github.com/baggofficial/MUVMNT-LFO/releases/download/v0.1.7-beta/MUVMNT-LFO-v0.1.7-beta-windows-vst3.zip) &nbsp;·&nbsp; [Download for macOS](https://github.com/baggofficial/MUVMNT-LFO/releases/download/v0.1.7-beta/MUVMNT-LFO-v0.1.7-beta-macos-vst3.zip)

Version 0.1.7 beta. Click your system to download the plugin, then follow [Install](#install). For other versions, open [Releases](https://github.com/baggofficial/MUVMNT-LFO/releases) and look under **Assets**.

![MUVMNT LFO, a free sidechain and LFO volume shaper VST3 plugin: the curve over the incoming audio (grey) and what the plugin lets through (coloured by pitch)](docs/images/single-dark.png)

![Multiband sidechain ducking in MUVMNT LFO: draggable splits and band volumes over a live input / output spectrum](docs/images/multiband-dark.png)

<details>
<summary><b>More screenshots</b></summary>

![Multiband, Dynamic EQ: one fixed gentle slope, so there are no slope boxes](docs/images/multiband-dyneq-dark.png)

![A kick routed through the sidechain; the stretch where it competes with the bass is hatched](docs/images/kick-overlap-dark.png)

![Kick + output: your sidechain kick and the output added together, with a red line where the sum passes full scale](docs/images/kick-output-dark.png)

![The Presets popup in Multiband: all-band presets on the left, shapes for the selected band on the right](docs/images/presets-dark.png)

![Full Band, light theme](docs/images/single-light.png)

</details>

## Features

- **Curve editor** with After Effects-style bezier handles, or a Simple mode with one draggable diamond per segment. Up to 64 points, grid snapping and undo / redo.
- **Presets:** 20 factory shapes, 8 all-band Multiband presets, your own saved presets, and copy / paste between plugin instances.
- **Timing:** synced to the song from 8 bars to 1/64 (with dotted and triplet), or free-running from 0.01 to 40 Hz with optional MIDI retrigger, or started by each kick with the sidechain trigger. Switching between the two keeps the speed, at your DAW's tempo. Plus Depth, Smooth and Offset.
- **Multiband:** 2 or 3 bands, each with its own curve, rate, depth, smoothing, offset, volume and solo. Choose **Crossover** (6 to 96 dB/octave), **Dynamic EQ** (zero latency, closest to the original) or **Linear phase** (the Crossover's slopes with no phase shift, at the cost of latency), with a live spectrum behind the splits.
- **Sidechain trigger:** an optional mode where each kick in the sidechain starts the curve, whatever the tempo, with no added latency.
- **Auto Curve:** turns your sidechain kick into an editable curve, with **Simple**, **Detailed** and, in Full Band, **Maximize**.
- **Visual feedback:** input and output waveforms on the curve, the sidechain kick with hatching where it overlaps your sound, a click-risk meter and IN / OUT peak meters. When your DAW stops, the graph holds what it last showed.
- **Mix checks:** a **kick + output** view of the two added together, an optional warning where they cancel, a choice of how the kick is drawn (including the whole kick in Multiband, or not at all), and a button that hides the curve so you can see the audio.
- **Latency:** none, except in Multiband's optional **Linear phase** type (about 48 ms, reported to your DAW so it lines everything up). Crossover shifts phase near its splits but delays nothing (see [the trade-offs](#which-mode-should-i-use)).
- **Extras:** input / output gain, polarity reverse, a Multiband output clipper, click-free bypass, light and dark themes, and a resizable window.

## Free alternative to LFO Tool, Kickstart and ShaperBox

Looking for a **free LFO Tool alternative**, a **free Kickstart (or Kickstart 2) alternative**, or a free **ShaperBox / VolumeShaper-style volume shaper**? This plugin does that job: draw a volume curve, sync it to your song and duck your bass or synths under the kick, as a **free sidechain plugin** without a sidechain compressor. It works as a free LFO VST for volume.

- **Free and open source,** with no trial, no licence key and no account. Windows and macOS, VST3.
- **Draw your own pump,** with bezier handles, a grid, 20 factory shapes and your own saved presets. It runs per bar or per beat, from 8 bars down to 1/64, including dotted and triplet. Or free-run it in Hz.
- **Auto Curve** reads your sidechained kick and draws the ducking curve for you, so you don't have to guess where the room is.
- **Multiband mode** ducks only the lows (or any band) and leaves the highs alone, which is how many people sidechain a bass without losing the top end.
- **Checks for your mix:** see the kick and your sound added together, with a warning where they cancel.
- **Zero latency** (unless you choose Multiband's Linear phase type), **and bit-exact when it does nothing.**

It is **not a copy** of those plugins and it does only one thing: change volume over time. It has no filter, distortion or other effects, and fewer features than the paid tools. It's best for sidechain-style ducking, pumping and gating in bass house, hard techno, hardstyle, trap, dubstep, DnB and similar music.

MUVMNT LFO is independent and has no connection to the makers of LFO Tool, ShaperBox, VolumeShaper or Kickstart. The names are used only to say what this plugin is an alternative to.

## Install

**Windows (VST3, 64-bit)**
1. [Download the Windows file](https://github.com/baggofficial/MUVMNT-LFO/releases/download/v0.1.7-beta/MUVMNT-LFO-v0.1.7-beta-windows-vst3.zip) and unzip it.
2. Copy the `MUVMNT LFO.vst3` folder to `C:\Program Files\Common Files\VST3\`.
3. Rescan plugins in your DAW.

**macOS (VST3, macOS 11 or newer, Apple Silicon and Intel)**

The Mac version passes the automated tests, but has only been **tried a bit by hand**: in FL Studio on an Apple Silicon Mac.
1. [Download the macOS file](https://github.com/baggofficial/MUVMNT-LFO/releases/download/v0.1.7-beta/MUVMNT-LFO-v0.1.7-beta-macos-vst3.zip) and unzip it.
2. Copy `MUVMNT LFO.vst3` to `~/Library/Audio/Plug-Ins/VST3/` (in Finder: **Go > Go to Folder**).
3. Apple has not notarised the build, so macOS is likely to block it. If you trust the download, remove the block in Terminal:
   ```bash
   xattr -dr com.apple.quarantine "$HOME/Library/Audio/Plug-Ins/VST3/MUVMNT LFO.vst3"
   ```
   If macOS still blocks it, open **System Settings > Privacy & Security**, scroll down to the message about `MUVMNT LFO.vst3` and click **Open Anyway**. You may need to do this more than once, once for each file inside the plugin. Older macOS versions call it System Preferences > Security & Privacy. [This video](https://www.youtube.com/watch?v=HSGumpXMFK8) shows the steps.
4. Rescan plugins in your DAW.

Logic Pro and GarageBand can't load it, because they need Audio Units. AU, AAX and CLAP are not available yet.

## Sidechain your kick (FL Studio)

![Setting up a kick as MUVMNT LFO's sidechain in FL Studio, then playing it: the kick appears in gold on the graph](docs/images/sidechain-setup-fl-studio.webp)

1. In the mixer, select your **kick's** track. Then right-click the routing arrow at the bottom of the track you want to duck, such as your bass, and choose **Sidechain to this track**.
2. Add **MUVMNT LFO** to the bass track.
3. In the plugin's wrapper settings, open **Processing**. Under **Connections**, set **2. Sidechain** to your kick, and check that the dot beside it is lit.
4. Press play with the plugin window open. Your kick appears on the graph in gold.

In other DAWs, route your kick into the plugin's sidechain input in the same way. Only FL Studio has been tried by hand.

By default the sidechain only shows your kick and feeds **Auto Curve**, and the curve follows your DAW's tempo. To make each kick start the curve instead, switch on the [sidechain trigger](#sidechain-trigger).

### Sidechain trigger

Off by default. Click **Trigger** (in the bar above the graph) to open its panel:

- **Sidechain trigger** switches it on. Each kick in the sidechain then starts the curve from the beginning, at any tempo and in any rate mode. The curve plays once, then waits at full level for the next kick.
- **Threshold:** the level a kick has to reach. The bar shows your sidechain's level live (it works with the trigger still off, so you can set the threshold first). Drag the yellow marker just under your kick's peaks. Double-click to reset.
- **Hold-off:** the shortest time between two kicks (5 to 500 ms). The default 60 ms suits 1/16 rolls at up to about 200 bpm.
- **Pre-duck** (0 to 30 ms, off by default): starts the curve *before* the kick is heard, so the sound dips just before the kick or snare and the hit lands harder. The plugin can't hear the future, so it delays the audio by that much and tells your DAW, which delays your other tracks to match. While the trigger is on, the graph shows a dashed **KICK line** with the time before it tinted: that tinted part is the pre-duck. Drag the small handle at the top of the line to set Pre-duck (double-click it to reset), then draw the curve so it falls from 100% to 0% inside the tinted part. **Double-click the dashed line** to pin a point at 0% to it: the point follows the line when you move the handle or change the Rate, so the curve is at 0% exactly when the kick lands (drag it up and down for the curve's shape; double-click it to unpin). While the trigger waits for a kick, the playhead rests at the start of the cycle instead of creeping forward. Use a curve that starts at full level and dips quickly, like the **Pre-duck pump** preset. The line sits at Pre-duck divided by the cycle length, so a short Rate (1/16, or a few Hz) gives you more room to draw in. In Multiband's Linear phase type it costs nothing extra: that type already delays everything by about 48 ms, so the trigger just listens earlier. Without the trigger, in Sync mode, you can draw a dip that ends right on the beat with no latency at all (the default pump does a short one); that only works for hits on the grid.
- The lamp in the panel and on the **Trigger** key flashes on every kick it finds.

How the curve plays: the **Rate** sets how long the whole curve takes (a note value follows your tempo, or Hz). A curve always ends at the height it starts at, so the default pump ends with a drop back to 0 that sets up the next loop. That closing drop is not played: the curve plays up to the point before it and holds there (full level, for the default pump). A curve whose last stretch rises or stays level (like **Late rise** or **Pre-duck pump**) plays all the way. Offset still moves the start. In Multiband every band restarts together, each with its own curve and rate.

Finding a kick adds no latency (only Pre-duck does): a kick is found in about a millisecond or less, and only the part of the kick below about 150 Hz counts, so hi-hats and snares don't trigger it. Slow-attack kicks are found a few milliseconds late. In Multiband's Linear phase type the sidechain is delayed with the audio, so the curve still starts with the kick. With no sidechain connected, the plugin works as if the trigger were off.

**The start of the kick stays clean.** A kick can only be found after it has begun, so the first stretch of it would play over the sound if nothing were done about it. The plugin does three things. It looks back up to 25 ms in the sidechain, finds where the kick really started (a click and a body that comes a few ms later count as one kick) and starts the curve as if it had caught it right then, so the KICK line is the real start of the kick whatever the detector's delay was. It shows how late kicks are found ("Kicks are found up to 0.8 ms after they start") and **Auto pre-duck** sets Pre-duck to that plus 2.5 ms for the duck itself, which is what it takes for the sound to be gone before the first sample of the kick reaches the output. And the quick duck after a hit now holds for 5 ms, so a long Smooth cannot slow it down. The tests play full-scale DC under six kinds of kick (click and body, a hard-start sine, a slow attack, a click with the body 4 ms later, a quiet kick, a click only) in single band, Multiband, Linear phase and with Adaptive, and check that the sound is at least 60 dB down from the kick's first audible sample on: it comes out 73 dB down or better with a Smooth of 20 ms, and gone entirely with Smooth at 0. With no Pre-duck the first samples do get through, which is the one thing a plugin cannot avoid without looking ahead. **Full band** (in the trigger panel) makes the detector listen to the whole signal instead of only below 150 Hz, for a kick that is mostly click; use it when the sidechain carries the kick alone. A kick below the threshold is not found at all, so set the threshold under your quietest kick.

**Align** (the key left of Trigger; needs the kick on the sidechain input, adds no latency): kick and bass can cancel each other where they meet, which thins the low end. **Delay** (0 to 20 ms) holds the sound back against the kick while the curve keeps its own timing, and the **Ø** button under the trims flips its polarity. **Auto align** listens for a second while the kick and the sound play, then sets Delay and the polarity so the low end of the two add up (it compares the kick's tail, below 150 Hz, with the sound, and picks the shortest delay that does nearly as well as the best). It is a one-time measurement, like pressing a button, not a live follower. **Ring mod** multiplies the sound by the kick, sample by sample, so the two interlock instead of the sound just ducking: *Amount* sets how deep it cuts and how quiet a kick it reacts to (at 100%, a kick at a quarter of full scale cancels the sound), and *Smooth* sets whether the sound comes back at every swing of the kick's waveform (0) or follows its envelope (100%).

**Spectra** (in the same panel, no latency) ducks the sound only where the kick has something to say. The low end (30 to 400 Hz) is cut into eight bands; each band is turned down in proportion to how loud the kick is in it compared with the kick's loudest band (full at the loudest, none at 18 dB below), by up to 24 dB at 100%. So a 50 Hz kick takes the bass's 50 Hz and leaves its 150 Hz and everything above alone. **Spectra length** (30 to 500 ms, 150 by default) is how long it keeps cutting after each kick: the cut holds for half of it, fades over the other half and is gone after that, however long the kick itself rings. The kick isn't in the plugin, so this is how you shorten its reach; set it so the sound has its low end back before the next kick. It sits on top of the curve's pumping, or works alone with the curve at full level.

**Adaptive** (a switch in the same panel, off by default) re-runs the Auto align measurement at every kick, so the alignment follows the bass as it changes note. To look ahead it runs the audio **200 ms late**, which your DAW is told about, and only while the switch is on (it does nothing in Multiband's Linear phase type, which is late already). At each kick it waits for the 180 ms that follow, finds the delay and polarity that suit that kick and that note, and crossfades them in over 10 ms at the moment the kick comes out. While it has a reading it replaces the Delay setting; the panel shows the latest one. **In Sync mode the curve moves with the late audio**, so the kick lands at the start of the cycle as it would with no latency, and because the look-ahead is there anyway the **Pre-duck is free with Adaptive on, trigger or not**: the dashed KICK line and its handle appear (double-click the line to pin a point to it), and the curve runs that much ahead of the kick. It works best on a steady bass that overlaps the kick's tail; a duck that silences the bass hides the change.

## Using it

Double-click to add a point and drag to shape the curve. Open a section below for more.

<details>
<summary><b>All controls</b></summary>

| Do this | To get this |
|---|---|
| Double-click empty space | Add a point |
| Drag a point | Move it (the first and last points share one height, so the loop doesn't click) |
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
| Double-click or right-click a knob | Type an exact value (rates accept `1/8`, `8`, `1 bar`...). Right-click also has Reset and your DAW's options, such as automation, if it provides them |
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
| Power button | Bypass (the same switch as your DAW's bypass) |
| Half-moon button | Light / dark theme |
| **60 / 30 fps** | Window animation speed; 30 uses less CPU. The sound is not affected |
| Drag the bottom-right corner | Resize the window (880x500 to 2000x1300) |

The theme, frame rate and window size are remembered.

</details>

<details>
<summary><b>Auto Curve</b></summary>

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

- **Levels:** Simple and Detailed duck fully at the kick's loudest moment (at Depth 1.000). Detailed measures the kick and your sound each against its own peak, so send levels don't matter; it assumes the two are about equally loud in your mix. If your sound is silent, it assumes full level. It compares peaks, not frequencies or perceived loudness, so it can't guarantee against clipping or masking.
- **The end of the cycle:** curves for a single hit end with a short drop just before the loop point. If the kick is still ringing there, Detailed stays at the room it leaves instead of jumping to full first. If a sharp kick on the beat seems to start a few milliseconds early, Simple stays silent up to the loop point, while Detailed ends its drop right at it.
- **Other settings:** Depth, Smooth, Offset and Rate stay as they are. Lower Depth for gentler ducking, and remember that Smooth delays the shape.
- **Long kicks and several hits (Detailed only):** it can handle kicks still ringing when the next one comes (many hard-techno kicks and 808s at fast tempos) and up to four hits per cycle. A kick that stays loud leaves little room, so your sound stays well down and rises late. With a kick on every beat, a 1/4 rate is still the most accurate.
- **Window:** it only records while the plugin window is open.
- **When it refuses:** it says why and changes nothing. Reasons include no sidechain, silence, less than a full cycle recorded since the window opened or the rate or offset changed, a hit still ringing at the loop point, too little kick in the selected band, or a signal that never fades enough or has more than one hit per cycle. Detailed accepts some of the last two (see above), but still refuses a kick that never dies down, a steady bass line, more than four hits, or hits too close together to follow with 16 points.

### Maximize (Full Band)

Detailed estimates the room from how loud each signal is. **Maximize** adds your kick and your sound sample by sample, so polarity, timing and phase count, and opens the curve as far as two limits allow:

- **Peak:** the two added together should go no higher than the louder one does alone.
- **Kick:** where the kick is clearly sounding, adding your sound shouldn't take more than about 2 dB off it by cancelling.

It stays fully ducked for the first 30 ms of the hit, and after that the curve only rises until the drop at the end of the cycle.

- **It doesn't always keep more than Detailed.** In most of the test signals it did; with some, including a bass that lines up differently with every kick, it kept less. Compare them by ear.
- **A boxy shape** (a low shelf, then a steep rise) usually means your sound is cancelling the kick. If reversing the input would let the curve open clearly further, a tip suggests switching **Ø IN**: switch it, let a few beats play and press **Maximize** again. It never switches it for you.
- **Long kicks and several hits:** when it can't shape these itself, it uses Detailed's method and says so.
- **Press it again** after changing the notes, levels, kick timing or polarity, once a few beats have played.
- **Limits:** it hears the two as they reach the plugin, in mono. It doesn't allow for Smooth, and below full Depth your sound may not be ducked far enough to stay within the peak limit. Later changes in your mix aren't included, so check your meters and use your ears.

</details>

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

- **Waveforms:** the input is drawn faintly, folded onto the LFO cycle, with the plugin's output over it. In Full Band the output is coloured by pitch (a rough estimate: red lows through to blue highs); in Multiband, by band. **Audio view** sets how strong they are. A grey line shows the actual gain after Depth, Smooth and Offset.
- **Sidechain and overlap:** the sidechain is drawn in gold and never changes the sound by itself. Where the kick and the ducked output are both loud (each measured against its own peak), the stretch is **hatched**. In Multiband each band is compared with the matching part of the kick. The outline is the whole kick, as it really is; the kick button in the top bar can draw only the band's part instead (this changes only the outline). The band's part is filtered for the picture with no delay or phase shift, which a live filter cannot do, so it lines up with the real kick, as do the gold hatching and Auto Curve; a sharp hit still spreads a little to both sides of itself or hide it, and hiding it also hides the gold hatching. The outline fades out where the kick is silent.
- **Red hatching (cancelling):** off until you switch on the phase warning button. It marks where adding the kick to the output makes the sum at least 2 dB weaker than the louder of the two alone, so polarity, timing and phase count. Red replaces gold. In Multiband it compares the whole output with the whole kick, so it can come from a band other than the one shown.
- **Kick + output:** the **+** button shows the output and the sidechain added together, as mono, as they reach the plugin (in Multiband, the whole output and the whole kick). Red lines above and below the graph mark where the sum goes past full scale. That doesn't necessarily mean your final mix clips.
- **Hide curve:** the eye button hides the curve, points and handles so the audio is easier to see.
- **While stopped:** when your DAW stops, the graph keeps what was recorded with the window open. Sounds you preview while stopped are still shaped, but the graph doesn't move.
- **End-of-cycle meter:** shows where the output waveform is when the curve drops; the large arrow is the newest cycle. Near the centre is safe. Yellow, orange or red means the wave is still swinging, which can click: duck harder at the end, ease the fall or add some Smooth. Click it for an **end-zone bar** showing the range over the last 4% of the cycle. In Multiband it follows the selected band.
- **IN / OUT meters:** peak meters up to 0 dB in Full Band and +6 dB in Multiband, where adding bands and boosting them can go over. The red lamp lights for two seconds on any peak above 0 dBFS.
- **Gain knobs:** -24 to +24 dB. Input gain comes before everything else; output gain comes before the clipper.
- **Ø IN:** flips the input's polarity, not the sidechain's. You'll only hear it where the sound plays with another one, such as a bass under a kick. It adds no delay and switches without clicks.
- **Clipper:** Soft (linear up to -2 dB, then a smooth shoulder) or Hard (flat at 0 dB). It's off by default.

</details>

## Which mode should I use?

Use **Full Band** unless you need different ducking for the lows, mids and highs.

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

It's only a volume knob that follows your curve: no filters, latency or phase shift. As with any volume shaper (and with each band in Multiband):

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
- **Only this type has latency.** Full Band, Crossover and Dynamic EQ report none, so switching to or from Linear phase changes the latency. Some DAWs only pick that up when playback stops, and there can be a short gap at the switch.
- **Monitoring through the plugin feels late** while you record or play live. Switch to Crossover for that.
- **Flat curves give back the input exactly**, only later (band volumes and gain knobs at 0 dB, Clipper and Ø IN off).
- **The same slopes** as Crossover (6 to 96 dB/octave), and about the same CPU as Crossover at 96 dB.
- **Steep slopes can ring a little just before a sharp hit** near a split (pre-ringing), as linear-phase filters do. Gentler slopes ring less, so if you hear a soft swell just before the kick, try a gentler slope or move the split.

### Band volumes

They work in every type, after the ducking. In Dynamic EQ they reach further into neighbouring bands, and unequal volumes shift phase even with flat curves. Boosting raises your peaks, so watch the OUT meter.

Trust your ears: match the volume and compare with bypass while the whole track plays.

</details>

## Performance

Audio processing is light: on an Apple Silicon Mac at 48 kHz, Full Band uses about **0.03% of one CPU core**, and the heaviest Multiband setting about **0.5%**. **The open window costs much more**, so close it or switch to 30 fps if you need CPU.

<details>
<summary><b>Measurements</b></summary>

**Audio processing**, as a share of one CPU core, from the offline test suite on an Apple Silicon Mac (stereo, Release build, 512-sample blocks). It excludes drawing the window. "Editor open" means only the extra audio analysis that feeds the displays.

| Mode | 44.1 kHz | 48 kHz | 96 kHz | 192 kHz |
|---|---|---|---|---|
| Full Band, editor closed | 0.03% | 0.03% | 0.06% | 0.12% |
| Full Band, editor open | 0.07% | 0.07% | 0.15% | 0.31% |
| Multiband 24 dB/oct, editor closed | 0.17% | 0.18% | 0.37% | 0.74% |
| Multiband 96 dB/oct (heaviest), editor closed | 0.46% | 0.51% | 1.01% | 2.01% |
| Multiband 96 dB/oct, editor open | 0.54% | 0.59% | 1.15% | 2.27% |
| Multiband Dynamic EQ, editor closed | 0.09% | 0.09% | 0.19% | 0.38% |
| Multiband Dynamic EQ, editor open | 0.16% | 0.17% | 0.33% | 0.63% |
| Multiband Linear phase, editor closed | 0.47% | 0.55% | 1.12% | 2.29% |
| Multiband Linear phase, editor open | 0.55% | 0.63% | 1.26% | 2.54% |
| Bypassed | ~0% | ~0% | ~0% | ~0% |

The table leaves out the extra recording that runs while the window is open **with a sidechain connected** (the kick views and Maximize). In a separate test of Full Band in that state (48 kHz, 512-sample blocks, Apple M1 Pro), all audio processing used about 0.16% of one core.

32-sample blocks cost more, up to about 45% extra in the lightest modes. These figures come from one machine and will differ on yours.

**The open window:** on an Apple M1 Pro with audio running, a test program showing it at the default size used about **24% of one core in Full Band** and **30% in 3-band Multiband** at 60 fps, or about 15 to 16% and 24% at 30 fps (whole process, audio included; two runs each, with other programs running). Closing the window removes this cost. It has **not been measured on Windows**, which draws differently.

**Size:** on macOS the VST3 is about 5 MB built for Apple Silicon only. The download holds both Apple Silicon and Intel versions and is about 10 MB unzipped.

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
| The peaks got higher in Multiband | Normal with Crossover, see [the trade-offs](#which-mode-should-i-use). Lower OUT or use the Clipper |

## Report a bug or suggest something

Open an [issue](https://github.com/baggofficial/MUVMNT-LFO/issues/new). It helps to include:

- the version you have, such as `v0.1.7-beta` (the name of the release you downloaded it from)
- your DAW and its version, and Windows or macOS
- what you did, what you expected and what happened instead
- a screenshot of the plugin, if it's about what you see

## Known limitations

- **Tested by hand primarily in FL Studio on Windows 10,** and a bit in FL Studio on an Apple Silicon Mac. Intel Macs and other DAWs (such as Ableton, Reaper and Bitwig) have not been tried by hand.
- **The sidechain trigger is basic.** It finds kicks by level (the part below about 150 Hz), so it needs a sidechain with the kick in it, and a threshold that suits it. Very quiet or very slow-attack kicks are found late, and kicks closer together than the hold-off count as one. It doesn't look at MIDI ghost notes yet.
- **Auto Curve only knows recent audio** (one cycle of the kick, four of your sound for Detailed and Maximize), and Simple only handles one fading hit per cycle. Maximize works in Full Band only.
- **The hatching is a guide.** The gold overlap doesn't compare frequencies in Full Band or how loud the two are in your mix, and gets patchier with low notes at very short cycles. The red marker looks at the whole signal as mono, at the plugin: it can miss cancellation at one frequency that louder sound covers, or in stereo, and can't see later changes in your mix. Trust your ears.
- **Structural switches dip the audio** for about 8 ms: tab, Multiband type, band count and slopes.
- **Bypass stops the LFO.** In Hz mode its phase pauses; in Sync it stays on the beat.
- **Not built yet:** a full preset browser (folders, rename), copying whole Multiband setups, and AU, AAX or CLAP.

### Planned

Ideas and plans live in [Issues](https://github.com/baggofficial/MUVMNT-LFO/issues): [triggering the curve from ghost notes](https://github.com/baggofficial/MUVMNT-LFO/issues/1) (audio triggering is built in), [saving and loading whole setups as presets](https://github.com/baggofficial/MUVMNT-LFO/issues/2), [calmer clipping lines in Multiband](https://github.com/baggofficial/MUVMNT-LFO/issues/3) and [swing in Sync mode](https://github.com/baggofficial/MUVMNT-LFO/issues/4).

## For developers

<details>
<summary><b>Design rules the tests check</b></summary>

- **The LFO can only turn things down.** Its gain is `1 - depth x (1 - curve)`, always between 0 and 1. Only the gain knobs and band volumes can add level.
- **100% is a perfect null.** In Full Band, with the curve at 100% or Depth at 0 (gain knobs at 0 dB, Ø IN off), the output matches the input bit for bit, including after settings change and settle.
- **0% is silence**, not a faint residue.
- **No clicks.** Jumps in the LFO value (new rate, mode, offset or depth, a transport jump or MIDI restart) glide over a few milliseconds, even with Smooth at 0. Solo and band changes fade, split moves glide, and structural switches dip for about 8 ms.
- **Block size doesn't change the result:** 8192-sample and 1-sample blocks give the same audio.
- **Multiband is transparent.** With flat curves and band volumes at 0 dB, Crossover keeps the input's level within 0.001 dB (only phase shifts, and not at 6 dB). Dynamic EQ matches the input bit for bit (Clipper and Ø IN off). Linear phase matches the input exactly, delayed by its latency.
- **Damaged projects are refused.** Saved text is checked before it is read, and anything incomplete or unexpected changes nothing. This also protects JUCE 8.0.6's XML reader from text that can make it read past its end.
- **The filters stay stable.** The crossover is stable at every supported slope, split and sample rate (22 to 192 kHz). Invalid values (NaN and infinity) in the input audio are removed before they reach the filters, and if a filter does become unstable, it is detected and reset.
- **Real-time safe:** no memory allocation on the audio thread, lock-free curve handover, and flush-to-zero against denormals.

</details>

<details>
<summary><b>Under the hood</b></summary>

- **Curve:** cubic bezier segments (plus an optional exponential bend for Simple mode), baked into a 2048-entry table on each edit. The audio thread picks it up with a try-lock and never waits.
- **Timing:** in Sync, the phase comes from the host's song position, so it is sample-accurate and survives jumps. In Hz mode, or with the transport stopped, it runs freely.
- **Sidechain trigger:** the sidechain is summed to mono, low-passed at 150 Hz (one pole), rectified, and followed by an envelope that rises at once and falls over 20 ms. A hit is the sample where it is above the threshold and has risen to twice its recent low point, so a kick on the tail of the one before still counts. After a hit it waits for the hold-off and for the level to fall below half of that kick's peak. It runs per sample inside the existing gain loop (about a dozen operations a sample), so a hit lands on its exact sample whatever the block size, and there is no look-ahead. A hit restarts each curve's own phase; the curve plays to its end (or to the point before a closing drop) and then holds. Pre-duck delays the audio through a ring buffer (and the dry sound, so bypass stays in time); in Linear phase the trigger listens to the sidechain delayed by the Linear phase latency minus the pre-duck instead.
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
| `LfoAudioTest` | **573 audio checks:** null and silence, all three Multiband types, clicks on 29 kinds of change, block sizes, stability, bad input, fuzzing, timing, MIDI, sidechain, the sidechain trigger, Align, Ring mod, Spectra and Adaptive (also at 44.1 to 192 kHz and odd block sizes, and in saved projects), the kick-start guarantee, bypass, gain, polarity, clipper, meters, Auto Curve (including Maximize), the held graph and mix-check views, saving and loading (including damaged data), real-time safety and CPU worst cases | `build/LfoAudioTest_artefacts/Release/LfoAudioTest` |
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
  TriggerPanel.h        the Trigger key and its panel: switch, threshold meter, hold-off
  ControlStrip.h        the layout of the knobs, the Rate group and Auto Curve under the graph, shared by both tabs
  Theme.h               the design system: every colour, size and type size (hue only ever means band, kick or level)
  BrandMark.h           the MUVMNT LFO name in the top left (placeholder until the final wordmark)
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

MUVMNT LFO is open source under the [GNU Affero General Public License v3](LICENSE) (AGPL-3.0), the same license JUCE 8 is offered under. You can use, study, modify and share it, and if you distribute a modified version you must share its source under the same license.

It is an independent, from-scratch implementation inspired by the workflow of Xfer Records' LFOTool and the volume shaper in Cableguys' ShaperBox, and contains no code from either. Those products belong to their respective owners.

VST is a trademark of Steinberg Media Technologies GmbH. The VST3 SDK is used through JUCE.

The interface fonts are [IBM Plex Sans Condensed and IBM Plex Mono](https://github.com/IBM/plex) by IBM, and [Inter](https://rsms.me/inter/) by Rasmus Andersson, all bundled under the SIL Open Font License 1.1 (see the license files in `Assets/Fonts/`).
