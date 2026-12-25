// Delay lines, the Align delay, Auto align and Adaptive.
#include "PluginProcessor.h"
#include "ProcessorDsp.h"

void FreeLfoProcessor::DelayLine::push(const float* const* in, int channels, int n, float* const* out, int delay)
{
    const int length = (int) data[0].size();
    if (delay < 0 || delay > length) delay = length;
    int p = pos;
    for (int i = 0; i < n; ++i)
    {
        int r = p - delay;
        if (r < 0) r += length;
        for (int ch = 0; ch < channels; ++ch)
        {
            auto& d = data[ch];
            const float x = in[ch][i];
            out[ch][i] = delay == 0 ? x : delay <= valid ? d[(size_t) r] : 0.f;
            d[(size_t) p] = x;
        }
        if (valid < length) ++valid;
        if (++p == length) p = 0;
    }
    pos = p;
}

void FreeLfoProcessor::AlignDelay::process(float* const* io, int channels, int n, float target)
{
    const int length = (int) data[0].size();
    target = juce::jlimit(0.f, (float) (length - 4), target);
    const float slew = 0.02f;   // samples of change per sample: a turn of the knob glides instead of jumping
    int p = pos;
    // one tap of the line: d samples back (the sample written this step is 0 back), with a fraction for the glide
    auto tap = [&](int ch, float d) {
        if (d <= 0.f) return data[ch][(size_t) p];
        const int whole = (int) d;
        const float frac = d - (float) whole;
        int r0 = p - whole; if (r0 < 0) r0 += length;
        const float a = data[ch][(size_t) r0];
        if (frac == 0.f) return a;
        int r1 = r0 - 1; if (r1 < 0) r1 += length;
        return a + (data[ch][(size_t) r1] - a) * frac;
    };
    for (int i = 0; i < n; ++i)
    {
        for (int ch = 0; ch < channels; ++ch) data[ch][(size_t) p] = io[ch][i];
        if (cur != target) cur = cur < target ? juce::jmin(target, cur + slew) : juce::jmax(target, cur - slew);
        if (cur > 0.f || sign != 1.f || fadeLeft > 0)
        {
            const float t = fadeLeft > 0 ? 1.f - (float) fadeLeft / (float) fadeLen : 1.f;
            for (int ch = 0; ch < channels; ++ch)
            {
                const float now = tap(ch, cur) * sign;
                io[ch][i] = fadeLeft > 0 ? tap(ch, oldDelay) * oldSign * (1.f - t) + now * t : now;
            }
            if (fadeLeft > 0) --fadeLeft;
        }
        if (++p == length) p = 0;
    }
    pos = p;
}

void FreeLfoProcessor::alignStart()
{
    capPos.store(0, std::memory_order_relaxed);
    capState.store(alignListening, std::memory_order_release);
}

autoalign::Result FreeLfoProcessor::alignFinish()
{
    autoalign::Result r;
    if (capState.load(std::memory_order_acquire) != alignReady) return r;
    r = autoalign::analyse(capKick.data(), capSound.data(), (int) capSound.size(), getSampleRate());
    capState.store(alignIdle, std::memory_order_release);
    if (! r.valid) return r;
    params::set(apvts.getParameter("alignMs"), r.delayMs);
    const bool nowReversed = isOn("polarity");   // the recording already had it applied
    params::set(apvts.getParameter("polarity"), (nowReversed != r.invert) ? 1.f : 0.f);
    return r;
}

