#pragma once
// Pure C++ (no JUCE) so it can be unit-tested anywhere.
//
// Finds kick hits in the sidechain signal, one sample at a time, with no look-ahead and no delay of its own:
// the signal is low-passed (so hats and snares do not count), rectified, and followed by an envelope that rises at once
// and falls over ~20 ms. A hit is the sample where that envelope is above the threshold AND has risen to twice its
// recent low point, so the first kick after silence counts the moment it crosses the threshold, and so does a kick that
// lands on the ringing tail of the one before (rolls). After a hit the detector waits for the hold-off to run out and
// for the level to fall below half of that kick's own peak before it listens again, so one kick is one hit.
// (The 2x rise is wider than the ripple a rectified 30 Hz tone leaves in the envelope, about 1.75x.)
#include <algorithm>
#include <cmath>

class TriggerDetector
{
public:
    static constexpr double lowPassHz = 150.0;     // what counts as a kick: the part of the signal below this
    static constexpr double releaseSeconds = 0.020;

    void prepare(double sampleRate)
    {
        sr = sampleRate > 1000.0 ? sampleRate : 44100.0;
        lpA = 1.0 - std::exp(-2.0 * 3.14159265358979323846 * lowPassHz / sr);
        releaseA = std::exp(-1.0 / (releaseSeconds * sr));
        setHoldMs(holdMs);
        reset();
    }

    // Full band: the detector hears the whole signal instead of the part below 150 Hz, so a kick that is mostly click is found too
    // (use it when the sidechain carries the kick alone: hats and snares would count as well)
    void setFullBand(bool on) { fullBand = on; }

    void reset() { y = 0.0; env = 0.0; trough = 0.0; peak = 0.0; armed = true; holdLeft = 0; }

    void setThresholdDb(double db)
    {
        db = std::clamp(db, -80.0, 6.0);
        threshold = std::pow(10.0, db / 20.0);
    }
    void setHoldMs(double ms)
    {
        holdMs = std::clamp(ms, 1.0, 2000.0);
        holdSamples = (int) (holdMs * 0.001 * sr);
    }

    // One sample of the (mono) sidechain. True on the sample a new kick is found.
    bool process(double x)
    {
        if (!(std::fabs(x) < 1e6)) x = 0.0;           // NaN / Inf / absurd input: treat as silence
        y = fullBand ? x : y + lpA * (x - y);
        const double v = std::fabs(y);
        env = v > env ? v : env * releaseA;
        if (holdLeft > 0) --holdLeft;
        if (armed)
        {
            trough = std::min(trough, env);
            if (holdLeft == 0 && env > threshold && env > riseRatio * trough) { armed = false; holdLeft = holdSamples; peak = env; return true; }
        }
        else
        {
            peak = std::max(peak, env);
            if (holdLeft == 0 && env < 0.5 * peak) { armed = true; trough = env; }
        }
        return false;
    }

    double level() const { return env; }   // for the meter

private:
    static constexpr double riseRatio = 2.0;
    double sr = 44100.0, lpA = 0.0, releaseA = 0.0, threshold = 0.063, holdMs = 60.0;
    double y = 0.0, env = 0.0, trough = 0.0, peak = 0.0;
    int holdSamples = 0, holdLeft = 0;
    bool armed = true, fullBand = false;
};
