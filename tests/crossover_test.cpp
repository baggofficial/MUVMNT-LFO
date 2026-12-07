// Build & run:  clang++ -std=c++17 tests/crossover_test.cpp -o /tmp/xotest && /tmp/xotest
#include "../Source/Crossover.h"
#include "../Source/LinearPhaseCrossover.h"
#include "../Source/TriggerDetector.h"
#include <cassert>
#include <cstdio>
#include <vector>

// Sine amplitude from RMS (peak-picking misses the crest when the sample grid doesn't hit it)
static double amplitudeOf(const std::vector<double>& v, size_t from)
{
    double acc = 0;
    for (size_t i = from; i < v.size(); ++i) acc += v[i] * v[i];
    return std::sqrt(2.0 * acc / (double) (v.size() - from));
}

int main()
{
    const double sr = 48000.0;
    const int N = 48000;
    const Slope slopes[6] = { Slope::dB6, Slope::dB12, Slope::dB24, Slope::dB48, Slope::dB72, Slope::dB96 };
    const char* names[6] = { "6 dB", "12 dB", "24 dB", "48 dB", "72 dB", "96 dB" };
    double leak[6] = {};

    for (int si = 0; si < 6; ++si)
    {
        const Slope slope = slopes[si];
        auto make = [&](double f1, double f2) { Crossover x; x.prepare(sr); x.setSlope(slope); x.setFrequencies(f1, f2); return x; };

        // 1) Three bands recombine to a flat magnitude, at frequencies on both sides of both splits
        for (double f : { 30.0, 100.0, 200.0, 500.0, 1000.0, 2500.0, 6000.0, 12000.0 })
        {
            auto x = make(200.0, 2500.0);
            std::vector<double> sum(N);
            for (int i = 0; i < N; ++i)
            {
                double in = std::sin(2.0 * M_PI * f * i / sr), b[3];
                x.process3(0, in, b);
                sum[(size_t) i] = b[0] + b[1] + b[2];
            }
            const double a = amplitudeOf(sum, N / 2);
            if (std::fabs(a - 1.0) >= 0.01) std::printf("FAIL %s 3-band sum at %.0f Hz: %.4f\n", names[si], f, a);
            assert(std::fabs(a - 1.0) < 0.01);
        }

        // 2) Two bands recombine flat too
        for (double f : { 50.0, 200.0, 1000.0, 8000.0 })
        {
            auto x = make(200.0, 2500.0);
            std::vector<double> sum(N);
            for (int i = 0; i < N; ++i)
            {
                double in = std::sin(2.0 * M_PI * f * i / sr), b[3];
                x.process2(0, in, b);
                sum[(size_t) i] = b[0] + b[1] + b[2];
            }
            assert(std::fabs(amplitudeOf(sum, N / 2) - 1.0) < 0.01);
        }

        // 3) Level of each band at its crossover: -6 dB for Linkwitz-Riley, -3 dB for the 6 dB pair
        {
            auto x = make(1000.0, 8000.0);
            std::vector<double> lo(N), mid(N);
            for (int i = 0; i < N; ++i) { double b[3]; x.process3(0, std::sin(2.0 * M_PI * 1000.0 * i / sr), b); lo[(size_t) i] = b[0]; mid[(size_t) i] = b[1]; }
            const double expect = slope == Slope::dB6 ? 0.7071 : 0.5012;
            std::printf("%s: band level at the crossover: low %.3f, mid %.3f (expect ~%.3f)\n", names[si], amplitudeOf(lo, N / 2), amplitudeOf(mid, N / 2), expect);
            assert(std::fabs(amplitudeOf(lo, N / 2) - expect) < 0.02);
            assert(std::fabs(amplitudeOf(mid, N / 2) - expect) < 0.02);
        }

        // 4) How much of an 800 Hz tone leaks into the mid band when the low/mid split is at 200 Hz (2 octaves above... wait: 3 octaves)
        {
            auto x = make(1000.0, 8000.0);
            std::vector<double> hi(N);
            for (int i = 0; i < N; ++i) { double b[3]; x.process3(0, std::sin(2.0 * M_PI * 125.0 * i / sr), b); hi[(size_t) i] = b[1]; }
            leak[si] = amplitudeOf(hi, N / 2); // a 125 Hz tone, three octaves below the split, in the mid band
            std::printf("%s: 125 Hz tone leaking into the mid band (split 1 kHz): %.5f\n", names[si], leak[si]);
        }
    }

    // Mixed slopes (different slope per split) still recombine flat
    {
        Crossover x; x.prepare(sr); x.setSlopes(Slope::dB96, Slope::dB6); x.setFrequencies(200.0, 2500.0);
        for (double f : { 60.0, 300.0, 1500.0, 9000.0 })
        {
            x.reset();
            std::vector<double> sum(N);
            for (int i = 0; i < N; ++i) { double b[3]; x.process3(0, std::sin(2.0 * M_PI * f * i / sr), b); sum[(size_t) i] = b[0] + b[1] + b[2]; }
            assert(std::fabs(amplitudeOf(sum, N / 2) - 1.0) < 0.01);
        }
    }

    // The drawn response curves agree with the real filters: -6 dB (LR) or -3 dB (6 dB/oct) at the split,
    // and steeper slopes are lower one octave away
    {
        double octaveAbove[6];
        for (int si = 0; si < 6; ++si)
        {
            Splitter sp; sp.set(1000.0, sr, slopes[si]);
            const double expect = slopes[si] == Slope::dB6 ? 0.7071 : 0.5012;
            assert(std::fabs(sp.lowMagnitude(1000.0, sr) - expect) < 0.01);
            assert(std::fabs(sp.highMagnitude(1000.0, sr) - expect) < 0.01);
            assert(sp.lowMagnitude(30.0, sr) > 0.99 && sp.highMagnitude(15000.0, sr) > 0.97);
            octaveAbove[si] = sp.lowMagnitude(2000.0, sr);
        }
        assert(octaveAbove[0] > octaveAbove[2] && octaveAbove[2] > octaveAbove[3] && octaveAbove[3] > octaveAbove[4] && octaveAbove[4] > octaveAbove[5]);
    }

    // Steeper slopes must leak less
    for (int i = 1; i < 6; ++i) assert(leak[i - 1] > leak[i]);

    // Linear phase type: the bands add up to the input exactly (only later), in both channels, at any sample rate;
    // they have the Linkwitz-Riley magnitudes; the latency is about the same time at every rate
    for (double rate : { 44100.0, 48000.0, 96000.0 })
    {
        LinearPhaseCrossover lp; lp.prepare(rate);
        const int D = lp.latency();
        assert(std::fabs(D / rate - 0.048) < 0.004);
        for (int si = 0; si < 6; ++si)
            for (bool three : { false, true })
            {
                lp.reset(); lp.setTarget(150.0, 3000.0, slopes[si], slopes[si], three);
                std::vector<double> inL(20000), inR(20000);
                unsigned seed = 5;
                for (size_t i = 0; i < inL.size(); ++i) { seed = seed * 1664525u + 1013904223u; inL[i] = (seed >> 8) / 16777216.0 - 0.5; inR[i] = 0.3 * inL[i] - 0.1; }
                double worst = 0.0;
                for (size_t i = 0; i < inL.size(); ++i)
                {
                    const double x[2] = { inL[i], inR[i] };
                    double o[2][3];
                    lp.process(x, o);
                    const double wantL = i >= (size_t) D ? inL[i - (size_t) D] : 0.0, wantR = i >= (size_t) D ? inR[i - (size_t) D] : 0.0;
                    worst = std::max({ worst, std::fabs(o[0][0] + o[0][1] + o[0][2] - wantL), std::fabs(o[1][0] + o[1][1] + o[1][2] - wantR) });
                    if (!three) assert(o[0][1] == 0.0);
                }
                assert(worst < 1e-12);
            }
        // a tone an octave below / at / above the split comes out of the low band at the drawn level
        for (double f : { 500.0, 1000.0, 2000.0 })
        {
            lp.reset(); lp.setTarget(1000.0, 8000.0, Slope::dB24, Slope::dB24, true);
            const int N = (int) rate;
            std::vector<double> low((size_t) N);
            for (int i = 0; i < N; ++i)
            {
                const double v = std::sin(2.0 * M_PI * f * i / rate), x[2] = { v, v };
                double o[2][3];
                lp.process(x, o);
                low[(size_t) i] = o[0][0];
            }
            assert(std::fabs(amplitudeOf(low, N / 2) - LinearPhaseCrossover::lowMagnitude(f, 1000.0, Slope::dB24)) < 0.01);
        }
    }

    // ---- sidechain trigger detector ----
    {
        auto kick = [](std::vector<double>& x, size_t s0, double rate, double tau) {
            double ph = 0.0;
            for (size_t i = 0; i < (size_t) (0.5 * rate) && s0 + i < x.size(); ++i)
            {
                const double t = (double) i / rate;
                ph += 2.0 * M_PI * (50.0 + 250.0 * std::exp(-t / 0.018)) / rate;
                x[s0 + i] += 0.9 * std::sin(ph) * std::exp(-t / tau) * (t < 0.0005 ? t / 0.0005 : 1.0);
            }
        };
        for (double rate : { 44100.0, 48000.0, 96000.0 })
        {
            auto run = [&](const std::vector<double>& x, std::vector<size_t>& hits, double thrDb = -24.0, double holdMs = 60.0) {
                TriggerDetector d; d.prepare(rate); d.setThresholdDb(thrDb); d.setHoldMs(holdMs);
                hits.clear();
                for (size_t i = 0; i < x.size(); ++i) if (d.process(x[i])) hits.push_back(i);
            };
            std::vector<size_t> hits;
            // four on the floor: every kick found, within 1 ms of its start
            std::vector<double> x((size_t) (rate * 3.5), 0.0);
            std::vector<size_t> starts;
            for (int k = 0; k < 8; ++k) { starts.push_back((size_t) (rate * (0.1 + 0.4 * k))); kick(x, starts.back(), rate, 0.12); }
            run(x, hits);
            assert(hits.size() == 8);
            for (size_t k = 0; k < 8; ++k) assert(hits[k] >= starts[k] && hits[k] - starts[k] < (size_t) (0.001 * rate));
            // a roll: eight kicks 100 ms apart, each on the tail of the last
            std::fill(x.begin(), x.end(), 0.0); starts.clear();
            for (int k = 0; k < 8; ++k) { starts.push_back((size_t) (rate * (0.1 + 0.1 * k))); kick(x, starts.back(), rate, 0.12); }
            run(x, hits);
            assert(hits.size() == 8);
            // one long low kick is one hit, whatever its ripple (35 Hz, long tail)
            std::fill(x.begin(), x.end(), 0.0);
            for (size_t i = 0; i < x.size(); ++i) { const double t = (double) i / rate; x[i] = t > 0.1 ? 0.8 * std::sin(2.0 * M_PI * 35.0 * (t - 0.1)) * std::exp(-(t - 0.1) / 0.3) : 0.0; }
            run(x, hits);
            assert(hits.size() == 1);
            // highs never count, quiet kicks below the threshold never count
            for (size_t i = 0; i < x.size(); ++i) x[i] = 0.9 * std::sin(2.0 * M_PI * 8000.0 * (double) i / rate);
            run(x, hits);
            assert(hits.empty());
            std::fill(x.begin(), x.end(), 0.0); kick(x, (size_t) (rate * 0.2), rate, 0.12);
            for (double& v : x) v *= 0.05;   // -26 dB
            run(x, hits, -6.0);
            assert(hits.empty());
            // garbage in: no hits, no crash, and it recovers
            TriggerDetector d; d.prepare(rate); d.setThresholdDb(-24.0);
            for (int i = 0; i < 1000; ++i) assert(! d.process(i % 2 ? NAN : INFINITY));
            assert(std::isfinite(d.level()));
        }
    }

    std::puts("crossover tests passed");
    return 0;
}
