#pragma once
// Pure C++ (no JUCE): "Spectra", a ducking that only cuts the sound where the kick has something to say.
//
// The low end (30 to 400 Hz) is cut into eight overlapping bands, each a 2nd-order band-pass (a trapezoidal state-variable
// filter, so the cutoffs can sit low without trouble). The kick runs through the same eight; how loud it is in each band, compared
// with its loudest band, says how much of that band is taken from the sound:
//
//   y = x - amount * (1 - floor) * sum over bands of  depth[band] * bandpass[band](x)
//
// where depth is 1 for the kick's loudest band, falls to 0 at 18 dB below it (and fades out with a quiet kick), and floor is
// -24 dB: that is as much as is taken from one band. With the amount at 0 nothing is added or subtracted (bit-exact). No look-ahead, so
// no latency; the band-passes add a little phase shift only where something is cut.
//
// Length: the kick is not in the plugin, so its own tail cannot be shortened. Instead each kick found in the sidechain opens a window of
// that length: the cut holds for half of it, fades out over the other half, and is gone after that whatever the kick is still doing.
#include <cmath>
#include <vector>
#include "TriggerDetector.h"

class Spectra
{
public:
    static constexpr int bands = 8;

    void prepare(double sampleRate)
    {
        sr = sampleRate;
        const double q = 2.6;
        for (int i = 0; i < bands; ++i)
        {
            const double hz = 30.0 * std::pow(400.0 / 30.0, (double) i / (bands - 1));
            const double g = std::tan(3.14159265358979323846 * hz / sampleRate);
            const double k = 1.0 / q;
            auto& c = coef[i];
            c.k = k; c.a1 = 1.0 / (1.0 + g * (g + k)); c.a2 = g * c.a1; c.a3 = g * c.a2;
        }
        up = 1.0 - std::exp(-1.0 / (0.0005 * sampleRate));
        down = 1.0 - std::exp(-1.0 / (0.020 * sampleRate));
        det.prepare(sampleRate);
        det.setThresholdDb(-36.0);
        det.setHoldMs(60.0);
        reset();
    }

    void reset()
    {
        for (auto& s : sound) for (auto& v : s) v = {};
        for (auto& v : kick) v = {};
        for (auto& e : level) e = 0.0;
        det.reset();
        age = 1 << 30;
    }

    // One sample of every channel of the sound (x, in place) against one sample of the kick. amount: 0..1.
    void tick(float* const* x, int channels, float kickSample, float amount, int lengthSamples)
    {
        if (det.process((double) kickSample)) age = 0;
        else if (age < (1 << 30)) ++age;
        // the window: full for the first half of the length, then a raised-cosine fade to nothing
        const int half = lengthSamples / 2 > 1 ? lengthSamples / 2 : 1;
        const double window = age < half ? 1.0 : age >= lengthSamples ? 0.0
                                                                    : 0.5 * (1.0 + std::cos(3.14159265358979323846 * (double) (age - half) / (double) half));
        double bandKick[bands];
        double loudest = 0.0;
        for (int b = 0; b < bands; ++b)
        {
            const double v = std::fabs(run(kick[b], coef[b], (double) kickSample));
            level[b] += (v > level[b] ? up : down) * (v - level[b]);
            bandKick[b] = level[b];
            loudest = loudest > level[b] ? loudest : level[b];
        }
        // how much of a kick there is at all: nothing below -50 dB, everything above -30 dB (of the loudest band)
        const double presence = loudest < 0.00316 ? 0.0 : loudest > 0.0316 ? 1.0 : (20.0 * std::log10(loudest) + 50.0) / 20.0;
        double depth[bands];
        for (int b = 0; b < bands; ++b)
        {
            const double rel = loudest > 1e-9 ? bandKick[b] / loudest : 0.0;          // 1 = as loud as the loudest band
            const double db = rel > 1e-4 ? 20.0 * std::log10(rel) : -80.0;
            depth[b] = window * presence * (db <= -18.0 ? 0.0 : db >= 0.0 ? 1.0 : (db + 18.0) / 18.0);
        }
        const double take = (double) amount * (1.0 - 0.0631);   // 0.0631 = -24 dB
        for (int ch = 0; ch < channels; ++ch)
        {
            const double in = (double) x[ch][0];
            double cut = 0.0;
            for (int b = 0; b < bands; ++b)
            {
                const double band = run(sound[ch][b], coef[b], in);
                cut += depth[b] * band;
            }
            x[ch][0] = (float) (in - take * cut);
        }
    }

private:
    struct Coef { double k = 1.0, a1 = 1.0, a2 = 0.0, a3 = 0.0; };
    struct State { double s1 = 0.0, s2 = 0.0; };
    // the band-pass output (peak gain 1 at the centre) of one trapezoidal state-variable filter
    static double run(State& s, const Coef& c, double x)
    {
        const double v3 = x - s.s2, v1 = c.a1 * s.s1 + c.a2 * v3, v2 = s.s2 + c.a2 * s.s1 + c.a3 * v3;
        s.s1 = 2.0 * v1 - s.s1;
        s.s2 = 2.0 * v2 - s.s2;
        return c.k * v1;
    }
    double sr = 48000.0, up = 1.0, down = 0.001;
    Coef coef[bands];
    State sound[2][bands], kick[bands];
    double level[bands] = {};
    TriggerDetector det;
    int age = 1 << 30;
};
