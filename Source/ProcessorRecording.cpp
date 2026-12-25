// What the graph draws: per-slice recordings made on the audio thread, and the Multiband kick pictures.
#include "PluginProcessor.h"
#include "ProcessorDsp.h"

void FreeLfoProcessor::clearEffectPictures()
{
    for (size_t slot = 0; slot < 4; ++slot)
        for (size_t i = 0; i < (size_t) waveBins; ++i)
        {
            spectraShown[slot][i].store(0.f, std::memory_order_relaxed);
            ringLow[slot][i].store(1.f, std::memory_order_relaxed);
            ringHigh[slot][i].store(1.f, std::memory_order_relaxed);
        }
}

// Audio thread: folds one value per sample onto each curve's cycle, like the kick + output view. With `high`, each slice keeps
// the lowest and the highest; without, `low` keeps the highest (the strongest cut).
void FreeLfoProcessor::foldTrace(const std::vector<float>& trace, int n, std::array<std::array<std::atomic<float>, waveBins>, 4>& low,
                                 std::array<std::array<std::atomic<float>, waveBins>, 4>* high, int (&last)[4], bool multiband, bool three)
{
    for (int lane = 0; lane < (multiband ? 3 : 1); ++lane)
    {
        if (multiband && ! three && lane == 1) continue;
        const int slot = multiband ? lane + 1 : 0;
        for (int i = 0; i < n; ++i)
        {
            const int bin = mixBins[(size_t) lane][(size_t) i];
            const bool isNew = bin != last[slot];
            last[slot] = bin;
            const float v = trace[(size_t) i];
            auto& lo = low[(size_t) slot][(size_t) bin];
            if (high == nullptr)
            {
                if (isNew || v > lo.load(std::memory_order_relaxed)) lo.store(v, std::memory_order_relaxed);
                continue;
            }
            auto& hi = (*high)[(size_t) slot][(size_t) bin];
            if (isNew || v < lo.load(std::memory_order_relaxed)) lo.store(v, std::memory_order_relaxed);
            if (isNew || v > hi.load(std::memory_order_relaxed)) hi.store(v, std::memory_order_relaxed);
        }
    }
}

