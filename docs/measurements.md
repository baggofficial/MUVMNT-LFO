# Performance and measurements

[Back to the README](../README.md)

## Performance

If you're short on CPU, try **30 fps** in the top bar or close the window. The audio keeps running at the same sample rate. Leaving a delay active during bypass still costs some CPU because the plugin keeps the delay buffers up to date.

### Measurements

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


### Test measurements in pictures · level, distortion, kick start, crossover, Spectral duck

The audio tests also measure the plugin the way an audio engineer would: level in against level out, distortion, aliasing, latency, and how a kick is handled. Set `LFO_PLOTS_DIR` and the test program writes the data; [make_report.py](../tests/make_report.py) turns it into one HTML page (standard Python only), and can write the charts below as SVG files.

```bash
LFO_PLOTS_DIR=out ./build/LfoAudioTest_artefacts/Release/LfoAudioTest
python3 tests/make_report.py out docs/images/measurements
```

**Level and distortion.** With flat curves, output level follows input level in a straight line from -100 to 0 dBFS in every mode (error 0.0000 dB), and the neutral distortion plus noise is -149 to -152 dB, the limit of 32-bit audio. A sweep through the plugin is one clean diagonal line:

![Spectrogram of a sweep through the plugin with the clipper off: one clean diagonal line](images/measurements/sweep_neutral.png)

**The output clipper does not oversample.** A 1 dB overdriven sweep shows harmonics and, where they pass the top of the spectrum, aliasing that folds back down. Bass and kicks barely alias; loud high frequencies do.

![Spectrogram of a sweep through the soft clipper, 1 dB over the ceiling, with harmonics and aliasing](images/measurements/sweep_soft.png)

![Spectrum of a 10 kHz tone through the soft and hard clipper, with aliasing peaks](images/measurements/m-tone-clipper.svg)

**Kick start.** The kick (green) and how loud the sound is (1 = full level, 0 = silent), in the first milliseconds of a kick. The red line is the sound without Pre-duck: it plays at full level until the detector finds the kick (0.33 ms in here), so a little leaks through. The blue line is the sound with Pre-duck: it is held back by a few milliseconds (the DAW makes up for the delay), so it is already silent when the kick starts. The default is 3 ms. A kick whose body comes late is found later and needs more:

![Sound level around a click + body kick, with and without Pre-duck](images/measurements/m-kickstart-0.svg)

![Sound level around a kick whose body comes 4 ms after the click, with and without Pre-duck](images/measurements/m-kickstart-4.svg)

**Trigger detection.** What the detector hears and where it fires, for a slow-attack kick:

![A slow-attack kick, what the trigger detector hears, and where it fires](images/measurements/m-trigger-2.svg)

**Crossover and Linear phase.** The bands for every slope, and a click through Crossover (same timing, smeared phase) against Linear phase (one clean, delayed spike):

![Low and high band at every crossover slope](images/measurements/m-crossover-bands.svg)

![A click through Crossover and Linear phase](images/measurements/m-impulse.svg)

**Spectral duck.** It cuts the kick's frequencies in a saw wave and leaves the rest, and the Length sets how long the cut lasts:

![Spectrum of a saw under a kick with Spectral duck off and on](images/measurements/m-spectral-duck-spectrum.svg)

![How quickly the sound returns after the kick for three Length settings](images/measurements/m-spectral-duck-length.svg)

