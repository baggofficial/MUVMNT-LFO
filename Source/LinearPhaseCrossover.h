#pragma once
// Pure C++ (no JUCE): the "Linear phase" multiband type.
//
// The bands have the same shapes as Crossover.h's slopes (a low side of 1 / (1 + (f/fc)^n), the Linkwitz-Riley magnitude,
// with n = 1, 2, 4, 8, 12, 16 for 6 ... 96 dB/oct), but no phase shift: each split is a symmetric FIR low-pass, and
//   low = LP1 x,   mid = LP2 x - LP1 x,   high = x - LP2 x       (two bands: low = LP1 x, high = x - LP1 x)
// so the bands add up to the input exactly, only later.
//
// The price is latency: the filters reach L samples either side of their centre (about 43 ms), and they run on FFTs in
// blocks of P samples (uniformly partitioned overlap-save), so every band comes out latency() = L + P samples late.
// Moving a split designs new filters at a block boundary; that block crossfades from the old filters to the new ones.
// Everything is allocated in prepare(): process() never allocates.
#include <algorithm>
#include <cmath>
#include <complex>
#include <vector>
#include "Crossover.h" // kPi, Slope

// A plain iterative radix-2 FFT (no scaling either way)
class SimpleFft
{
public:
    void init(int n)
    {
        size = n;
        rev.assign((size_t) n, 0);
        int bits = 0;
        while ((1 << bits) < n) ++bits;
        for (int i = 0; i < n; ++i)
        {
            int r = 0;
            for (int b = 0; b < bits; ++b) if (i & (1 << b)) r |= 1 << (bits - 1 - b);
            rev[(size_t) i] = r;
        }
        twiddle.resize((size_t) n / 2);
        for (int i = 0; i < n / 2; ++i) twiddle[(size_t) i] = std::polar(1.0, -2.0 * kPi * i / n);
    }

    void transform(std::complex<double>* d, bool inverse) const
    {
        for (int i = 0; i < size; ++i)
            if (i < rev[(size_t) i]) std::swap(d[i], d[rev[(size_t) i]]);
        for (int len = 2; len <= size; len <<= 1)
        {
            const int half = len / 2, step = size / len;
            for (int start = 0; start < size; start += len)
                for (int k = 0; k < half; ++k)
                {   // written out: std::complex's operator* checks for NaN and infinity, which is slow
                    const auto& w = twiddle[(size_t) (k * step)];
                    const double wr = w.real(), wi = inverse ? -w.imag() : w.imag();
                    auto& a = d[start + k];
                    auto& b = d[start + k + half];
                    const double tr = b.real() * wr - b.imag() * wi, ti = b.real() * wi + b.imag() * wr;
                    b = { a.real() - tr, a.imag() - ti };
                    a = { a.real() + tr, a.imag() + ti };
                }
        }
    }

private:
    int size = 0;
    std::vector<int> rev;
    std::vector<std::complex<double>> twiddle;
};

class LinearPhaseCrossover
{
public:
    static constexpr int channels = 2;

    // the steepness order n of each slope (the low side is 1 / (1 + (f/fc)^n); 6 dB/oct per step of n)
    static int order(Slope s)
    {
        switch (s)
        {
            case Slope::dB6: return 1;
            case Slope::dB12: return 2;
            case Slope::dB24: return 4;
            case Slope::dB48: return 8;
            case Slope::dB72: return 12;
            case Slope::dB96: default: return 16;
        }
    }