void FreeLfoProcessor::refreshBandKick(int onlyBand)
{
    if (onlyBand < 0)
    {
        for (int b = 0; b < 3; ++b) refreshBandKick(b);
        return;
    }
    if (onlyBand == 1 && value("mbBands") <= 0.5f) return;
    auto& done = kickDone[(size_t) onlyBand];
    const long long written = kickWritten.load(std::memory_order_acquire);
    if (written < done) done = 0;
    const double sr = getSampleRate() > 0.0 ? getSampleRate() : 48000.0;
    const auto v = [this](const char* id) { return (double) apvts.getRawParameterValue(id)->load(); };
    const bool three = v("mbBands") > 0.5, dyn = juce::roundToInt(v("mbEngine")) == 1;
    const double f1 = juce::jlimit(20.0, 0.45 * sr, three ? juce::jmin(1000.0, v("xLow")) : v("xLow"));
    const double f2 = juce::jlimit(f1 * 1.2, juce::jmax(f1 * 1.2, 0.45 * sr), v("xHigh"));
    const KickFilter key { sr, f1, f2, v("mbEngine"), v("mbBands"), v("slopeLow"), v("slopeHigh") };
    auto& previous = kickFilter[(size_t) onlyBand];
    if (previous != key)
    {
        previous = key;
        done = 0; // the recorded kick may be frozen while the splits move
        kickResponse[(size_t) onlyBand].clear();
    }
    if (written == done) return;
    // the filters ring for a while either side (longer the lower the split): that much is read before the first new sample, and
    // the newest stretch is done again next time, when what comes after it is known
    const long long margin = juce::jmin((long long) (juce::jlimit(0.03, 0.15, 6.0 / f1) * sr), (long long) kickRingSize / 8);
    const long long cycle = (long long) (bandCycleSeconds[(size_t) onlyBand].load(std::memory_order_relaxed) * sr);   // nothing older is drawn
    const long long oldest = juce::jmax(0ll, written - juce::jmin((long long) kickRingSize - margin, cycle + 2 * margin));
    const long long validFrom = juce::jmax(oldest, done - margin);
    const long long start = juce::jmax(juce::jmax(0ll, written - kickRingSize + 8192), validFrom - margin);
    done = written;

    size_t size = 1;
    while (size < (size_t) (written - start + margin)) size <<= 1;   // the padding keeps the two ends from wrapping into each other
    // Message thread only. Reuse the FFT storage across bands and frames.
    auto& spectrum = kickSpectrum;
    spectrum.assign(size, {});
    for (long long i = start; i < written; ++i)
        spectrum[(size_t) (i - start)] = (double) kickRing[(size_t) (i & (kickRingSize - 1))].load(std::memory_order_relaxed);
    // Past the newest sample the signal is carried on, turned round and faded out: cutting it off there would be a step, and the
    // upper bands would show a hit that never happened
    for (long long k = 1; k <= margin && written - 1 - k >= start; ++k)
    {
        const double fade = 0.5 + 0.5 * std::cos(juce::MathConstants<double>::pi * (double) k / (double) margin);
        const size_t last = (size_t) (written - 1 - start);
        spectrum[last + (size_t) k] = fade * (2.0 * spectrum[last].real() - spectrum[last - (size_t) k].real());
    }
    zerophase::fft(spectrum, false);

    const int b = onlyBand;
    auto& response = kickResponse[(size_t) b];
    if (response.size() != size / 2 + 1)
    {
        Splitter first, second;
        first.set(f1, sr, (Slope) juce::jlimit(0, numSlopes - 1, juce::roundToInt(key[5])));
        second.set(f2, sr, (Slope) juce::jlimit(0, numSlopes - 1, juce::roundToInt(key[6])));
        response.resize(size / 2 + 1);
        for (size_t k = 0; k < response.size(); ++k)
        {
            const double hz = (double) k * sr / (double) size;
            double gain;
            if (dyn) gain = DynamicEq::soloMagnitude(b, hz, f1, f2, three, sr);
            else if (b == 0) gain = first.lowMagnitude(hz, sr);
            else if (! three) gain = first.highMagnitude(hz, sr);
            else gain = first.highMagnitude(hz, sr) * (b == 1 ? second.lowMagnitude(hz, sr) : second.highMagnitude(hz, sr));
            response[k] = gain / (double) size;
        }
    }
    for (size_t k = 0; k < size; ++k)
        spectrum[k] *= response[juce::jmin(k, size - k)];
    zerophase::fft(spectrum, true);
    {
        for (size_t i = 0; i < (size_t) waveBins; ++i)
        {
            const long long from = kickFrom[(size_t) b][i].load(std::memory_order_relaxed), to = kickTo[(size_t) b][i].load(std::memory_order_relaxed);
            if (to <= from || from < validFrom || to > written) continue;
            float lo = 1e9f, hi = -1e9f;
            for (long long n = from; n < to; ++n)
            {
                const float y = (float) spectrum[(size_t) (n - start)].real();
                lo = juce::jmin(lo, y); hi = juce::jmax(hi, y);
            }
            bandScMin[(size_t) b][i].store(lo, std::memory_order_relaxed);
            bandScMax[(size_t) b][i].store(hi, std::memory_order_relaxed);
        }
    }
}

// The finished output plus the sidechain, sample by sample, for the "kick + output" view. Reads only; changes no audio.
void FreeLfoProcessor::foldCombined(const juce::AudioBuffer<float>& out, const float* const* scData, int scChannels, bool multiband, bool three)
{
    const int n = out.getNumSamples(), channels = out.getNumChannels();
    if (channels == 0) return;
    for (int lane = 0; lane < (multiband ? 3 : 1); ++lane)
    {
        if (multiband && ! three && lane == 1) continue;
        const int slot = multiband ? lane + 1 : 0;
        const auto& bins = mixBins[(size_t) lane];
        int last = mixLastBin[slot], count = mixCount[slot];
        for (int i = 0; i < n; ++i)
        {
            float output = 0.f, kick = 0.f;
            for (int ch = 0; ch < channels; ++ch) output += out.getReadPointer(ch)[i];
            for (int ch = 0; ch < scChannels; ++ch) kick += scData[ch][i];
            output /= (float) channels;
            kick /= (float) scChannels;
            if (! (std::fabs(output) < 1e9f)) output = 0.f;
            if (! (std::fabs(kick) < 1e9f)) kick = 0.f;
            const float both = output + kick;
            const int bin = bins[(size_t) i];
            auto& low = mixMin[(size_t) slot][(size_t) bin];
            auto& high = mixMax[(size_t) slot][(size_t) bin];
            const bool isNew = bin != last;
            last = bin;
            count = isNew ? 1 : count + 1;
            const float share = 1.f / (float) count;   // a running mean over the slice's samples
            auto average = [bin, share, isNew](auto& list, float value) {
                auto& at = list[(size_t) bin];
                const float before = isNew ? 0.f : at.load(std::memory_order_relaxed);
                at.store(before + (value - before) * share, std::memory_order_relaxed);
            };
            average(mixOutPower[(size_t) slot], output * output);
            average(mixKickPower[(size_t) slot], kick * kick);
            average(mixSumPower[(size_t) slot], both * both);
            trackRange(low, high, both, isNew);
        }
        mixLastBin[slot] = last;
        mixCount[slot] = count;
    }
}
