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

**0.1.12 beta** · [Installation](#install) · [FL Studio setup](#sidechain-your-kick-fl-studio) · [User guide](docs/guide.md) · [Release notes](https://github.com/baggofficial/MUVMNT-LFO/releases/tag/v0.1.12-beta) · [Other versions](https://github.com/baggofficial/MUVMNT-LFO/releases)

![Full Band with a blue point selected on the rising curve over the grey input and pitch-coloured output](docs/images/single-dark.png)

**New in 0.1.12** — A [MIDI trigger](#midi-trigger) lets MIDI notes start the curve, in Sync, Hz and Multiband. Audio processing and latency are unchanged unless you switch it on.

## Features

- [**Full Band and Multiband**](docs/guide.md#which-mode-should-i-use) — One curve for the whole signal or separate curves for two or three frequency bands.
- [**Sync, Hz and MIDI**](docs/guide.md#timing-and-midi) — Tempo sync, free-running modulation and MIDI retrigger in Full Band Hz mode.
- [**Audio and MIDI trigger**](#sidechain-trigger) — Follows off-grid kicks or MIDI notes, with optional Pre-duck to clear the attack.
- [**Auto Curve**](docs/guide.md#auto-curve) — Builds editable curves from your kick and bass. [Maximize](docs/guide.md#maximize-full-band) accounts for peaks and cancellation.
- [**Phase alignment**](docs/guide.md#align) — Matches bass timing and polarity to the kick, once or on every hit.
- [**Spectral duck and Ring mod**](docs/guide.md#kick-fx) — Cuts competing frequencies from 30 to 400 Hz or modulates gain with the kick waveform.

![Multiband with draggable crossover frequencies and band levels above the selected band's curve](docs/images/multiband-dark.png)

The [user guide](docs/guide.md) has more screenshots and every control.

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

### Sidechain trigger

Open **Trigger** above the graph and switch on **Sidechain trigger**. Play the quietest kick you want to catch and drag the yellow **Threshold** marker just below its peak. Each kick then starts the curve, which plays once and waits for the next one. **Pre-duck** (3 ms by default) delays the sound so it can dip before the kick. [More on the trigger](docs/guide.md#sidechain-trigger).

![Trigger panel with an 8 ms Pre-duck setting and the gold KICK line near the start of the curve](docs/images/trigger-dark.png)

### MIDI trigger

Switch on **MIDI trigger** in the same panel to start the curve from MIDI notes instead of, or as well as, a kick. Every note-on starts it once, and a chord counts as one hit.

**In FL Studio**, MIDI doesn't reach an effect plugin by default, so send it through a port:

1. **Make the notes.** In the Channel Rack, add a **MIDI Out** channel (the + button, then MIDI Out). In its settings, set **Port** to a number, for example 1. Draw your ghost notes for it in the Piano Roll. The pitch doesn't matter, because every note-on counts.
2. **Let the plugin listen.** Open MUVMNT LFO in the Mixer insert. Click the small gear or arrow icon at the top left of the plugin window, which opens FL's plugin wrapper settings. Go to the **MIDI** tab and set **Input port** to the same number as the MIDI Out channel.
3. **Switch it on.** In the plugin, click **MIDI trigger** in the Trigger panel. Press play. The curve should fire on each note and rest at full level in between.

<a id="ableton-live-sync-companion-development-build"></a>
### Ableton Live

Live can feed a plug-in a beat position that runs ahead of the audio after a device with lookahead. Drop the optional [MUVMNT Live Sync](MaxForLive/MUVMNT%20Live%20Sync.amxd) Max for Live device (also on the [release page](https://github.com/baggofficial/MUVMNT-LFO/releases/tag/v0.1.12-beta)) on Main and every MUVMNT LFO is corrected, with nothing to configure. [What it covers and what it doesn't](docs/guide.md#ableton-live-sync-companion).

## Which mode should I use?

Start with **Full Band**: one curve on the whole signal, with no filtering and no latency. Switch to **Multiband** to duck lows, mids and highs differently: **Crossover** for clean separation, **Dynamic EQ** to stay close to the original, **Linear phase** for mixing when about 48 ms of latency is fine. [The trade-offs](docs/guide.md#which-mode-should-i-use).

## Troubleshooting

| Problem | Try |
|---|---|
| The plugin isn't in my DAW | Copy the whole `MUVMNT LFO.vst3` folder (Windows) or file (macOS) to the VST3 folder in [Install](#install), then rescan. In FL Studio: **Options > Manage plugins > Find installed plugins** |
| macOS says the plugin can't be opened or is damaged | Run the `xattr` command in [Install](#install), or click **Open Anyway** in System Settings > Privacy & Security (the same step explains it), then rescan |
| The kick doesn't show up | Check the [sidechain steps](#sidechain-your-kick-fl-studio): the dot beside the sidechain input must be lit, the project must be playing, and the plugin window must be open |
| Auto Curve says it can't make a curve | The message says why. See **When it refuses** under [Auto Curve](docs/guide.md#auto-curve) |
| The graph doesn't move | It only records while the window is open, and it holds the last picture when your DAW is stopped |
| The sound clicks | Ease the steep part of the curve or add some Smooth |
| [A click slips through when FL Studio loops to bar 1](https://github.com/baggofficial/MUVMNT-LFO/issues/6) | If the first hit should be silent, bring the curve down to 0% just before the end and hold it there through the loop point |
| [Reset curve is hard to read after switching themes](https://github.com/baggofficial/MUVMNT-LFO/issues/5) | If two plugin windows were open, close and reopen the affected window to refresh its colours |
| The peaks got higher in Multiband | Normal with Crossover, see [the trade-offs](docs/guide.md#which-mode-should-i-use). Lower OUT or use the Clipper |

## Report a bug or suggest something

Open an [issue](https://github.com/baggofficial/MUVMNT-LFO/issues/new). It helps to include:

- the version you have, such as `v0.1.12-beta` (the name of the release you downloaded it from)
- your DAW and its version, and Windows or macOS
- what you did, what you expected and what happened instead
- a screenshot of the plugin, if it's about what you see
## Known limitations

- **Tested by hand mainly in FL Studio on Windows 10,** and a bit in FL Studio on an Apple Silicon Mac. Intel Macs and other DAWs have had little or no hand testing.
- **The sidechain trigger finds kicks by level**, so it needs a clear kick and a threshold that suits it. Very quiet or slow-attack kicks are found late.
- **MIDI trigger counts every note:** there is no note range or channel filter yet.
- **Auto Curve only knows recent audio**, and Maximize works in Full Band only.
- **Not built yet:** a full preset browser, copying whole Multiband setups, and AU, AAX or CLAP.

### Planned

Ideas and plans live in [Issues](https://github.com/baggofficial/MUVMNT-LFO/issues): [choosing which MIDI notes trigger the curve](https://github.com/baggofficial/MUVMNT-LFO/issues/1) (audio and MIDI triggering are built in), [saving and loading whole setups as presets](https://github.com/baggofficial/MUVMNT-LFO/issues/2), [calmer clipping lines in Multiband](https://github.com/baggofficial/MUVMNT-LFO/issues/3) and [swing in Sync mode](https://github.com/baggofficial/MUVMNT-LFO/issues/4).

## For developers

C++17 and JUCE 8, built with CMake:

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --parallel
```

[Building, testing, design and project layout](docs/development.md) · [Performance and measurements](docs/measurements.md)

## About BAGG

BAGG is a Danish electronic music producer making bass-heavy music across bass house, dubstep, hybrid trap, drum & bass, hardstyle and hard techno. If you enjoy the plugin, have a listen.

[Website](https://thebaggpack.com/music) · [Spotify](https://open.spotify.com/artist/6TKPGIjpbGko3z9jzdQwCH) · [Apple Music](https://music.apple.com/us/artist/bagg/1552540536) · [SoundCloud](https://soundcloud.com/bagggggg) · [YouTube](https://www.youtube.com/channel/UCci5FR_zW4qKQq0wezdbmMg) · [Instagram](https://www.instagram.com/bagg.beats/)

## License and credits

MUVMNT LFO is independent and has no connection to the makers of LFO Tool, ShaperBox, VolumeShaper or Kickstart.

MUVMNT LFO is open source under the [GNU Affero General Public License v3](LICENSE) (AGPL-3.0), the same license JUCE 8 is offered under. You can use, study, modify and share it, and if you distribute a modified version you must share its source under the same license.

It is an independent, from-scratch implementation inspired by the workflow of Xfer Records' LFOTool and the volume shaper in Cableguys' ShaperBox, and contains no code from either. Those products belong to their respective owners.

VST is a trademark of Steinberg Media Technologies GmbH. The VST3 SDK is used through JUCE.

The interface fonts are [IBM Plex Sans Condensed and IBM Plex Mono](https://github.com/IBM/plex) by IBM, and [Inter](https://rsms.me/inter/) by Rasmus Andersson, all bundled under the SIL Open Font License 1.1 (see the license files in `Assets/Fonts/`).