    void prepare(double sampleRate)
    {
        sr = sampleRate;
        const double scale = sr / 48000.0;
        L = std::clamp((int) std::lround(2048.0 * scale), 256, 8192);
        P = 64;   // the FFT block: 256 at 44.1 and 48 kHz, 512 at 88.2 and 96, 1024 at 176.4 and 192
        while (P < 1024 && P < (int) std::lround(256.0 * scale)) P *= 2;
        F = 2 * P;
        K = (2 * L + 1 + P - 1) / P;
        D = L + P;
        fft.init(F);
        designN = 1;
        while (designN < 4 * L) designN *= 2;
        designFft.init(designN);

        for (int ch = 0; ch < channels; ++ch)
        {
            prevIn[ch].assign((size_t) P, 0.0);
            curIn[ch].assign((size_t) P, 0.0);
            fdl[ch].assign(ch == 0 ? (size_t) (K * F) : 0, {});   // one delay line holds both channels
            for (auto& o : out[ch]) o.assign((size_t) P, 0.0);
            delay[ch].assign((size_t) D, 0.0);
        }
        for (auto& set : kernel)
            for (auto& k : set) k.assign((size_t) (K * F), {});
        work.assign((size_t) F, {});
        acc.assign((size_t) F, {});
        accOld.assign((size_t) F, {});
        design.assign((size_t) designN, {});
        taps.assign((size_t) (2 * L + 1), 0.0);
        window.resize((size_t) (2 * L + 1));
        // Kaiser window (beta 6): tames the cut at the filters' ends without blurring the slopes much
        auto bessel0 = [](double x) { double sum = 1.0, term = 1.0; for (int k = 1; k < 40; ++k) { term *= (x / (2.0 * k)) * (x / (2.0 * k)); sum += term; } return sum; };
        const double beta = 6.0, norm = bessel0(beta);
        for (int j = 0; j <= 2 * L; ++j)
        {
            const double r = (double) (j - L) / (double) L;
            window[(size_t) j] = bessel0(beta * std::sqrt(std::max(0.0, 1.0 - r * r))) / norm;
        }
        reset();
    }

    int latency() const { return D; }

    void reset()
    {
        for (int ch = 0; ch < channels; ++ch)
        {
            std::fill(prevIn[ch].begin(), prevIn[ch].end(), 0.0);
            std::fill(curIn[ch].begin(), curIn[ch].end(), 0.0);
            std::fill(fdl[ch].begin(), fdl[ch].end(), std::complex<double> {});
            for (auto& o : out[ch]) std::fill(o.begin(), o.end(), 0.0);
            std::fill(delay[ch].begin(), delay[ch].end(), 0.0);
        }
        idx = 0; fdlPos = 0; delayPos = 0;
        designed = false; sinceDesign = 0;
    }

    // what the splits should be; picked up at the next block boundary
    void setTarget(double f1, double f2, Slope s1, Slope s2, bool threeBands)
    {
        const double maxF = 0.45 * sr;
        want1 = std::clamp(f1, 20.0, maxF);
        want2 = std::clamp(f2, want1 * 1.2, maxF);
        wantSlope1 = s1; wantSlope2 = s2;
        three = threeBands;
    }

    // One sample of each channel; out3[ch] = low, mid, high of the input latency() samples ago
    void process(const double* x, double (*out3)[3])
    {
        if (!designed) redesign(false);
        for (int ch = 0; ch < channels; ++ch)
        {
            const double xd = delay[ch][(size_t) delayPos];
            delay[ch][(size_t) delayPos] = x[ch];
            curIn[ch][(size_t) idx] = x[ch];
            const double lp1 = out[ch][0][(size_t) idx], lp2 = out[ch][1][(size_t) idx];
            if (three) { out3[ch][0] = lp1; out3[ch][1] = lp2 - lp1; out3[ch][2] = xd - lp2; }
            else       { out3[ch][0] = lp1; out3[ch][1] = 0.0;       out3[ch][2] = xd - lp1; }
        }
        if (++delayPos == D) delayPos = 0;
        if (++idx == P) { runBlock(); idx = 0; }
    }

    // the magnitude of one split's low side at a frequency (the same curve Crossover.h draws, without phase)
    static double lowMagnitude(double hz, double fc, Slope s) { return 1.0 / (1.0 + std::pow(hz / fc, (double) order(s))); }

private:
    void runBlock()
    {
        ++sinceDesign;
        const bool moved = std::fabs(want1 / cur1 - 1.0) > 1e-4 || std::fabs(want2 / cur2 - 1.0) > 1e-4
                           || wantSlope1 != curSlope1 || wantSlope2 != curSlope2;
        const bool fade = moved && sinceDesign >= 4 && redesign(true); // at most every 4 blocks while a split moves

        // Both channels in one complex signal (left real, right imaginary): the filters are real, so after filtering
        // the left channel is still the real part and the right one the imaginary part. Half the FFTs.
        // The newest 2P input samples -> one spectrum into the delay line.
        for (int i = 0; i < P; ++i)
        {
            work[(size_t) i] = { prevIn[0][(size_t) i], prevIn[1][(size_t) i] };
            work[(size_t) (P + i)] = { curIn[0][(size_t) i], curIn[1][(size_t) i] };
        }
        fft.transform(work.data(), false);
        std::copy(work.begin(), work.end(), fdl[0].begin() + fdlPos * F);
        for (int ch = 0; ch < channels; ++ch) std::swap(prevIn[ch], curIn[ch]);

        const double scale = 1.0 / F;
        for (int f = 0; f < (three ? 2 : 1); ++f)
        {
            convolve(kernel[active][f], acc);
            if (fade) convolve(kernel[1 - active][f], accOld);
            for (int i = 0; i < P; ++i)
            {
                const auto& now = acc[(size_t) (P + i)];
                double l = now.real() * scale, r = now.imag() * scale;
                if (fade)
                {
                    const double w = (double) (i + 1) / (double) P;
                    const auto& before = accOld[(size_t) (P + i)];
                    l = before.real() * scale + (l - before.real() * scale) * w;
                    r = before.imag() * scale + (r - before.imag() * scale) * w;
                }
                out[0][f][(size_t) i] = l;
                out[1][f][(size_t) i] = r;
            }
        }
        fdlPos = (fdlPos + 1) % K;
    }

