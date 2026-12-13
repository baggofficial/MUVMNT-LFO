#pragma once
// Pure C++ (no JUCE). Filters a finished stretch of signal by a magnitude response alone: no delay and no phase shift, which is
// only possible because the whole stretch is there. Used for the pictures of the sidechain kick's bands, never for the audio.
#include <cmath>
#include <complex>
#include <vector>

namespace zerophase
{
    // In-place radix-2 FFT; size must be a power of two. inverse = true does not divide by the size. The products are spelled
    // out (std::complex's multiply checks every result for infinities) and the turns are worked out once per size: this runs
    // while the window is drawing.
    inline void fft(std::vector<std::complex<double>>& a, bool inverse)
    {
        const size_t n = a.size();
        static thread_local std::vector<std::complex<double>> turns;   // e^(-2 pi i k / turns.size() / 2)
        if (turns.size() < n / 2)
        {
            turns.resize(n / 2);
            for (size_t k = 0; k < n / 2; ++k) turns[k] = std::polar(1.0, -2.0 * 3.14159265358979323846 * (double) k / (double) n);
        }
        for (size_t i = 1, j = 0; i < n; ++i)
        {
            size_t bit = n >> 1;
            for (; j & bit; bit >>= 1) j ^= bit;
            j ^= bit;
            if (i < j) std::swap(a[i], a[j]);
        }
        const double sign = inverse ? -1.0 : 1.0;
        for (size_t len = 2; len <= n; len <<= 1)
        {
            const size_t half = len / 2, stride = turns.size() * 2 / len;
            for (size_t i = 0; i < n; i += len)
                for (size_t k = 0; k < half; ++k)
                {
                    const double wr = turns[k * stride].real(), wi = sign * turns[k * stride].imag();
                    auto &u = a[i + k], &v = a[i + k + half];
                    const double vr = v.real() * wr - v.imag() * wi, vi = v.real() * wi + v.imag() * wr;
                    v = { u.real() - vr, u.imag() - vi };
                    u = { u.real() + vr, u.imag() + vi };
                }
        }
    }

    // `spectrum` is the FFT of the signal (zero-padded); gain(hz) is the response wanted. Returns the filtered signal
    // in the real part of `out`.
    template <typename Gain>
    void apply(const std::vector<std::complex<double>>& spectrum, double sampleRate, Gain gain, std::vector<std::complex<double>>& out)
    {
        const size_t n = spectrum.size();
        out = spectrum;
        for (size_t k = 0; k <= n / 2; ++k)
        {
            const double g = gain((double) k * sampleRate / (double) n) / (double) n;
            out[k] *= g;
            if (k > 0 && k < n / 2) out[n - k] *= g;
        }
        fft(out, true);
    }
}