// Adaptive: runs on the input, ahead of every delay. Finds each kick, waits until 180 ms of what follows it has arrived, measures the
// delay and polarity that suit it, and schedules them for the moment the kick comes out (200 ms after it went in).
void FreeLfoProcessor::adaptFeed(const juce::AudioBuffer<float>& main, const float* const* sc, int scChannels, int n)
{
    const int ring = (int) adaptRingSound.size(), channels = main.getNumChannels(), window = (int) std::ceil(adaptWindow * getSampleRate());
    if (ring == 0 || channels == 0) return;
    long long adaptWritten = streamPos;
    adaptDet.setThresholdDb(readParam(pTrigThresh, -24.f));
    adaptDet.setHoldMs(readParam(pTrigHold, 60.f));
    adaptDet.setFullBand(readParam(pTrigFull, 0.f) > 0.5f);
    for (int i = 0; i < n; ++i)
    {
        float x = 0.f, k = 0.f;
        for (int ch = 0; ch < channels; ++ch) x += main.getReadPointer(ch)[i];
        for (int c = 0; c < scChannels; ++c) k += sc[c][i];
        x /= (float) channels;
        if (scChannels > 0) k /= (float) scChannels;
        const double cleanX = std::fabs(x) < 1e9f ? (double) x : 0.0, cleanK = std::fabs(k) < 1e9f ? (double) k : 0.0;
        adaptLow[0] += adaptLowA * (cleanX - adaptLow[0]);
        adaptLow[1] += adaptLowA * (adaptLow[0] - adaptLow[1]);
        adaptLow[2] += adaptLowA * (cleanK - adaptLow[2]);
        adaptLow[3] += adaptLowA * (adaptLow[2] - adaptLow[3]);
        if (adaptWritten % adaptStep == 0)
        {
            const size_t at = (size_t) ((adaptWritten / adaptStep) % ring);
            adaptRingSound[at] = (float) adaptLow[1];
            adaptRingKick[at] = (float) adaptLow[3];
        }
        if (scChannels > 0 && adaptDet.process(k) && adaptQueueCount < 4) adaptQueue[adaptQueueCount++] = adaptWritten;
        ++adaptWritten;
    }
    while (adaptQueueCount > 0 && adaptWritten - adaptQueue[0] >= window)
    {
        const long long hit = adaptQueue[0];
        for (int j = 1; j < adaptQueueCount; ++j) adaptQueue[j - 1] = adaptQueue[j];
        --adaptQueueCount;
        if (adaptWritten - hit >= (long long) (ring - 8) * adaptStep) continue;   // too old: the ring has moved on
        const long long first = (hit + adaptStep - 1) / adaptStep;
        const int count = window / adaptStep;
        adaptWs.k.resize((size_t) count);
        adaptWs.x.resize((size_t) count);
        for (int j = 0; j < count; ++j)
        {
            const size_t at = (size_t) ((first + j) % ring);
            adaptWs.x[(size_t) j] = adaptRingSound[at];
            adaptWs.k[(size_t) j] = adaptRingKick[at];
        }
        const auto r = autoalign::compare(adaptWs, getSampleRate() / adaptStep);
        if (! r.valid || adaptPendingCount >= 4) continue;
        // it comes out of the delay adaptSamples() after it went in; if the block was long and that has passed, at once
        const long long due = hit + (long long) juce::roundToInt(adaptLookahead * getSampleRate());
        adaptPending[adaptPendingCount++] = { due, (float) juce::roundToInt(r.delayMs * 0.001 * getSampleRate()), r.invert };
    }
}

// While Auto align listens: keeps the sound (after the IN trim, before any delay) and the kick side by side
void FreeLfoProcessor::recordForAlign(const juce::AudioBuffer<float>& main, const float* const* scData, int scChannels)
{
    const int numChannels = main.getNumChannels(), numSamples = main.getNumSamples();
    if (scChannels == 0 || numChannels == 0 || capState.load(std::memory_order_acquire) != alignListening) return;
    int at = capPos.load(std::memory_order_relaxed);
    const int len = (int) capSound.size();
    for (int i = 0; i < numSamples && at < len; ++i, ++at)
    {
        float x = 0.f, k = 0.f;
        for (int ch = 0; ch < numChannels; ++ch) x += main.getReadPointer(ch)[i];
        for (int c = 0; c < scChannels; ++c) k += scData[c][i];
        capSound[(size_t) at] = x / (float) numChannels;
        capKick[(size_t) at] = k / (float) scChannels;
    }
    capPos.store(at, std::memory_order_relaxed);
    if (at >= len) capState.store(alignReady, std::memory_order_release);
}
