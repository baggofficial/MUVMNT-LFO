#pragma once
// Pure C++ (no JUCE). Filters a finished stretch of signal by a magnitude response alone: no delay and no phase shift, which is
// only possible because the whole stretch is there. Used for the pictures of the sidechain kick's bands, never for the audio.
#include <cmath>
#include <complex>
#include <vector>

namespace zerophase
{
    // in-place radix-2 FFT; size must be a power of two. inverse = true does not divide by the size
    inline void fft(std::vector<std::complex<double>>& a, bool inverse)
    {
        const size_t n = a.size();
        for (size_t i = 1, j = 0; i < n; ++i)
        {
            size_t bit = n >> 1;
            for (; j & bit; bit >>= 1) j ^= bit;
            j ^= bit;
            if (i < j) std::swap(a[i], a[j]);
        }
        for (size_t len = 2; len <= n; len <<= 1)
        {
            const std::complex<double> step = std::polar(1.0, (inverse ? 2.0 : -2.0) * 3.14159265358979323846 / (double) len);
            for (size_t i = 0; i < n; i += len)
            {
                std::complex<double> w(1.0, 0.0);
                for (size_t k = 0; k < len / 2; ++k, w *= step)
                {
                    const auto u = a[i + k], v = a[i + k + len / 2] * w;
                    a[i + k] = u + v;
                    a[i + k + len / 2] = u - v;
                }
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
