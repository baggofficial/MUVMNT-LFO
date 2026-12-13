#pragma once
// "Maximize" under Auto Curve (Full Band): how far the curve may open at each slice of the cycle, from the kick and the sound
// added sample by sample. Pure C++ (no JUCE).
//
// While the sidechain is recorded, each slice keeps the loudest |kick + g x sound| for five gains g (0, 1/4 ... 1), and
// the mean of kick^2, kick x sound and sound^2. The loudest of |kick + g x sound| is convex in g, so a straight line between
// two of the five is never below the true value: reading between them can only be careful, never too generous.
//
// Two limits, and the curve gets the lower one:
//   peak:   adding the two must not go higher than the louder of them does alone
//   cancel: adding the sound must not take more than 2 dB off the kick's power, where the kick is really sounding
#include <algorithm>
#include <cmath>
#include <vector>

namespace headroom
{
    constexpr int gains = 5;                 // g = 0, 0.25, 0.5, 0.75, 1
    constexpr int flippedAt = gains + 3;     // ... then mean kick^2, mean kick x sound, mean sound^2, and last the loudest
    constexpr int values = flippedAt + gains - 1; // |kick - g x sound| for g above 0: what reversed polarity would give
    constexpr float peakSlack = 1.005f;      // rounding room: 0.04 dB over the louder one
    constexpr float cancelKeep = 0.70f;      // leave margin below 2 dB for gain changes inside the 26 ms window
    constexpr float kickSounding = 0.2f;     // the cancel limit applies where the kick is above this share of its peak

    // The gain the peak limit allows in one slice
    inline float peakGain(const float* v, float ceiling)
    {
        float allowed = 0.f;
        for (int j = 0; j + 1 < gains; ++j)
        {
            const float a = v[j], b = v[j + 1], from = (float) j / (gains - 1), step = 1.f / (gains - 1);
            if (b <= ceiling) { allowed = from + step; continue; }
            if (a <= ceiling && b > a) allowed = from + step * (ceiling - a) / (b - a);
            break;
        }
        return std::clamp(allowed, 0.f, 1.f);
    }

    // The gain the cancel limit allows, from the powers summed over a stretch: the largest g up to which
    // kick^2 + 2 g (kick x sound) + g^2 sound^2 stays at or above cancelKeep x kick^2
    inline float cancelGain(double kk, double ks, double ss)
    {
        const double a = ss, b = 2.0 * ks, c = (1.0 - cancelKeep) * kk;
        const double disc = b * b - 4.0 * a * c;
        if (! (a > 0.0 && ks < 0.0 && disc > 0.0)) return 1.f;
        return (float) std::clamp((-b - std::sqrt(disc)) / (2.0 * a), 0.0, 1.0);
    }

    // `cycles`: for each recorded cycle, slices x values. Slices a cycle has nothing for are all zero.
    // `ceiling`: the louder of the kick's and the sound's own peak. `radius`: slices to each side of about 13 ms.
    // Returns the gain allowed per slice: the tightest any of the cycles asks for.
    // `flipped`: the answer for the sound with its polarity reversed, from the same recording.
    inline std::vector<float> allowed(const std::vector<std::vector<float>>& cycles, int slices, float ceiling, float kickPeak, int radius,
                                      bool flipped = false)
    {
        std::vector<float> out((size_t) slices, 1.f);
        if (! (ceiling > 0.f)) return out;
        const double sounding = 0.5 * (double) (kickSounding * kickPeak) * (kickSounding * kickPeak);
        for (const auto& cycle : cycles)
        {
            if ((int) cycle.size() != slices * values) continue;
            for (int i = 0; i < slices; ++i)
            {
                const float* own = &cycle[(size_t) (i * values)];
                float peaks[gains];
                peaks[0] = own[0]; // with the curve closed there is only the kick, either way round
                for (int j = 1; j < gains; ++j) peaks[j] = flipped ? own[flippedAt + j - 1] : own[j];
                float g = peakGain(peaks, ceiling * peakSlack);
                double kk = 0.0, ks = 0.0, ss = 0.0;
                for (int k = -radius; k <= radius; ++k)
                {
                    const float* v = &cycle[(size_t) ((((i + k) % slices + slices) % slices) * values)];
                    kk += v[gains]; ks += (flipped ? -1.f : 1.f) * v[gains + 1]; ss += v[gains + 2];
                }
                if (kk / (2 * radius + 1) > sounding) g = std::min(g, cancelGain(kk, ks, ss));
                out[(size_t) i] = std::min(out[(size_t) i], g);
            }
        }
        return out;
    }
}