    // sum over the partitions, then back to the time domain (overlap-save: the second half is valid)
    void convolve(const std::vector<std::complex<double>>& h, std::vector<std::complex<double>>& dst)
    {
        // as plain doubles (re, im pairs): the multiply-adds written out, see SimpleFft
        auto* d = reinterpret_cast<double*>(dst.data());
        std::fill(d, d + 2 * F, 0.0);
        for (int k = 0; k < K; ++k)
        {
            const int slot = (fdlPos - k + K) % K;
            const auto* xs = reinterpret_cast<const double*>(fdl[0].data() + slot * F);
            const auto* hs = reinterpret_cast<const double*>(h.data() + k * F);
            for (int b = 0; b < 2 * F; b += 2)
            {
                d[b] += xs[b] * hs[b] - xs[b + 1] * hs[b + 1];
                d[b + 1] += xs[b] * hs[b + 1] + xs[b + 1] * hs[b];
            }
        }
        fft.transform(dst.data(), true);
    }

    // Designs both low-passes into the spare kernel set and makes it the active one. Returns whether there were
    // filters before (so the caller crossfades from them).
    bool redesign(bool allowFade)
    {
        const bool had = designed;
        const int target = designed ? 1 - active : active;
        designKernel(want1, wantSlope1, kernel[target][0]);
        designKernel(want2, wantSlope2, kernel[target][1]);
        active = target;
        cur1 = want1; cur2 = want2; curSlope1 = wantSlope1; curSlope2 = wantSlope2;
        designed = true; sinceDesign = 0;
        return allowFade && had;
    }

    void designKernel(double fc, Slope s, std::vector<std::complex<double>>& dst)
    {
        // the zero-phase response on a fine grid -> impulse response, centred, windowed, with a gain of exactly 1 at DC
        const double n = (double) order(s);
        for (int b = 0; b < designN; ++b)
        {
            const double hz = (double) std::min(b, designN - b) * sr / designN;
            design[(size_t) b] = 1.0 / (1.0 + std::pow(hz / fc, n));
        }
        designFft.transform(design.data(), true);
        double sum = 0.0;
        for (int j = 0; j <= 2 * L; ++j)
        {
            const int t = ((j - L) % designN + designN) % designN;
            taps[(size_t) j] = design[(size_t) t].real() / designN * window[(size_t) j];
            sum += taps[(size_t) j];
        }
        for (auto& v : taps) v /= sum;
        // cut into partitions of P taps, each zero-padded to 2P and transformed
        for (int k = 0; k < K; ++k)
        {
            std::fill(work.begin(), work.end(), std::complex<double> {});
            for (int i = 0; i < P; ++i)
            {
                const int j = k * P + i;
                if (j <= 2 * L) work[(size_t) i] = taps[(size_t) j];
            }
            fft.transform(work.data(), false);
            std::copy(work.begin(), work.end(), dst.begin() + k * F);
        }
    }

    double sr = 48000.0;
    int L = 2048, P = 256, F = 512, K = 17, D = 2304, designN = 8192;
    SimpleFft fft, designFft;
    std::vector<double> prevIn[channels], curIn[channels], out[channels][2], delay[channels], taps, window;
    std::vector<std::complex<double>> fdl[channels], kernel[2][2], work, acc, accOld, design;
    int idx = 0, fdlPos = 0, delayPos = 0, active = 0, sinceDesign = 0;
    bool designed = false, three = true;
    double want1 = 200.0, want2 = 2500.0, cur1 = 200.0, cur2 = 2500.0;
    Slope wantSlope1 = Slope::dB24, wantSlope2 = Slope::dB24, curSlope1 = Slope::dB24, curSlope2 = Slope::dB24;
};
