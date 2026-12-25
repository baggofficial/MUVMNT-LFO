#pragma once
#include <juce_core/juce_core.h>
#include <atomic>
#include <cmath>

// Small helpers shared by the processor's source files.
// Every number the audio code takes from a setting goes through this. A NaN or infinity (typed text, damaged project
// data, a misbehaving host) would otherwise stick in the smoothers for good, or turn the LFO phase into a table index
// far outside the table and crash the whole DAW.
inline float readParam(const std::atomic<float>* p, float fallback) noexcept
{
    const float v = p->load(std::memory_order_relaxed);
    return std::isfinite(v) ? v : fallback;
}

// Widens a display slice's lowest / highest value with v; the first sample of a slice starts it afresh.
inline void trackRange(std::atomic<float>& low, std::atomic<float>& high, float v, bool isNew)
{
    if (isNew || v < low.load(std::memory_order_relaxed)) low.store(v, std::memory_order_relaxed);
    if (isNew || v > high.load(std::memory_order_relaxed)) high.store(v, std::memory_order_relaxed);
}

// One-pole smoothing step that always arrives exactly: a plain one-pole stalls a few ulps short of its target
// (the increment rounds to nothing), which would leave a "100%" gain at 0.999993 and break the perfect null
inline float smoothStep(float y, float target, float c)
{
    const float next = c * y + (1.f - c) * target;
    return (next == y || std::fabs(next - target) < 1e-7f) ? target : next;
}
