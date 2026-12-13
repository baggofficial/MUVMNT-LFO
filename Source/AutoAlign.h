#pragma once
#include <algorithm>
#include <cmath>
#include <vector>

// Auto align: finds how long to hold the sound back (and whether to reverse its polarity) so the low end of the kick and the
// low end of the sound add up instead of cancelling. Plain C++ on two recorded stretches of audio, so it is testable alone.
//
// Both are low-passed at about 150 Hz (where kick and bass actually meet), thinned to a quarter of the rate and then compared
// (over the kick's tail only) at every delay from 0 to maxMs: the sum of kick[n] * sound[n - delay] is largest where the two move together. A negative
// sum at its largest means "reverse the polarity". Of all the delays that do nearly as well as the best one, the shortest wins,
// so the sound is held back no longer than it needs to be.
namespace autoalign
{
    struct Result
    {
        bool valid = false;      // false: the recording had no kick, no sound, or nothing they have in common
        float delayMs = 0.f;
        bool invert = false;     // reverse the polarity of the sound as it was recorded
        float match = 0.f;       // 0..1, how well the two then line up (1 = identical in the low end)
    };

    // The scratch the analysis works in. Reserve it once (on the message thread) and the analysis never allocates, so it can
    // also run on the audio thread (Adaptive does, once per kick).
    struct Workspace
    {
        std::vector<float> k, x, weight;
        std::vector<double> level, c;
        void reserve(int maxSamples, int maxLags)
        {
            const size_t m = (size_t) (maxSamples / 4 + 8);
            k.reserve(m); x.reserve(m); weight.reserve(m); level.reserve(m);
            c.reserve((size_t) maxLags + 8);
        }
    };

    namespace detail
    {
        // two one-pole low-passes in a row, then every 4th sample: about 12 kHz of audio is plenty for content below 300 Hz
        inline void lowThinned(std::vector<float>& out, const float* x, int n, double sr, int step)
        {
            out.clear();
            const double a = 1.0 - std::exp(-6.283185307179586 * 150.0 / sr);
            double s1 = 0.0, s2 = 0.0;
            for (int i = 0; i < n; ++i)
            {
                const double v = std::isfinite(x[i]) ? (double) x[i] : 0.0;
                s1 += a * (v - s1);
                s2 += a * (s1 - s2);
                if (i % step == 0) out.push_back((float) s2);
            }
        }
    }

    // The comparison itself, on ws.k and ws.x: the two already low-passed and thinned to `rate` samples a second.
    // (Adaptive thins as the audio arrives, so that once per kick only this part is left to do.)
    inline Result compare(Workspace& ws, double rate, float maxMs = 20.f)
    {
        Result r;
        const auto& k = ws.k;
        const auto& x = ws.x;
        const int m = (int) std::min(k.size(), x.size());
        const double stepSeconds = 1.0 / rate;
        const int lags = std::max(1, (int) std::floor((double) maxMs * 0.001 / stepSeconds));
        if (m <= lags + 16) return r;

        // Only the kick's tail counts: where its level has fallen below half of its loudest, and is still there. The head of a kick
        // is where the sound is ducked away, and its pitch still sweeps; the tail is where the returning sound meets it.
        auto& weight = ws.weight;
        weight.assign((size_t) m, 0.f);
        {
            const double down = 1.0 - std::exp(-1.0 / (0.015 * rate));
            auto& level = ws.level;
            level.assign((size_t) m, 0.0);
            double e = 0.0, top = 0.0;
            for (int i = 0; i < m; ++i)
            {
                const double a = std::fabs((double) k[(size_t) i]);
                e = a > e ? a : e + down * (a - e);
                level[(size_t) i] = e;
                top = std::max(top, e);
            }
            int used = 0;
            for (int i = lags; i < m; ++i)
                if (level[(size_t) i] < 0.5 * top && level[(size_t) i] > 0.04 * top) { weight[(size_t) i] = 1.f; ++used; }
            if (used < m / 50) for (int i = lags; i < m; ++i) weight[(size_t) i] = 1.f;   // too short a kick to have a tail: use all of it
        }
        double ek = 0.0, ex = 0.0;
        for (int i = lags; i < m; ++i)
            if (weight[(size_t) i] > 0.f) { ek += (double) k[(size_t) i] * k[(size_t) i]; ex += (double) x[(size_t) i] * x[(size_t) i]; }
        // a kick at -60 dB or a sound at -80 dB (low-passed, mean square over the recording) counts as nothing there
        const double count = (double) (m - lags);
        if (ek / count < 1e-6 || ex / count < 1e-8) return r;

        auto& c = ws.c;
        c.assign((size_t) lags + 1, 0.0);
        const double norm = 1.0 / std::sqrt(ek * ex);
        for (int d = 0; d <= lags; ++d)
        {
            double sum = 0.0;
            for (int i = lags; i < m; ++i)
                if (weight[(size_t) i] > 0.f) sum += (double) k[(size_t) i] * x[(size_t) (i - d)];
            c[(size_t) d] = sum * norm;
        }
        double best = 0.0;
        for (double v : c) best = std::max(best, std::fabs(v));
        if (best < 0.1) return r;   // nothing the two have in common in the low end

        // the first delay that does nearly as well as the best, then the top of that hump
        int first = 0;
        while (std::fabs(c[(size_t) first]) < 0.95 * best) ++first;
        int top = first;
        for (int d = first; d <= lags && std::fabs(c[(size_t) d]) >= 0.95 * best; ++d)
            if (std::fabs(c[(size_t) d]) > std::fabs(c[(size_t) top])) top = d;
        // parabola through the top three points for a position between two steps
        double at = (double) top;
        if (top > 0 && top < lags)
        {
            const double a = std::fabs(c[(size_t) top - 1]), b = std::fabs(c[(size_t) top]), d = std::fabs(c[(size_t) top + 1]);
            const double denom = a - 2.0 * b + d;
            if (std::fabs(denom) > 1e-12) at += std::max(-0.5, std::min(0.5, 0.5 * (a - d) / denom));
        }
        r.valid = true;
        r.delayMs = (float) std::max(0.0, std::min((double) maxMs, at * stepSeconds * 1000.0));
        r.invert = c[(size_t) top] < 0.0;
        r.match = (float) std::min(1.0, std::fabs(c[(size_t) top]));
        return r;
    }

    inline Result analyse(Workspace& ws, const float* kick, const float* sound, int n, double sampleRate, float maxMs = 20.f)
    {
        if (kick == nullptr || sound == nullptr || n < 1024 || ! (sampleRate > 8000.0)) return {};
        const int step = 4;
        detail::lowThinned(ws.k, kick, n, sampleRate, step);
        detail::lowThinned(ws.x, sound, n, sampleRate, step);
        return compare(ws, sampleRate / (double) step, maxMs);
    }

    // Convenience for the message thread: allocates its own scratch
    inline Result analyse(const float* kick, const float* sound, int n, double sampleRate, float maxMs = 20.f)
    {
        Workspace ws;
        return analyse(ws, kick, sound, n, sampleRate, maxMs);
    }
}
