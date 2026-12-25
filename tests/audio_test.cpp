// Offline audio tests for MUVMNT LFO: a fake DAW (130 bpm) renders audio through the real processor and checks it.
//
//   Build:  cmake -B build -DFREELFO_BENCH=ON && cmake --build build --target LfoAudioTest
//   Run:    build/LfoAudioTest_artefacts/Release/LfoAudioTest           (exit code 0 = everything passed)
//
// Covered: bit-exact null at 100%, true silence at 0%, block-size independence, clicks on parameter changes,
// filter stability, NaN/Inf and extreme-setting robustness, tempo accuracy at 130 bpm, the sidechain bus, no
// allocations on the audio thread, thread safety while the curve is edited, state save/load, and CPU in worst cases.
#include "../Source/PluginProcessor.h"
#include "../Source/Spectrum.h"
#include "fake_host.h"
#include "../Source/Overlap.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <limits>
#include <new>
#include <random>
#include <string>
#include <thread>
#include <vector>

// ---------------------------------------------------------------------------------------------
// Count heap allocations while a flag is set (real-time safety: the audio thread must never allocate)
// ---------------------------------------------------------------------------------------------
static std::atomic<long> g_allocs { 0 };
static std::atomic<bool> g_countAllocs { false };
static std::atomic<long> g_otherThreadAllocs { 0 };     // allocations by other threads while counting (JUCE / OS helper threads)
static thread_local bool t_isAudioThread = false;       // only the thread that runs processBlock counts: that is the real-time rule

void* operator new(std::size_t n)
{
    if (g_countAllocs.load(std::memory_order_relaxed))
        (t_isAudioThread ? g_allocs : g_otherThreadAllocs).fetch_add(1, std::memory_order_relaxed);
    if (void* p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
void* operator new[](std::size_t n) { return operator new(n); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

// Shared CI machines are noisy: timing-based limits are loosened there (GitHub sets CI=true); correctness checks never are
static const bool kLenientTiming = std::getenv("CI") != nullptr;

// ---------------------------------------------------------------------------------------------
// Tiny test framework
// ---------------------------------------------------------------------------------------------
static int g_pass = 0, g_fail = 0;

static std::string fmt(const char* f, ...)
{
    char buf[512];
    va_list a; va_start(a, f); std::vsnprintf(buf, sizeof buf, f, a); va_end(a);
    return buf;
}

static void check(bool ok, const std::string& name, const std::string& detail = {})
{
    std::printf("  [%s] %s%s%s\n", ok ? "ok" : "FAIL", name.c_str(), detail.empty() ? "" : "  - ", detail.c_str());
    ok ? ++g_pass : ++g_fail;
}

static void section(const char* title) { std::printf("\n%s\n", title); }

// ---------------------------------------------------------------------------------------------
// Signals and measurements
// ---------------------------------------------------------------------------------------------
using Sig = std::vector<float>;
using Stereo = std::array<Sig, 2>;

static Stereo noise(size_t n, unsigned seed, float amp = 0.5f)
{
    std::mt19937 rng(seed);
    std::uniform_real_distribution<float> d(-amp, amp);
    Stereo s { Sig(n), Sig(n) };
    for (size_t i = 0; i < n; ++i) { s[0][i] = d(rng); s[1][i] = d(rng); }
    return s;
}

static Stereo sine(size_t n, double hz, double sr, float amp = 0.5f)
{
    Stereo s { Sig(n), Sig(n) };
    for (size_t i = 0; i < n; ++i) s[0][i] = s[1][i] = amp * (float) std::sin(2.0 * 3.14159265358979323846 * hz * (double) i / sr);
    return s;
}

static Stereo dc(size_t n, float v) { return { Sig(n, v), Sig(n, v) }; }

// A missing range or a NaN must never look like a perfect null (or a real signal difference).
static float peakMagnitude(const Sig& a, const Sig* reference, size_t from)
{
    if (from >= a.size() || (reference && reference->size() != a.size()))
    {
        check(false, "audio comparison needs a nonempty range and matching lengths");
        return std::numeric_limits<float>::quiet_NaN();
    }
    float peak = 0.f;
    for (size_t i = from; i < a.size(); ++i)
    {
        const float v = reference ? a[i] - (*reference)[i] : a[i];
        if (! std::isfinite(v))
        {
            check(false, fmt("non-finite sample in audio comparison at %zu", i));
            return std::numeric_limits<float>::quiet_NaN();
        }
        peak = std::max(peak, std::fabs(v));
    }
    return peak;
}

static float maxAbs(const Sig& a, size_t from = 0) { return peakMagnitude(a, nullptr, from); }
static float maxDiff(const Sig& a, const Sig& b, size_t from = 0) { return peakMagnitude(a, &b, from); }

static double rms(const Sig& a, size_t from = 0)
{
    double acc = 0.0;
    for (size_t i = from; i < a.size(); ++i) acc += (double) a[i] * a[i];
    return std::sqrt(acc / (double) std::max<size_t>(1, a.size() - from));
}

static bool allFinite(const Sig& a, size_t from = 0)
{
    for (size_t i = from; i < a.size(); ++i) if (!std::isfinite(a[i])) return false;
    return true;
}

static float maxStep(const Sig& a, size_t from, size_t to) // biggest jump between neighbouring samples
{
    float m = 0.f;
    for (size_t i = std::max<size_t>(from, 1); i < std::min(to, a.size()); ++i) m = std::max(m, std::fabs(a[i] - a[i - 1]));
    return m;
}

static float maxSecondDiff(const Sig& a, size_t from, size_t to) // a click shows up as a spike in the second difference
{
    float m = 0.f;
    for (size_t i = std::max<size_t>(from, 2); i < std::min(to, a.size()); ++i) m = std::max(m, std::fabs(a[i] - 2.f * a[i - 1] + a[i - 2]));
    return m;
}

static double db(double x) { return 20.0 * std::log10(std::max(1e-12, x)); }

// ---------------------------------------------------------------------------------------------
// The rig: the real processor + a fake DAW transport
// ---------------------------------------------------------------------------------------------
struct Rig
{
    // On the heap, as a DAW has it: the plugin object is a few hundred KB, and some tests hold several at once, which is
    // more than the 1 MB of stack a Windows program gets
    std::unique_ptr<FreeLfoProcessor> owned;
    FreeLfoProcessor& p = *owned;
    FakeHost host;
    double sr;

    explicit Rig(double sampleRate = 48000.0, int maxBlock = 512, bool live = false)
        : owned(std::make_unique<FreeLfoProcessor>(live, false)), sr(sampleRate)
    {
        p.setPlayHead(&host);
        p.setRateAndBufferSizeDetails(sr, maxBlock);
        p.prepareToPlay(sr, maxBlock);
    }

    void param(const char* id, float plain)
    {
        auto* prm = p.apvts.getParameter(id);
        prm->setValueNotifyingHost(prm->convertTo0to1(plain));
    }

    void allCurves(const Envelope& e) { for (int s = 0; s < FreeLfoProcessor::numSlots; ++s) p.setEnvelope(e, s); }

    // Process `in` in blocks of the given sizes (cycled). hook(blockIndex) runs before each block (change a parameter,
    // move the transport, ...); midiHook may add MIDI to the block.
    Stereo render(const Stereo& in, const std::vector<int>& sizes, const std::function<void(int)>& hook = {},
                  const std::function<void(juce::MidiBuffer&, int)>& midiHook = {})
    {
        const size_t n = in[0].size();
        Stereo out { Sig(n), Sig(n) };
        size_t pos = 0;
        int blockIndex = 0;
        juce::MidiBuffer midi;
        while (pos < n)
        {
            const int size = (int) std::min<size_t>((size_t) sizes[(size_t) blockIndex % sizes.size()], n - pos);
            if (hook) hook(blockIndex);
            midi.clear();
            if (midiHook) midiHook(midi, blockIndex);
            juce::AudioBuffer<float> buf(2, size);
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < size; ++i) buf.setSample(ch, i, in[(size_t) ch][pos + (size_t) i]);
            p.processBlock(buf, midi);
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < size; ++i) out[(size_t) ch][pos + (size_t) i] = buf.getSample(ch, i);
            pos += (size_t) size;
            if (host.playing) host.ppq += (double) size * host.bpm / 60.0 / sr;
            ++blockIndex;
        }
        return out;
    }

    Stereo render(const Stereo& in, int blockSize = 512, const std::function<void(int)>& hook = {})
    {
        return render(in, std::vector<int> { blockSize }, hook);
    }
};

static Envelope flatCurve(float y) { Envelope e; e.points = { { 0.f, y }, { 1.f, y } }; return e; }

// A gentle triangle LFO (0.5 -> 1 -> 0.5 -> 0 -> 0.5): no sharp edges of its own, so any click is caused by what a test does
static Envelope triangleCurve()
{
    Envelope e;
    e.points = { { 0.f, 0.5f }, { 0.25f, 1.f }, { 0.5f, 0.5f }, { 0.75f, 0.f }, { 1.f, 0.5f } };
    return e;
}

// ---------------------------------------------------------------------------------------------
// 1. Null tests
// ---------------------------------------------------------------------------------------------
static void testNull()
{
    section("1. Null tests: with the effect neutral, output == input bit for bit");
    const auto in = noise(48000 * 2, 1);

    for (bool syncMode : { true, false })
        for (float smooth : { 0.f, 50.f })
        {
            Rig r; r.param("mode", syncMode ? 0.f : 1.f); r.param("smooth", smooth);
            r.allCurves(flatCurve(1.f)); r.param("depth", 1.f);
            const auto out = r.render(in);
            check(maxDiff(out[0], in[0]) == 0.f && maxDiff(out[1], in[1]) == 0.f,
                  fmt("curve flat at 100%%, %s, smooth %.0f ms", syncMode ? "Sync" : "Hz", smooth));
        }
    {
        Rig r; r.param("depth", 0.f);   // the default curve, depth 0
        const auto out = r.render(in);
        check(maxDiff(out[0], in[0]) == 0.f && maxDiff(out[1], in[1]) == 0.f, "depth 0 on the default curve");
    }
    for (float smooth : { 0.f, 5.f, 50.f })
    {
        // After automation settles the gain must land on exactly 1, not 0.9999999
        Rig r; r.param("smooth", smooth); r.param("depth", 0.7f);
        r.render(noise(48000, 2));
        r.param("depth", 0.f);
        const auto in2 = noise(48000 * 3, 3);
        const auto out = r.render(in2);
        check(maxDiff(out[0], in2[0], 48000 * 2) == 0.f && maxDiff(out[1], in2[1], 48000 * 2) == 0.f,
              fmt("depth 0.7 -> 0 (smooth %.0f ms): exact null once settled", smooth));
    }
    {
        // Solo a band and un-solo it again: afterwards the sound is exactly what it would have been without ever soloing
        const auto in3 = noise(48000 * 2, 5);
        Rig a; a.param("mb", 1.f); a.allCurves(flatCurve(1.f));
        Rig b; b.param("mb", 1.f); b.allCurves(flatCurve(1.f));
        const auto ref = a.render(in3);
        const auto out = b.render(in3, 256, [&](int blk) { if (blk == 40) b.param("soloH", 1.f); if (blk == 90) b.param("soloH", 0.f); });
        check(maxDiff(out[0], ref[0], 48000) == 0.f && maxDiff(out[1], ref[1], 48000) == 0.f, "multiband: solo then un-solo returns to the exact original sound");
    }
}

// ---------------------------------------------------------------------------------------------
// 2. Silence
// ---------------------------------------------------------------------------------------------
static void testSilence()
{
    section("2. Silence at 0%: a curve at zero gives exactly no sound");
    const auto in = noise(48000 * 2, 4, 1.0f);
    for (float smooth : { 0.f, 50.f })
    {
        Rig r; r.param("smooth", smooth); r.allCurves(flatCurve(0.f)); r.param("depth", 1.f);
        const auto out = r.render(in);
        check(maxAbs(out[0], 48000) == 0.f && maxAbs(out[1], 48000) == 0.f, fmt("single band, curve at 0, smooth %.0f ms: exact silence once settled", smooth));
    }
    {
        Rig r; r.param("mb", 1.f); r.allCurves(flatCurve(0.f));
        const auto out = r.render(in);
        check(maxAbs(out[0]) == 0.f && maxAbs(out[1]) == 0.f, "multiband, all three curves at 0: exact silence");
    }
    {
        Rig r; r.param("mb", 1.f); r.allCurves(flatCurve(0.f)); r.param("depthL", 0.f); r.param("depthM", 0.f); r.param("depthH", 0.f);
        const auto out = r.render(in);
        check(maxAbs(out[0], 20000) > 0.1f, "multiband, curves at 0 but depth 0: the sound is NOT muted (depth wins)");
    }
    {
        Rig r;   // default curve at 100% depth: the floor of the pump is true silence
        const auto out = r.render(dc(48000 * 4, 1.f));
        size_t zeros = 0;
        for (float v : out[0]) if (v == 0.f) ++zeros;
        const double share = 100.0 * (double) zeros / (double) out[0].size();
        check(share > 8.0, "default pump at 100% depth: floor is exactly 0", fmt("%.1f%% of samples are exactly 0", share));
    }
}

// ---------------------------------------------------------------------------------------------
// 3. Multiband transparency (the crossover must not colour the sound)
// ---------------------------------------------------------------------------------------------
static void testMultibandTransparent()
{
    section("3. Multiband with flat curves: bands add back to the input's spectrum");
    const auto in = noise(48000 * 2, 7);
    const char* names[6] = { "6", "12", "24", "48", "72", "96" };
    for (int slope = 0; slope < 6; ++slope)
        for (bool three : { true, false })
        {
            Rig r; r.param("mb", 1.f); r.allCurves(flatCurve(1.f));
            r.param("slopeLow", (float) slope); r.param("slopeHigh", (float) slope); r.param("mbBands", three ? 1.f : 0.f);
            const auto out = r.render(in);

            Crossover ref; ref.prepare(48000.0); ref.setSlopes((Slope) slope, (Slope) slope); ref.setFrequencies(200.0, 2500.0);
            Stereo expect { Sig(in[0].size()), Sig(in[0].size()) };
            for (size_t i = 0; i < in[0].size(); ++i)
                for (int ch = 0; ch < 2; ++ch)
                {
                    double b[3];
                    if (three) ref.process3(ch, in[(size_t) ch][i], b); else ref.process2(ch, in[(size_t) ch][i], b);
                    expect[(size_t) ch][i] = (float) (b[0] + b[1] + b[2]);
                }
            const float diff = std::max(maxDiff(out[0], expect[0]), maxDiff(out[1], expect[1]));
            const double level = db(rms(out[0], 24000) / rms(in[0], 24000));
            check(diff < 2e-6f && std::fabs(level) < 0.05,
                  fmt("%s dB/oct, %d bands", names[slope], three ? 3 : 2),
                  fmt("matches the reference crossover to %.0f dB, overall level %+.3f dB", db(diff), level));
        }
}

// Per-knob links: with a link on, every band follows the mid band's value (the low band's in 2-band mode)
static void testKnobLinks()
{
    section("3b. Linked depth / smooth / offset: every band follows one band");
    const auto in = noise(48000, 11);
    for (bool three : { true, false })
    {
        const char* src = three ? "M" : "L";
        auto diffFromAll = [&](const char* link, const char* base, float a, float b, float c, bool linked) {
            Rig r1; r1.param("mb", 1.f); r1.param("mbBands", three ? 1.f : 0.f);
            r1.param(link, linked ? 1.f : 0.f);
            r1.param((std::string(base) + "L").c_str(), a); r1.param((std::string(base) + "M").c_str(), b); r1.param((std::string(base) + "H").c_str(), c);
            const float follow = std::string(src) == "M" ? b : a;
            Rig r2; r2.param("mb", 1.f); r2.param("mbBands", three ? 1.f : 0.f);
            for (const char* sfx : { "L", "M", "H" }) r2.param((std::string(base) + sfx).c_str(), follow);
            const auto o1 = r1.render(in), o2 = r2.render(in);
            return std::max(maxDiff(o1[0], o2[0]), maxDiff(o1[1], o2[1]));
        };
        for (auto [link, base, a, b, c] : { std::tuple<const char*, const char*, float, float, float> { "linkDepth", "depth", 0.2f, 0.8f, 0.5f },
                                            { "linkSmooth", "smooth", 4.f, 1.f, 9.f }, { "linkOffset", "offset", 0.3f, 0.1f, 0.6f } })
        {
            const float on = diffFromAll(link, base, a, b, c, true), off = diffFromAll(link, base, a, b, c, false);
            check(on < 1e-6f && off > 1e-3f, fmt("%s, %d bands", link, three ? 3 : 2),
                  fmt("linked matches 'all bands = source' (diff %.1e), unlinked differs (%.1e)", on, off));
        }
    }
}

// ---------------------------------------------------------------------------------------------
// Peak meters: the input meter reads the input peak, the output meter never reads more than it (the plugin only ducks).
// ---------------------------------------------------------------------------------------------
static void testMeters()
{
    section("3c. Peak meters");
    Rig r; r.p.editorOpen.store(true);
    Stereo in { Sig(4800), Sig(4800) };
    for (size_t i = 0; i < in[0].size(); ++i) in[0][i] = in[1][i] = 0.5f * (float) std::sin(0.05 * (double) i);
    r.render(in, { 480 });
    const float mi = r.p.meterIn.load(), mo = r.p.meterOut.load();
    check(mi > 0.45f && mi < 0.52f, "input meter reads the input peak", fmt("%.3f (input peak 0.5)", mi));
    check(mo <= mi + 1e-4f && mo > 0.f, "output meter reads at most the input peak", fmt("%.3f", mo));
    {   // and not just at the end: after every block, with levels jumping around and the meters falling in between
        Rig q; q.p.editorOpen.store(true);
        std::mt19937 rng(71);
        std::uniform_real_distribution<float> u(0.f, 1.f);
        double worst = -1.0;
        for (int block = 0; block < 2000; ++block)
        {
            const size_t n = 1 + (size_t) (u(rng) * 700.f);
            q.render(noise(n, 1000u + (unsigned) block, u(rng) < 0.2f ? 0.9f : 0.9f * u(rng) * u(rng)), { (int) n });
            worst = std::max(worst, (double) q.p.meterOut.load() - (double) q.p.meterIn.load());
        }
        check(worst <= 1e-6, "single band: OUT is never above IN, after any of 2000 blocks", fmt("largest OUT minus IN %.6f", worst));
    }
    {   // peaks above 0 dBFS are counted, even a single sample
        Rig q; q.p.editorOpen.store(true); q.allCurves(flatCurve(1.f));
        auto overs = [&] { return std::pair<unsigned, unsigned> { q.p.oversIn.load(), q.p.oversOut.load() }; };
        q.render(dc(4800, 1.f), { 480 });
        check(overs() == std::pair<unsigned, unsigned> { 0u, 0u }, "exactly 0 dBFS does not count as over");
        auto spike = dc(4800, 0.2f); spike[1][1000] = -1.05f;
        const auto out = q.render(spike, { 480 });
        check(overs() == std::pair<unsigned, unsigned> { 1u, 1u } && std::fabs(out[1][1000]) > 1.f, "one sample over 0 dBFS counts on IN and OUT",
              fmt("IN %u, OUT %u", q.p.oversIn.load(), q.p.oversOut.load()));
        q.param("outGain", 6.f); q.render(dc(4800, 0.9f), { 480 });
        check(q.p.oversIn.load() == 1u && q.p.oversOut.load() > 1u, "a boost by the OUT knob counts on OUT only");
        Rig c; c.p.editorOpen.store(true); c.param("mb", 1.f); c.param("clip", 2.f); c.param("outGain", 12.f); c.allCurves(flatCurve(1.f));
        c.render(noise(48000, 91, 0.9f), { 480 });
        check(c.p.oversOut.load() == 0u, "with the Hard clipper the output is never over");
    }
}

// ---------------------------------------------------------------------------------------------
// The spectrum analyser: a sine lands in the right bin at the right level.
// ---------------------------------------------------------------------------------------------
static void testSpectrum()
{
    section("3c2. Spectrum analyser");
    spectrum::Analyser a;
    std::vector<float> sig((size_t) spectrum::fftSize), db;
    const int bin = 100;
    for (int i = 0; i < spectrum::fftSize; ++i)
        sig[(size_t) i] = 0.5f * (float) std::sin(6.283185307179586 * (double) bin * (double) i / (double) spectrum::fftSize);
    a.magnitudesDb(sig.data(), db);
    size_t peak = 0;
    for (size_t k = 1; k < db.size(); ++k) if (db[k] > db[peak]) peak = k;
    check(peak == (size_t) bin, "a sine lands in the right bin", fmt("bin %zu (expected %d)", peak, bin));
    check(std::abs(db[peak] - (-6.02f)) < 0.6f, "a 0.5 sine reads about -6 dB", fmt("%.2f dB", db[peak]));
    check(db[(size_t) bin + 40] < db[peak] - 60.f, "far from the sine it is quiet", fmt("%.1f dB below", db[peak] - db[(size_t) bin + 40]));
}

// ---------------------------------------------------------------------------------------------
// Bypass: bit-exact pass-through once the 10 ms crossfade is done, no jump while it fades, and back again.
// ---------------------------------------------------------------------------------------------
static void testBypass()
{
    section("3d. Bypass");
    for (bool multiband : { false, true })
    {
        Rig r; r.param("mb", multiband ? 1.f : 0.f);
        const auto in = noise(48000, 21);
        const auto warm = r.render(in);   // processed: not equal to the input
        (void) warm;
        r.param("bypass", 1.f);
        const auto byp = r.render(in);
        // the first 10 ms are the crossfade; after that the output is the input, bit for bit
        const size_t from = 1000;
        float diff = 0.f;
        for (size_t i = from; i < in[0].size(); ++i) diff = std::max(diff, std::abs(byp[0][i] - in[0][i]));
        check(diff == 0.f, multiband ? "multiband: bypassed output equals the input exactly" : "single band: bypassed output equals the input exactly", fmt("max diff %.1e", diff));
        {   // no jump while fading: a steady 0.5 signal, so any step in the output comes from the crossfade itself
            Rig d; d.param("mb", multiband ? 1.f : 0.f);
            Stereo dc { Sig(4800, 0.5f), Sig(4800, 0.5f) };
            d.render(dc);
            d.param("bypass", 1.f);
            const auto o = d.render(dc);
            float step = 0.f;
            for (size_t i = 1; i < 1500; ++i) step = std::max(step, std::abs(o[0][i] - o[0][i - 1]));
            check(step < 0.02f, "the crossfade has no jump", fmt("largest step %.4f (signal 0.5)", step));
        }
        r.param("bypass", 0.f);
        const auto back = r.render(in);
        float movement = 0.f;
        for (size_t i = 0; i < 48000; i += 997) movement = std::max(movement, std::abs(back[0][i] - in[0][i]));
        check(movement > 1e-3f, "switching bypass off processes the audio again", fmt("deviation from input %.3f", movement));
    }
}

static void testClipper()
{
    section("3e. Output clipper (multiband)");
    Stereo loud { Sig(9600, 0.f), Sig(9600, 0.f) };
    for (size_t i = 0; i < 9600; ++i) loud[0][i] = loud[1][i] = 1.8f * std::sin((float) i * 0.05f);   // peaks well past 0 dB
    Stereo quiet { Sig(9600, 0.f), Sig(9600, 0.f) };
    for (size_t i = 0; i < 9600; ++i) quiet[0][i] = quiet[1][i] = 0.5f * std::sin((float) i * 0.05f);
    auto peak = [](const Stereo& s) { float m = 0.f; for (auto v : s[0]) m = std::max(m, std::abs(v)); return m; };
    for (int mode : { 0, 1, 2 })
    {
        Rig r; r.param("mb", 1.f); r.param("depth", 0.f); r.param("clip", (float) mode);
        r.render(loud);
        const float pk = peak(r.render(loud));
        if (mode == 0) check(pk > 1.2f, "clipper off: peaks pass through", fmt("peak %.2f", pk));
        else check(pk <= 1.0001f, mode == 1 ? "soft clipper: output never exceeds 0 dB" : "hard clipper: output never exceeds 0 dB", fmt("peak %.4f", pk));
    }
    {
        Rig r; r.param("mb", 1.f); r.param("clip", 1.f);
        Rig o; o.param("mb", 1.f);
        r.render(quiet); o.render(quiet);
        const auto a = r.render(quiet), b = o.render(quiet);
        float d = 0.f; for (size_t i = 0; i < a[0].size(); ++i) d = std::max(d, std::abs(a[0][i] - b[0][i]));
        check(d == 0.f, "soft clipper leaves quiet signals untouched", fmt("max diff %.1e", d));
    }
    {
        Rig r; r.param("mb", 0.f); r.param("depth", 0.f); r.param("clip", 2.f);
        r.render(loud);
        const float pk = peak(r.render(loud));
        check(pk > 1.2f, "clipper only acts in multiband mode", fmt("peak %.2f", pk));
    }
}

static void testDynamicEqMode()
{
    section("3f. Multiband, Dynamic EQ type (zero latency, moving shelves)");
    const auto in = noise(48000, 31);
    for (float bands : { 0.f, 1.f })
    {
        const char* n = bands > 0.5f ? "3 bands" : "2 bands";
        Rig r; r.param("mb", 1.f); r.param("mbEngine", 1.f); r.param("mbBands", bands);
        for (const char* id : { "depthL", "depthM", "depth" "H" }) r.param(id, 0.f);
        r.param("linkDepth", 0.f);
        const auto out = r.render(in);
        check(maxDiff(out[0], in[0]) == 0.f && maxDiff(out[1], in[1]) == 0.f, fmt("%s, curves open: output equals the input bit for bit (no phase shift)", n),
              fmt("max diff %.1e", maxDiff(out[0], in[0])));
    }
    {   // the filter on its own: equal gains are a plain volume change, and no setting of the gains ever boosts a tone
        bool equalExact = true; double worstBoost = 0.0;
        const float levels[] = { 0.f, 0.25f, 0.5f, 1.f };
        for (bool three : { false, true })
            for (float gl : levels) for (float gm : levels) for (float gh : levels)
            {
                const float top = std::max({ gl, three ? gm : 0.f, gh });
                if (top == 0.f) continue;
                for (double hz : { 40.0, 120.0, 200.0, 350.0, 700.0, 1500.0, 2500.0, 4000.0, 10000.0 })
                {
                    DynamicEq e; e.setFrequencies(200.0, 2500.0, 48000.0);
                    const auto m = DynamicEq::mix(three, gl, gm, gh);
                    double peak = 0.0;
                    for (int i = 0; i < 12000; ++i)
                    {
                        const double x = std::sin(2.0 * 3.14159265358979323846 * hz * i / 48000.0), y = e.process(0, x, three, m);
                        if (i > 6000) peak = std::max(peak, std::fabs(y));
                        if (gl == gh && (!three || gl == gm) && y != (double) gh * x) equalExact = false;
                    }
                    worstBoost = std::max(worstBoost, db(peak / top));
                }
            }
        check(equalExact, "all bands at the same gain: exactly that gain times the input");
        check(worstBoost < 0.1, "no combination of band gains boosts a tone", fmt("worst %+.3f dB above the loudest band's gain", worstBoost));
    }
    {
        auto level = [](double hz, const char* solo) {
            Rig r; r.param("mb", 1.f); r.param("mbEngine", 1.f); r.param("linkDepth", 0.f); r.param("depthL", 0.f); r.param("depthM", 0.f); r.param("depth" "H", 0.f);
            r.param(solo, 1.f);
            const auto t = sine(48000, hz, 48000.0);
            return db(rms(r.render(t)[0], 24000) / rms(t[0], 24000));
        };
        const double lowAt50 = level(50.0, "soloL"), lowAt8k = level(8000.0, "soloL"), highAt50 = level(50.0, "soloH"), highAt8k = level(8000.0, "soloH"), midAt700 = level(700.0, "soloM");
        check(lowAt50 > -1.0 && lowAt8k < -50.0, "solo low keeps the lows and removes the highs", fmt("50 Hz %+.2f dB, 8 kHz %+.1f dB", lowAt50, lowAt8k));
        check(highAt8k > -1.0 && highAt50 < -50.0, "solo high keeps the highs and removes the lows", fmt("8 kHz %+.2f dB, 50 Hz %+.1f dB", highAt8k, highAt50));
        check(midAt700 > -3.0, "solo mid keeps the middle (200 Hz / 2.5 kHz splits)", fmt("700 Hz %+.2f dB", midAt700));
    }
    {
        Rig r; r.param("mb", 1.f); r.param("mbEngine", 1.f);
        const auto out = r.render(in);
        check(allFinite(out[0]) && maxDiff(out[0], in[0]) > 0.05f, "the default curves duck the audio");
        Rig s; s.param("mb", 1.f);
        const auto split = s.render(in);
        check(maxDiff(out[0], split[0]) > 0.01f, "the two multiband types really are different signal paths");
    }
}

static void testLinearPhaseMode()
{
    section("3f2. Multiband, Linear phase type (latency, no phase shift)");
    const int D = 2304;   // 2048 + 256 samples at 48 kHz
    auto linear = [](Rig& r) { r.param("mb", 1.f); r.param("mbEngine", 2.f); };
    {   // latency is reported only for this type, and only in Multiband
        Rig r; r.p.updateLatency();
        const int fullBand = r.p.getLatencySamples();
        r.param("mb", 1.f); r.p.updateLatency();
        const int crossover = r.p.getLatencySamples();
        r.param("mbEngine", 1.f); r.p.updateLatency();
        const int dynEq = r.p.getLatencySamples();
        r.param("mbEngine", 2.f); r.p.updateLatency();
        const int lin = r.p.getLatencySamples();
        r.param("mb", 0.f); r.p.updateLatency();
        const int backToFull = r.p.getLatencySamples();
        check(fullBand == 0 && crossover == 0 && dynEq == 0 && lin == D && backToFull == 0,
              "latency only while Multiband uses Linear phase",
              fmt("Full Band %d, Crossover %d, Dynamic EQ %d, Linear phase %d, Full Band again %d samples", fullBand, crossover, dynEq, lin, backToFull));
        Rig hi(96000.0); hi.param("mb", 1.f); hi.param("mbEngine", 2.f); hi.p.updateLatency();
        check(std::fabs(hi.p.getLatencySamples() / 96000.0 - D / 48000.0) < 0.002, "the latency is about the same time at 96 kHz",
              fmt("%d samples = %.1f ms", hi.p.getLatencySamples(), 1000.0 * hi.p.getLatencySamples() / 96000.0));
    }
    {   // flat curves: the bands add back to the input, only later (every slope, 2 and 3 bands)
        const auto in = noise(48000, 31);
        float worst = 0.f;
        for (int slope = 0; slope < 6; ++slope)
            for (bool three : { true, false })
            {
                Rig r; linear(r); r.allCurves(flatCurve(1.f));
                r.param("slopeLow", (float) slope); r.param("slopeHigh", (float) slope); r.param("mbBands", three ? 1.f : 0.f);
                const auto out = r.render(in);
                for (int ch = 0; ch < 2; ++ch)
                    for (size_t i = D; i < in[0].size(); ++i) worst = std::max(worst, std::abs(out[(size_t) ch][i] - in[(size_t) ch][i - D]));
            }
        check(worst < 1e-6f, "flat curves: output = input, delayed by the latency (all slopes, 2 and 3 bands)", fmt("largest difference %.1e", worst));
    }
    {   // the bands have the Crossover's shapes: with the low band shut, tones come out at the same levels in both types
        float worst = 0.f;
        std::string detail;
        for (double hz : { 60.0, 150.0, 400.0, 1000.0, 6000.0 })
        {
            double level[2];
            for (int type : { 0, 2 })
            {
                Rig r; r.param("mb", 1.f); r.param("mbEngine", (float) type); r.allCurves(flatCurve(1.f)); r.p.setEnvelope(flatCurve(0.f), 1);
                const auto out = r.render(sine(48000, hz, 48000.0));
                level[type == 2] = db(rms(out[0], 24000) / rms(sine(48000, hz, 48000.0)[0], 24000));
            }
            // deep in the stop band (below -30 dB) the two may differ a little more: nobody hears 1 dB at -40 dB
            worst = std::max(worst, (float) std::fabs(level[1] - level[0]) * (level[0] < -30.0 ? 0.25f : 1.f));
            detail += fmt("%.0f Hz %+.1f / %+.1f dB  ", hz, level[0], level[1]);
        }
        check(worst < 0.5f, "low band shut: the same levels as the Crossover type", detail);
    }
    {   // on the beat: the duck lands where the Crossover type puts it, just as late as the reported latency (which the DAW removes)
        auto run = [&](int type) {
            Rig r; r.param("mb", 1.f); r.param("mbEngine", (float) type); r.param("smooth", 0.f); r.param("linkSmooth", 1.f);
            r.allCurves(triangleCurve()); r.host.ppq = 3.0;
            return r.render(dc(48000 * 2, 1.f), 512);
        };
        const auto plain = run(0), lin = run(2);
        float worst = 0.f;
        for (size_t i = 24000; i < plain[0].size(); ++i) worst = std::max(worst, std::abs(lin[0][i] - plain[0][i - D]));
        check(worst < 2e-3f, "the duck is exactly the latency later than with Crossover", fmt("largest difference %.5f", worst));
    }
    {   // bypass: the dry sound is delayed too, so switching bypass never moves the sound in time
        const auto in = noise(48000, 33);
        Rig r; linear(r); r.render(in);
        r.param("bypass", 1.f);
        const auto byp = r.render(in);
        float diff = 0.f;
        for (size_t i = (size_t) D + 1000; i < in[0].size(); ++i) diff = std::max(diff, std::abs(byp[0][i] - in[0][i - D]));   // the first D samples are the end of the previous render
        check(diff == 0.f, "bypassed: the input, delayed by the latency, bit for bit", fmt("max diff %.1e", diff));
        Rig d; linear(d); d.allCurves(flatCurve(1.f));
        Stereo steady { Sig(48000, 0.5f), Sig(48000, 0.5f) };
        d.render(steady);
        d.param("bypass", 1.f);
        const auto o = d.render(Stereo { Sig(4800, 0.5f), Sig(4800, 0.5f) });
        float step = 0.f;
        for (size_t i = 1; i < 1500; ++i) step = std::max(step, std::abs(o[0][i] - o[0][i - 1]));
        check(step < 1e-4f, "switching bypass with flat curves changes nothing", fmt("largest step %.6f (signal 0.5)", step));
    }
    {   // moving a split while playing: the filters are swapped with a short crossfade, so no clicks
        Rig base; linear(base); base.allCurves(flatCurve(1.f)); base.p.setEnvelope(flatCurve(0.f), 1);
        Rig moving; linear(moving); moving.allCurves(flatCurve(1.f)); moving.p.setEnvelope(flatCurve(0.f), 1);
        const auto in = sine(48000 * 2, 1000.0, 48000.0);
        const auto still = base.render(in);
        const auto swept = moving.render(in, 256, [&](int block) { if (block > 100) moving.param("xLow", 100.f + (float) ((block - 100) % 200) * 3.f); });
        const double ratio = (double) maxSecondDiff(swept[0], 30000, 90000) / std::max(1e-6, (double) maxSecondDiff(still[0], 30000, 90000));
        check(ratio < 1.5, "sweeping the low split: no clicks", fmt("spike ratio %.2f (1.0 = as smooth as with the split still)", ratio));
    }
}

static void testModeSwitchMatch()
{
    section("9b. Switching Sync <-> Hz keeps the speed (at the DAW's tempo)");
    {   // Sync -> Hz -> Sync gives back every note value whose speed fits the Hz range, at the DAW's 130 bpm
        Rig r; r.render(dc(512, 0.f));   // one block, so the plugin has heard the tempo
        int good = 0, tried = 0;
        std::string bad;
        for (int kind = 0; kind < 3; ++kind)
            for (int d = 0; d < FreeLfoProcessor::numDivisions; ++d)
            {
                const double hz = FreeLfoProcessor::syncRateHz(d, kind == 1, kind == 2, kTestBpm);
                if (hz < 0.01 || hz > 40.0) continue;
                ++tried;
                r.param("division", (float) d); r.param("dotted", kind == 1 ? 1.f : 0.f); r.param("triplet", kind == 2 ? 1.f : 0.f);
                r.p.matchRateForModeSwitch({}, true);
                const float gotHz = r.p.apvts.getRawParameterValue("hz")->load();
                r.param("division", 0.f); r.param("dotted", 0.f); r.param("triplet", 0.f);
                r.p.matchRateForModeSwitch({}, false);
                const bool same = (int) r.p.apvts.getRawParameterValue("division")->load() == d
                                  && (r.p.apvts.getRawParameterValue("dotted")->load() > 0.5f) == (kind == 1)
                                  && (r.p.apvts.getRawParameterValue("triplet")->load() > 0.5f) == (kind == 2)
                                  && std::fabs(gotHz - hz) < 0.0006;   // the Hz parameter moves in steps of 0.001 Hz
                if (same) ++good; else bad += fmt(" %s%s", FreeLfoProcessor::divisionNames[(size_t) d], kind == 1 ? " D" : kind == 2 ? " T" : "");
            }
        check(good == tried, "Sync -> Hz -> Sync returns the same note value, every one in range", fmt("%d of %d%s", good, tried, bad.c_str()));
    }
    {   // a speed between note values picks the nearest; the tempo is the DAW's
        Rig r; r.render(dc(512, 0.f));
        r.param("hz", 3.f); r.p.matchRateForModeSwitch({}, false);
        const int d = (int) r.p.apvts.getRawParameterValue("division")->load();
        const bool dotted = r.p.apvts.getRawParameterValue("dotted")->load() > 0.5f;
        check(d == 6 && dotted, "3 Hz at 130 bpm becomes 1/8 dotted (2.89 Hz, the nearest)", fmt("got %s%s", FreeLfoProcessor::divisionNames[(size_t) d], dotted ? " D" : ""));
        Rig slow; slow.host.bpm = 65.0; slow.render(dc(512, 0.f));
        slow.param("division", 5.f); slow.p.matchRateForModeSwitch({}, true);
        check(std::fabs(slow.p.apvts.getRawParameterValue("hz")->load() - 65.0 / 60.0) < 0.002, "1/4 at 65 bpm becomes 1.08 Hz",
              fmt("%.3f Hz", slow.p.apvts.getRawParameterValue("hz")->load()));
    }
    {   // the Multiband bands have their own rates; one band's switch leaves the others alone
        Rig r; r.render(dc(512, 0.f));
        r.param("divL", 4.f); r.param("hzM", 7.f);
        r.p.matchRateForModeSwitch("L", true);
        check(std::fabs(r.p.apvts.getRawParameterValue("hzL")->load() - kTestBpm / 60.0 / 2.0) < 0.002
              && std::fabs(r.p.apvts.getRawParameterValue("hzM")->load() - 7.f) < 1e-6f,
              "a band's switch converts that band only", fmt("low %.3f Hz, mid still %.3f Hz", r.p.apvts.getRawParameterValue("hzL")->load(), r.p.apvts.getRawParameterValue("hzM")->load()));
    }
}

static void testTrims()
{
    section("3g. IN / OUT gain knobs");
    const auto in = noise(48000, 41, 0.1f);
    auto gainOf = [](const Stereo& out, const Stereo& src) { return db(rms(out[0], 24000) / rms(src[0], 24000)); };
    {
        Rig r; r.param("depth", 0.f);
        const auto a = r.render(in);
        check(maxDiff(a[0], in[0]) == 0.f && maxDiff(a[1], in[1]) == 0.f, "both at 0 dB: the audio is not touched");
    }
    for (const char* id : { "inGain", "outGain" })
        for (float mb : { 0.f, 1.f })
        {
            Rig r; r.param("mb", mb); r.param("mbEngine", 1.f); r.param("depth", 0.f);
            for (const char* d : { "depthL", "depthM", "depth" "H" }) r.param(d, 0.f);
            r.param(id, -6.f);
            r.render(in);
            const double g = gainOf(r.render(in), in);
            check(std::fabs(g + 6.0) < 0.01, fmt("%s at -6 dB, %s: level drops 6 dB", id, mb > 0.5f ? "multiband" : "single band"), fmt("%+.3f dB", g));
            r.param(id, 0.f);
            r.render(in);
            const auto back = r.render(in);
            check(maxDiff(back[0], in[0]) == 0.f, fmt("%s back at 0 dB: bit-exact again", id));
        }
    {
        const auto steady = dc(9600, 0.25f);
        Rig r; r.param("depth", 0.f);
        r.render(steady);
        r.param("outGain", 12.f);
        const auto o = r.render(steady);
        check(maxStep(o[0], 1, o[0].size()) < 0.005f, "a 12 dB jump of a knob glides without a click", fmt("largest step %.5f", maxStep(o[0], 1, o[0].size())));
    }
    {
        Rig r; r.param("mb", 1.f); r.param("clip", 2.f); r.param("outGain", 24.f);
        const auto o = r.render(noise(48000, 42, 0.8f));
        check(maxAbs(o[0], 4800) <= 1.0001f, "OUT sits before the clipper: the 0 dB ceiling holds with OUT at +24 dB", fmt("peak %.4f", maxAbs(o[0], 4800)));
    }
    {
        Rig r; r.param("inGain", -12.f); r.param("outGain", 12.f); r.param("bypass", 1.f);
        const auto o = r.render(in);
        check(maxDiff(o[0], in[0], 1000) == 0.f, "bypass skips both knobs");
    }
}

// ---------------------------------------------------------------------------------------------
// 4. Block-size independence
// ---------------------------------------------------------------------------------------------
static void testPolarity()
{
    section("3i. Reverse input polarity");
    const auto in = noise(48000, 51, 0.4f);
    struct Mode { const char* name; float mb, engine, clip; };
    for (const Mode m : { Mode { "Full Band", 0.f, 0.f, 0.f }, Mode { "Crossover", 1.f, 0.f, 0.f }, Mode { "Dynamic EQ", 1.f, 1.f, 0.f },
                          Mode { "Crossover with the Soft clipper", 1.f, 0.f, 1.f } })
    {
        auto run = [&](float flipped) { // the default curves, ducking; set before playing starts, so nothing has to glide
            Rig r; r.param("mb", m.mb); r.param("mbEngine", m.engine); r.param("clip", m.clip); r.param("polarity", flipped);
            r.p.prepareToPlay(r.sr, 512);
            return r.render(in);
        };
        const auto normal = run(0.f), flipped = run(1.f);
        float worst = 0.f;
        for (int ch = 0; ch < 2; ++ch)
            for (size_t i = 0; i < in[0].size(); ++i) worst = std::max(worst, std::fabs(flipped[(size_t) ch][i] + normal[(size_t) ch][i]));
        check(worst == 0.f && maxAbs(normal[0]) > 0.05f, fmt("%s: reversed is exactly the normal output upside down", m.name), fmt("worst difference %.1e", worst));
    }
    {
        Rig r; r.param("depth", 0.f); r.param("polarity", 1.f); r.p.prepareToPlay(r.sr, 512);
        const auto o = r.render(in);
        bool exact = true;
        for (size_t i = 0; i < in[0].size(); ++i) exact = exact && o[0][i] == -in[0][i] && o[1][i] == -in[1][i];
        check(exact, "nothing ducked: the output is the input times -1, bit for bit, with no delay");
        r.param("polarity", 0.f); r.render(in);
        check(maxDiff(r.render(in)[0], in[0]) == 0.f, "switched off again: bit-exact null");
    }
    {
        const auto steady = dc(9600, 0.5f);
        Rig r; r.param("depth", 0.f); r.render(steady);
        const auto o = r.render(steady, 256, [&](int block) { if (block == 4) r.param("polarity", 1.f); if (block == 20) r.param("polarity", 0.f); });
        check(maxStep(o[0], 1, o[0].size()) < 0.0015f, "switching while playing glides through zero without a click", fmt("largest step %.5f", maxStep(o[0], 1, o[0].size())));
    }
    {
        Rig r; r.param("polarity", 1.f); r.param("bypass", 1.f);
        check(maxDiff(r.render(in)[0], in[0], 1000) == 0.f, "bypass passes the original polarity");
    }
    {
        Rig a; a.param("polarity", 1.f);
        juce::MemoryBlock saved; a.p.getStateInformation(saved);
        Rig b; b.p.setStateInformation(saved.getData(), (int) saved.getSize());
        auto isOn = [](Rig& r) { return r.p.apvts.getRawParameterValue("polarity")->load() > 0.5f; };
        check(isOn(b), "saved with the project");
        auto old = a.p.apvts.copyState();
        old.removeChild(old.getChildWithProperty("id", "polarity"), nullptr);
        juce::MemoryBlock oldBlock;
        juce::AudioProcessor::copyXmlToBinary(*old.createXml(), oldBlock);
        b.p.setStateInformation(oldBlock.getData(), (int) oldBlock.getSize());
        check(! isOn(b), "an older project loads with the polarity not reversed");
    }
}

// Damaged project data must change nothing; the very texts JUCE choked on included
static void testDamagedProjects()
{
    section("11f. Damaged project data is refused before it is read");
    Rig a; a.param("depth", 0.42f);
    juce::MemoryBlock saved; a.p.getStateInformation(saved);
    Rig b; b.p.setStateInformation(saved.getData(), (int) saved.getSize());
    auto depth = [&] { return b.p.apvts.getRawParameterValue("depth")->load(); };
    check(std::fabs(depth() - 0.42f) < 0.001f, "a real saved project loads");
    b.param("depth", 0.77f);
    auto load = [&](const std::string& text) {
        std::string bytes(8, '\0');
        const juce::uint32 magic = 0x21324356, length = (juce::uint32) text.size();
        std::memcpy(&bytes[0], &magic, 4); std::memcpy(&bytes[4], &length, 4); bytes += text;
        std::unique_ptr<char[]> exact(new char[bytes.size()]); // nothing readable after the last byte
        std::memcpy(exact.get(), bytes.data(), bytes.size());
        b.p.setStateInformation(exact.get(), (int) bytes.size());
    };
    for (const char* text : { "<?\?><E e=\"\"e=\"\">&#x", "<a>text\xE2", "<STATE><PARAM id=\"depth\" value=\"0.1\"", "<STATE><!-- " }) load(text);
    const std::string whole((const char*) saved.getData() + 8, saved.getSize() - 9);
    for (size_t n = 1; n + 1 < whole.size(); n += 97) load(whole.substr(0, n));
    check(std::fabs(depth() - 0.77f) < 0.001f, "unfinished and malformed texts leave the settings alone");
    for (int size : { 0, 1, 8, 9, 20 }) b.p.setStateInformation(saved.getData(), size);
    check(std::fabs(depth() - 0.77f) < 0.001f, "truncated data leaves the settings alone");
}

static void testBandVolumes()
{
    section("3h. Multiband band volumes");
    const auto in = noise(48000 * 2, 33, 0.2f);
    const float six = juce::Decibels::decibelsToGain(6.0f);
    for (int engine : { 0, 1 })
    {
        const char* name = engine == 0 ? "Crossover" : "Dynamic EQ";
        for (bool three : { true, false })
        {
            auto run = [&](float volume) {
                Rig r; r.param("mb", 1.f); r.param("mbEngine", (float) engine); r.param("mbBands", three ? 1.f : 0.f); r.allCurves(flatCurve(1.f));
                for (const char* id : { "gainL", "gainM", "gainH" }) r.param(id, volume);
                return r.render(in);
            };
            const auto flat = run(0.f), up = run(6.f);
            float worst = 0.f;
            for (int ch = 0; ch < 2; ++ch)
                for (size_t i = 4800; i < in[0].size(); ++i) worst = std::max(worst, std::fabs(up[(size_t) ch][i] - flat[(size_t) ch][i] * six));
            check(worst < 3e-6f, fmt("%s, %d bands: every band at +6 dB is exactly the 0 dB sound, 6 dB louder", name, three ? 3 : 2), fmt("worst difference %.1e", worst));
            if (engine == 1) check(maxDiff(flat[0], in[0]) == 0.f, fmt("%s, %d bands: at 0 dB with open curves the input passes bit for bit", name, three ? 3 : 2));
        }
        auto level = [&](const char* id, float volume, double hz) {
            Rig r; r.param("mb", 1.f); r.param("mbEngine", (float) engine); r.allCurves(flatCurve(1.f)); r.param(id, volume);
            const auto t = sine(48000, hz, 48000.0, 0.2f);
            return db(rms(r.render(t)[0], 24000) / rms(t[0], 24000));
        };
        const double low = level("gainL", -12.f, 40.0), lowLeaves = level("gainL", -12.f, 10000.0);
        const double high = level("gainH", 6.f, 12000.0), highLeaves = level("gainH", 6.f, 50.0);
        const double mid = level("gainM", -12.f, 700.0);
        check(std::fabs(low + 12.0) < 1.0 && std::fabs(lowLeaves) < 0.2, fmt("%s: Low at -12 dB turns down the lows only", name), fmt("40 Hz %+.2f dB, 10 kHz %+.2f dB", low, lowLeaves));
        check(std::fabs(high - 6.0) < 1.0 && std::fabs(highLeaves) < 0.2, fmt("%s: High at +6 dB turns up the highs only", name), fmt("12 kHz %+.2f dB, 50 Hz %+.2f dB", high, highLeaves));
        check(mid < -6.0, fmt("%s: Mid volume reaches the middle", name), fmt("700 Hz %+.2f dB at -12 dB", mid));

        // a jump of the volume while playing glides instead of clicking (compared with the tone at its loudest)
        Rig r; r.param("mb", 1.f); r.param("mbEngine", (float) engine); r.allCurves(flatCurve(1.f));
        const auto tone = sine(48000, 1000.0, 48000.0, 0.5f);
        const auto out = r.render(tone, 256, [&](int block) { if (block == 90) r.param("gainM", -12.f); if (block == 130) r.param("gainM", 6.f); });
        const float steady = maxSecondDiff(out[0], 40000, 47000), turning = maxSecondDiff(out[0], 90 * 256 - 64, 135 * 256);
        check(turning < steady * 1.5f, fmt("%s: turning a band volume does not click", name), fmt("spike ratio %.2f", turning / steady));
    }
    {
        Rig r; for (const char* id : { "gainL", "gainM", "gainH" }) r.param(id, 6.f);
        r.allCurves(flatCurve(1.f));
        check(maxDiff(r.render(in)[0], in[0]) == 0.f, "Full Band ignores the band volumes");
        auto two = [&](float midVolume) { Rig x; x.param("mb", 1.f); x.param("mbBands", 0.f); x.param("gainM", midVolume); return x.render(in); };
        check(maxDiff(two(0.f)[0], two(-12.f)[0]) == 0.f, "with 2 bands the unused Mid volume does nothing");
    }
    {
        Rig a; a.param("gainL", 3.5f); a.param("gainM", -7.f); a.param("gainH", 6.f);
        juce::MemoryBlock saved; a.p.getStateInformation(saved);
        Rig b; b.p.setStateInformation(saved.getData(), (int) saved.getSize());
        auto value = [](Rig& r, const char* id) { return r.p.apvts.getRawParameterValue(id)->load(); };
        check(std::fabs(value(b, "gainL") - 3.5f) < 0.01f && std::fabs(value(b, "gainM") + 7.f) < 0.01f && std::fabs(value(b, "gainH") - 6.f) < 0.01f,
              "band volumes are saved with the project");
        // a project from before the volumes existed, loaded into a plugin whose volumes were moved
        auto old = a.p.apvts.copyState();
        for (const char* id : { "gainL", "gainM", "gainH" }) old.removeChild(old.getChildWithProperty("id", id), nullptr);
        juce::MemoryBlock oldBlock;
        juce::AudioProcessor::copyXmlToBinary(*old.createXml(), oldBlock);
        b.p.setStateInformation(oldBlock.getData(), (int) oldBlock.getSize());
        check(std::fabs(value(b, "gainL")) < 0.001f && std::fabs(value(b, "gainM")) < 0.001f && std::fabs(value(b, "gainH")) < 0.001f, "an older project loads with every band at 0 dB",
              fmt("%.1f / %.1f / %.1f dB", value(b, "gainL"), value(b, "gainM"), value(b, "gainH")));
    }
}

static void testBlockSizes()
{
    section("4. The result must not depend on how the host chops up the audio");
    const auto in = noise(48000, 8);
    struct Config { const char* name; std::function<void(Rig&)> setup; };
    const Config configs[] = {
        { "single band, Sync 1/4, smooth 2 ms", [](Rig& r) { r.param("smooth", 2.f); } },
        { "single band, Hz 3.3, offset 0.2, smooth 5 ms", [](Rig& r) { r.param("mode", 1.f); r.param("hz", 3.3f); r.param("offset", 0.2f); r.param("smooth", 5.f); } },
        { "single band, Sync 1/8 triplet", [](Rig& r) { r.param("division", 6.f); r.param("triplet", 1.f); } },
        { "multiband, linked rates", [](Rig& r) { r.param("mb", 1.f); r.param("smoothM", 3.f); } },
        { "multiband, Dynamic EQ", [](Rig& r) { r.param("mb", 1.f); r.param("mbEngine", 1.f); r.param("smoothM", 3.f); } },
        { "multiband, separate Hz rates, 48 dB slopes", [](Rig& r) {
              r.param("mb", 1.f); r.param("mbLink", 0.f); r.param("slopeLow", 3.f); r.param("slopeHigh", 3.f);
              r.param("modeL", 1.f); r.param("hzL", 1.5f); r.param("modeM", 1.f); r.param("hzM", 4.f); r.param("divH", 7.f); } },
    };
    const std::vector<std::vector<int>> patterns = { { 1 }, { 3 }, { 7, 64, 13 }, { 100 }, { 1031 }, { 37, 5000, 2 }, { 4096 } };
    for (const auto& c : configs)
    {
        Rig refRig; c.setup(refRig);
        const auto ref = refRig.render(in, { 8192 });
        float worst = 0.f;
        for (const auto& pat : patterns)
        {
            Rig r; c.setup(r);
            const auto out = r.render(in, pat);
            worst = std::max({ worst, maxDiff(out[0], ref[0]), maxDiff(out[1], ref[1]) });
        }
        check(worst < 2e-5f, c.name, fmt("worst difference between block sizes 1..8192: %.0f dB", db(worst)));
    }
}

// ---------------------------------------------------------------------------------------------
// 5. Clicks
// ---------------------------------------------------------------------------------------------
static void testSmoothingSlew()
{
    section("5a. Smoothing really limits how fast the gain can move (no clicks inside a curve)");
    for (float ms : { 1.f, 5.f, 20.f })
    {
        Rig r; r.param("smooth", ms);
        const auto out = r.render(dc(48000 * 3, 1.f), std::vector<int> { 64, 511, 3, 200 });
        const double bound = (1.0 - std::exp(-1.0 / (ms * 0.001 * 48000.0)));
        const float step = maxStep(out[0], 0, out[0].size());
        check(step <= (float) (bound * 1.02 + 1e-6), fmt("smooth %.0f ms", ms), fmt("largest gain step %.5f, allowed %.5f", step, bound));
    }
}

struct ClickCase { const char* name; std::function<void(Rig&)> setup; std::function<void(Rig&)> event; };

// Renders the same signal twice (with and without the event) and compares the worst "spike" (second difference)
static double clickRatio(const ClickCase& c, double sineHz, bool useDc = false)
{
    const auto in = useDc ? dc(48000 * 2, 1.f) : sine(48000 * 2, sineHz, 48000.0, 0.5f);
    constexpr int blockSize = 256, eventBlock = 187; // ~1 s in
    auto run = [&](bool withEvent) {
        Rig r; r.param("smooth", 0.f); r.allCurves(triangleCurve());
        c.setup(r);
        return r.render(in, blockSize, [&](int b) { if (withEvent && b == eventBlock) c.event(r); });
    };
    const auto base = run(false), ev = run(true);
    const size_t from = (size_t) eventBlock * blockSize - 4, to = from + 6000;
    if (useDc) return (double) maxStep(ev[0], from, to);     // DC in = the gain itself: its biggest single step
    return (double) maxSecondDiff(ev[0], from, to) / std::max(1e-6, (double) maxSecondDiff(base[0], from, to));
}

static void testClicks()
{
    section("5b. Parameter changes while playing must not click");
    std::printf("      (a 1 kHz sine is rendered with and without the change; the spike ratio compares the loudest kink.\n"
                "       Before the declick fix these were 7 to 47; a click-free change stays near 1-2. Single-band changes are\n"
                "       also checked on DC, where the output IS the gain: no step may exceed 0.01 = a 3 ms glide.)\n");
    const ClickCase cases[] = {
        { "rate 1/4 -> 1/8",          [](Rig&) {}, [](Rig& r) { r.param("division", 6.f); } },
        { "rate 1/4 -> 8 bars",       [](Rig&) {}, [](Rig& r) { r.param("division", 0.f); } },
        { "dotted on",                [](Rig&) {}, [](Rig& r) { r.param("dotted", 1.f); } },
        { "triplet on",               [](Rig&) {}, [](Rig& r) { r.param("triplet", 1.f); } },
        { "Sync -> Hz",               [](Rig&) {}, [](Rig& r) { r.param("mode", 1.f); } },
        { "Hz 2 -> 9 (knob turn)",    [](Rig& r) { r.param("mode", 1.f); r.param("hz", 2.f); }, [](Rig& r) { r.param("hz", 9.f); } },
        { "offset 0 -> 0.4",          [](Rig&) {}, [](Rig& r) { r.param("offset", 0.4f); } },
        { "depth 100% -> 20%",        [](Rig&) {}, [](Rig& r) { r.param("depth", 0.2f); } },
        { "depth 100% -> 0%",         [](Rig&) {}, [](Rig& r) { r.param("depth", 0.f); } },
        { "host jumps +1.37 beats",   [](Rig&) {}, [](Rig& r) { r.host.ppq += 1.37; } },
        { "host jumps back (loop)",   [](Rig&) {}, [](Rig& r) { r.host.ppq -= 1.9; } },
        { "host stops",               [](Rig&) {}, [](Rig& r) { r.host.playing = false; } },
        { "host tempo 130 -> 90",     [](Rig&) {}, [](Rig& r) { r.host.bpm = 90.0; } },
        { "multiband: solo high on",  [](Rig& r) { r.param("mb", 1.f); }, [](Rig& r) { r.param("soloH", 1.f); } },
        { "multiband: solo mid on",   [](Rig& r) { r.param("mb", 1.f); }, [](Rig& r) { r.param("soloM", 1.f); } },
        { "multiband: mid depth 100% -> 10%", [](Rig& r) { r.param("mb", 1.f); }, [](Rig& r) { r.param("depthM", 0.1f); } },
        { "multiband: rate 1/4 -> 1/16", [](Rig& r) { r.param("mb", 1.f); }, [](Rig& r) { r.param("divM", 7.f); } },
        { "multiband: link off + mid rate change", [](Rig& r) { r.param("mb", 1.f); }, [](Rig& r) { r.param("mbLink", 0.f); r.param("divM", 3.f); } },
        { "multiband: split 200 Hz -> 700 Hz", [](Rig& r) { r.param("mb", 1.f); }, [](Rig& r) { r.param("xLow", 700.f); } },
        { "multiband: split 2.5 kHz -> 700 Hz", [](Rig& r) { r.param("mb", 1.f); }, [](Rig& r) { r.param("xHigh", 700.f); } },
        { "multiband: slope 24 -> 96 dB/oct", [](Rig& r) { r.param("mb", 1.f); }, [](Rig& r) { r.param("slopeLow", 5.f); r.param("slopeHigh", 5.f); } },
        { "multiband: Crossover -> Dynamic EQ", [](Rig& r) { r.param("mb", 1.f); }, [](Rig& r) { r.param("mbEngine", 1.f); } },
        { "multiband: Dynamic EQ -> Crossover", [](Rig& r) { r.param("mb", 1.f); r.param("mbEngine", 1.f); }, [](Rig& r) { r.param("mbEngine", 0.f); } },
        { "multiband: Dynamic EQ mid depth 100% -> 10%", [](Rig& r) { r.param("mb", 1.f); r.param("mbEngine", 1.f); }, [](Rig& r) { r.param("depthM", 0.1f); } },
        { "multiband: Dynamic EQ split 200 Hz -> 700 Hz", [](Rig& r) { r.param("mb", 1.f); r.param("mbEngine", 1.f); }, [](Rig& r) { r.param("xLow", 700.f); } },
        { "multiband: Dynamic EQ solo low on", [](Rig& r) { r.param("mb", 1.f); r.param("mbEngine", 1.f); }, [](Rig& r) { r.param("soloL", 1.f); } },
        { "multiband: 3 -> 2 bands",  [](Rig& r) { r.param("mb", 1.f); }, [](Rig& r) { r.param("mbBands", 0.f); } },
        { "switch Single -> Multiband", [](Rig&) {}, [](Rig& r) { r.param("mb", 1.f); } },
        { "switch Multiband -> Single", [](Rig& r) { r.param("mb", 1.f); }, [](Rig& r) { r.param("mb", 0.f); } },
    };
    for (const auto& c : cases)
    {
        const double ratio = clickRatio(c, 1000.0);
        const std::string name = c.name;
        const bool single = name.rfind("multiband", 0) != 0 && name.rfind("switch", 0) != 0 && name != "host tempo 130 -> 90";
        if (single)
        {
            const double step = clickRatio(c, 1000.0, true);
            check(ratio < 2.5 && step < 0.01, c.name, fmt("spike ratio %.2f, largest gain step %.4f", ratio, step));
        }
        else
            check(ratio < 2.5, c.name, fmt("spike ratio %.2f", ratio));
    }
}

// ---------------------------------------------------------------------------------------------
// 6. Stability
// ---------------------------------------------------------------------------------------------
static void testStability()
{
    section("6. Filter stability: the crossover can never ring forever or blow up (no feedback runaway)");
    bool allStable = true;
    double worstTail = -999.0;
    for (double sr : { 44100.0, 48000.0, 96000.0, 192000.0 })
        for (int slope = 0; slope < 6; ++slope)
            for (double f1 : { 20.0, 40.0, 200.0, 1000.0 })
                for (double f2 : { 500.0, 2500.0, 12000.0, 0.45 * sr })
                {
                    Crossover x; x.prepare(sr); x.setSlopes((Slope) slope, (Slope) slope); x.setFrequencies(f1, f2);
                    const size_t n = (size_t) (sr * 3.0);
                    double tail = 0.0, peak = 0.0;
                    for (size_t i = 0; i < n; ++i)
                    {
                        double b[3];
                        x.process3(0, i == 0 ? 1.0 : 0.0, b);
                        const double s = b[0] + b[1] + b[2];
                        if (!std::isfinite(s)) { allStable = false; break; }
                        peak = std::max(peak, std::fabs(s));
                        if (i > n - (size_t) (0.5 * sr)) tail = std::max(tail, std::fabs(s));
                    }
                    worstTail = std::max(worstTail, db(tail));
                    if (peak > 2.0 || tail > 1e-6) allStable = false;
                }
    check(allStable, "impulse response decays to silence for every slope, split and sample rate (44.1 - 192 kHz)",
          fmt("loudest leftover after 2.5 s: %.0f dB", worstTail));

    Rig r(96000.0, 512); r.param("mb", 1.f); r.param("slopeLow", 5.f); r.param("slopeHigh", 5.f); r.param("xLow", 40.f);
    const auto out = r.render(noise(96000 * 6, 9, 1.0f));
    check(allFinite(out[0]) && allFinite(out[1]) && maxAbs(out[0]) < 4.f, "6 s of full-scale noise through the harshest multiband setting stays bounded",
          fmt("peak %.2f", maxAbs(out[0])));
}

// ---------------------------------------------------------------------------------------------
// 7. Robustness: bad input and odd hosts
// ---------------------------------------------------------------------------------------------
static void testRobustness()
{
    section("7. Robustness: NaN / Inf / huge input, odd block sizes, every sample rate");
    for (bool multiband : { false, true })
    {
        Rig r; r.param("mb", multiband ? 1.f : 0.f);
        Stereo in = noise(48000, 10);
        in[0][1000] = std::nanf(""); in[0][2000] = INFINITY; in[1][3000] = -INFINITY; in[0][4000] = 1e30f;
        const auto out = r.render(in, 256);
        size_t nonFinite = 0;
        for (size_t i = 0; i < out[0].size(); ++i) { if (!std::isfinite(out[0][i])) ++nonFinite; if (!std::isfinite(out[1][i])) ++nonFinite; }
        check(allFinite(out[0], 6000) && allFinite(out[1], 6000), multiband ? "multiband recovers from NaN / Inf in the input" : "single band recovers from NaN / Inf in the input",
              fmt("%zu non-finite output samples, none after the bad input has passed", nonFinite));
    }
    {
        Rig r; r.param("mb", 1.f);
        const auto out = r.render(noise(48000, 11), std::vector<int> { 1 });
        check(allFinite(out[0]) && allFinite(out[1]), "1-sample blocks (multiband)");
    }
    {
        Rig r; r.param("mb", 1.f);
        const auto in = noise(200000, 12);
        const auto out = r.render(in, std::vector<int> { 65536 });
        check(allFinite(out[0]) && allFinite(out[1]), "65536-sample blocks (multiband)");
    }
    {
        Rig r, control;
        const auto in = noise(8192, 14);
        r.render(in); control.render(in);
        juce::AudioBuffer<float> empty(2, 0); juce::MidiBuffer midi;
        r.p.processBlock(empty, midi);
        check(r.render(in) == control.render(in), "a zero-length block leaves subsequent stereo audio unchanged");
    }
    for (double sr : { 22050.0, 44100.0, 88200.0, 96000.0, 176400.0, 192000.0 })
    {
        Rig r(sr, 512); r.allCurves(flatCurve(1.f));
        const auto in = noise((size_t) sr, 13);
        const auto out = r.render(in);
        Rig m(sr, 512); m.param("mb", 1.f); m.allCurves(flatCurve(1.f));
        const auto outM = m.render(in);
        check(maxDiff(out[0], in[0]) == 0.f && allFinite(outM[0]) && std::fabs(db(rms(outM[0], (size_t) sr / 2) / rms(in[0], (size_t) sr / 2))) < 0.05,
              fmt("sample rate %.0f Hz: exact null, multiband transparent", sr));
    }
    {
        // Silence in: silence out, always, even with multiband and extreme settings
        Rig r; r.param("mb", 1.f); r.param("slopeLow", 5.f); r.param("xLow", 40.f);
        const auto out = r.render(dc(48000 * 2, 0.f), 128);
        check(maxAbs(out[0]) == 0.f && maxAbs(out[1]) == 0.f, "silence in gives exactly silence out (multiband, 96 dB slopes)");
    }
}

// ---------------------------------------------------------------------------------------------
// 8. Fuzz: random automation of everything
// ---------------------------------------------------------------------------------------------
static void testFuzz()
{
    section("8. Fuzz: every parameter randomised every block, many block sizes and sample rates");
    struct Combo { double sr; int block; };
    for (auto c : { Combo { 44100.0, 64 }, Combo { 48000.0, 513 }, Combo { 96000.0, 1000 }, Combo { 192000.0, 32 } })
    {
        Rig r(c.sr, c.block);
        std::mt19937 rng(77);
        std::uniform_real_distribution<float> u(0.f, 1.f);
        bool finite = true, bounded = true, singleNeverLouder = true;
        const auto params = r.p.getParameters();
        long settledSamples = 0; // samples since the signal path last changed (a switch makes a short dip)
        auto structure = [&] {
            auto v = [&](const char* id) { return (int) r.p.apvts.getRawParameterValue(id)->load(); };
            return v("bypass") * 10000 + v("mbEngine") * 100000 + v("mb") * 1000 + v("mbBands") * 100 + v("slopeLow") * 10 + v("slopeHigh") + r.p.wantedLatency() * 1000000;   // (a pre-duck delay counts too) bypass counts: while bypassed the path switch is paused, so un-bypassing fades through the old path
        };
        int lastStructure = structure();
        for (int b = 0; b < 3000; ++b)
        {
            for (auto* prm : params) if (u(rng) < 0.15f)
            {
                const float nv = u(rng);
                auto* pp = dynamic_cast<juce::RangedAudioParameter*>(prm);
                if (pp != nullptr && (pp->paramID == "inGain" || pp->paramID == "outGain" || pp->paramID.startsWith("gain"))) continue;   // they may boost, which this test forbids; tested in 3g and 3h
                prm->setValueNotifyingHost(nv);
            }
            if (structure() != lastStructure) { lastStructure = structure(); settledSamples = 0; }
            // sometimes yank the transport around too
            if (u(rng) < 0.05f) r.host.ppq = u(rng) * 400.0;
            if (u(rng) < 0.03f) r.host.bpm = 40.0 + u(rng) * 250.0;
            if (u(rng) < 0.03f) r.host.playing = !r.host.playing;

            juce::AudioBuffer<float> buf(2, c.block);
            juce::MidiBuffer midi;
            if (u(rng) < 0.1f) midi.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8) 100), (int) (u(rng) * (c.block - 1)));
            Sig original((size_t) c.block);
            for (int i = 0; i < c.block; ++i)
            {
                const float v = (u(rng) * 2.f - 1.f);
                buf.setSample(0, i, v); buf.setSample(1, i, v); original[(size_t) i] = v;
            }
            r.p.processBlock(buf, midi);
            const bool mb = r.p.apvts.getRawParameterValue("mb")->load() > 0.5f;
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < c.block; ++i)
                {
                    const float o = buf.getSample(ch, i);
                    if (!std::isfinite(o)) finite = false;
                    if (std::fabs(o) > 4.f) bounded = false;
                    if (!mb && r.p.wantedLatency() == 0 && settledSamples > (long) (0.1 * c.sr) && std::fabs(o) > std::fabs(original[(size_t) i]) * 1.000001f + 1e-9f) singleNeverLouder = false;
                }
            settledSamples += c.block;
            if (r.host.playing) r.host.ppq += (double) c.block * r.host.bpm / 60.0 / c.sr;
        }
        check(finite && bounded, fmt("%.0f Hz, blocks of %d: output always finite and below 4x full scale", c.sr, c.block));
        check(singleNeverLouder, fmt("%.0f Hz, blocks of %d: single band is never louder than its input", c.sr, c.block));
    }
}

// ---------------------------------------------------------------------------------------------
// 9b. The Live companion link: one-line UDP messages on this computer only
// ---------------------------------------------------------------------------------------------
static void testLiveLink()
{
    section("9b. Live companion link");
    using LiveLink::Message;
    check(LiveLink::parse("mvl who").kind == Message::who, "link: who");
    const auto probe = LiveLink::parse("mvl probe 123 77");
    check(probe.kind == Message::probe && probe.id == 123 && probe.samples == 77, "link: probe");
    const auto pdc = LiveLink::parse("mvl pdc 9 1048576");
    check(pdc.kind == Message::pdc && pdc.id == 9 && pdc.samples == 1048576, "link: pdc");
    check(LiveLink::parse("mvl end 0").kind == Message::end, "link: end all");
    check(LiveLink::parse("mvl pdc 9 -5").kind == Message::none && LiveLink::parse("mvl pdc 0 5").kind == Message::none &&
          LiveLink::parse("mvl pdc 9").kind == Message::none && LiveLink::parse("hello").kind == Message::none &&
          LiveLink::parse("mvl probe 9 99999999999999999999").samples <= LiveLink::maxProbeSamples &&
          LiveLink::parse("mvl probe x 5").kind == Message::none,
          "link: malformed messages are ignored and numbers are limited");

    // These need the two local ports. Skip them if something else (a real Live with MUVMNT loaded) holds them.
    juce::DatagramSocket companion(false);
    companion.setEnablePortReuse(false);
    bool bound = companion.bindToPort(LiveLink::toCompanion, "127.0.0.1");
    {
        juce::DatagramSocket probe(false);
        probe.setEnablePortReuse(false);
        bound = bound && probe.bindToPort(LiveLink::toPlugins, "127.0.0.1");
    }
    if (! bound) { std::printf("  [skip] link: the local ports are in use by another program, loopback checks not run\n"); return; }
    auto send = [](const juce::String& text) {
        juce::DatagramSocket out(false);
        out.write("127.0.0.1", LiveLink::toPlugins, text.toRawUTF8(), (int) text.getNumBytesAsUTF8());
    };
    auto receive = [&]() -> juce::String {
        char buffer[128] = {};
        if (companion.waitUntilReady(true, 1500) != 1) return {};
        juce::String from; int port = 0;
        const int n = companion.read(buffer, 127, false, from, port);
        return n > 0 ? juce::String::fromUTF8(buffer, n) : juce::String();
    };

    auto rig = std::make_unique<FreeLfoProcessor>(true, true);
    const auto id = rig->linkId();
    const auto hello = receive();
    check(hello == "mvl hello " + juce::String(id) + " 0", "link: a new instance says hello with its own latency", hello.toStdString());
    send("mvl who");
    check(receive() == hello, "link: who is answered");

    auto waitFor = [&](const std::function<bool()>& done) {
        for (int i = 0; i < 100 && ! done(); ++i) juce::Thread::sleep(10);
        return done();
    };
    send("mvl probe " + juce::String(id + 1) + " 99"); // another instance's id
    juce::Thread::sleep(100);
    check(rig->reportedLatency() == 0, "link: a probe for another instance is ignored");
    send("mvl probe " + juce::String(id) + " 99");
    check(waitFor([&] { return rig->reportedLatency() == 99; }), "link: a probe makes the instance report that latency");
    rig->updateLatency();
    check(rig->getLatencySamples() == 99 && rig->linkOwnLatency() == 0, "link: the host is told, the real latency is unchanged");
    send("mvl end " + juce::String(id));
    check(waitFor([&] { return rig->reportedLatency() == 0; }), "link: end restores the real latency");
    rig->updateLatency();
    check(rig->getLatencySamples() == 0, "link: the host is told again");

    check(rig->liveDelaySamples() == 0 && ! rig->linkHasCorrection(), "link: no correction before the companion sends one");
    send("mvl pdc " + juce::String(id) + " 256");
    check(waitFor([&] { return rig->liveDelaySamples() == 256; }), "link: the companion's correction is used");
    send("mvl pdc " + juce::String(id) + " 0");
    check(waitFor([&] { return rig->linkHasCorrection() && rig->liveDelaySamples() == 0; }), "link: a correction of zero counts");

    rig.reset();
    {
        FreeLfoProcessor other(false, true);
        check(other.liveDelaySamples() == 0, "link: outside Live nothing is opened");
    }
    check(juce::SharedResourcePointer<LiveLink::Hub>()->isListening(), "link: the hub can be recreated after the last instance left");
}

// ---------------------------------------------------------------------------------------------
// 9c. MIDI trigger: every note-on starts the curve, once, in any mode
// ---------------------------------------------------------------------------------------------
static void testMidiTrigger()
{
    section("9c. MIDI trigger");
    struct Mode { const char* name; bool hz, mb; float engine; };
    auto rigFor = [](const Mode& m, bool trigger = true) {
        auto r = std::make_unique<Rig>(48000.0, 4096);
        r->param("mode", m.hz ? 1.f : 0.f); r->param("hz", 4.f); r->param("smooth", 0.f); r->param("trigPre", 0.f);
        r->param("mb", m.mb ? 1.f : 0.f); r->param("mbEngine", m.engine);
        r->param("midiTrig", trigger ? 1.f : 0.f);
        Envelope duck; duck.points = { { 0.f, 1.f }, { 0.05f, 0.f }, { 0.6f, 1.f }, { 1.f, 1.f } };   // up at both ends, down just after the start
        r->allCurves(duck);
        return r;
    };
    // notes: (position, message)
    using Note = std::pair<int, juce::MidiMessage>;
    auto renderWith = [&](const Mode& m, int blockSize, const std::vector<Note>& notes, size_t length = 30000, bool playing = true, bool trigger = true) {
        auto r = rigFor(m, trigger);
        r->host.playing = playing;
        return r->render(dc(length, 1.f), std::vector<int> { blockSize }, {}, [&](juce::MidiBuffer& mb, int block) {
            for (const auto& n : notes)
                if (n.first / blockSize == block) mb.addEvent(n.second, n.first % blockSize);
        })[0];
    };
    const auto on = [](int at) { return Note { at, juce::MidiMessage::noteOn(1, 36, (juce::uint8) 100) }; };

    for (const Mode& m : { Mode { "Sync", false, false, 0.f }, Mode { "Hz", true, false, 0.f }, Mode { "Multiband", false, true, 0.f },
                           Mode { "Multiband Dynamic EQ", false, true, 1.f } })
    {
        const auto none = renderWith(m, 512, {});
        float calm = 0.f;
        for (size_t i = 4000; i < none.size(); ++i) calm = std::max(calm, std::fabs(none[i] - 1.f));
        check(calm < 0.02f, fmt("%s: with no notes the curve rests at full level", m.name), fmt("largest deviation %.4f", calm));

        const auto one = renderWith(m, 512, { on(9000) });
        float before = 0.f, low = 1.f;
        size_t lowAt = 0;
        for (size_t i = 4000; i < 8990; ++i) before = std::max(before, std::fabs(one[i] - 1.f));
        for (size_t i = 9000; i < 9000 + 4800; ++i) if (one[i] < low) { low = one[i]; lowAt = i; }
        check(before < 0.02f && low < 0.2f, fmt("%s: a note starts the curve", m.name), fmt("before the note off by %.3f, then down to %.3f at %zu", before, low, lowAt));
        check(std::fabs(one.back() - 1.f) < 0.02f, fmt("%s: the curve plays once and rests", m.name), fmt("last sample %.3f", one.back()));

        const auto a = renderWith(m, 64, { on(6244), on(9000), on(9300) });
        float worst = 0.f;
        for (int blockSize : { 512, 4096 })
        {
            const auto b = renderWith(m, blockSize, { on(6244), on(9000), on(9300) });
            worst = std::max(worst, maxDiff(a, b));
        }
        check(worst < 1e-4f, fmt("%s: several notes per block, any block size gives the same result", m.name), fmt("largest difference %.5f", worst));

        const auto chord = renderWith(m, 512, { on(9000), Note { 9000, juce::MidiMessage::noteOn(1, 40, (juce::uint8) 90) } });
        check(maxDiff(chord, one) < 1e-6f, fmt("%s: a chord is one hit", m.name));

        const auto off = renderWith(m, 512, { Note { 9000, juce::MidiMessage::noteOff(1, 36) }, Note { 9100, juce::MidiMessage::noteOn(1, 36, (juce::uint8) 0) } });
        float offWorst = 0.f;
        for (size_t i = 4000; i < off.size(); ++i) offWorst = std::max(offWorst, std::fabs(off[i] - 1.f));
        check(offWorst < 0.02f, fmt("%s: note-offs do nothing", m.name));

        const auto stopped = renderWith(m, 512, { on(9000) }, 30000, false);
        check(maxDiff(stopped, one) < 1e-6f, fmt("%s: it works with the transport stopped", m.name));

        const auto switchedOff = renderWith(m, 512, { on(9000) }, 30000, true, false);
        float offDip = 0.f;
        for (size_t i = 4000; i < switchedOff.size(); ++i) offDip = std::max(offDip, std::fabs(switchedOff[i] - 1.f));
        check(offDip > 0.2f, fmt("%s: with the switch off notes change nothing", m.name));
    }
    {
        Rig r(48000.0, 512);
        check(r.p.getLatencySamples() == 0, "MIDI trigger off: no latency");
        r.param("midiTrig", 1.f);
        r.p.updateLatency();
        check(r.p.getLatencySamples() == (int) std::lround(0.003 * 48000.0), "MIDI trigger on: the 3 ms Pre-duck, told to the DAW", fmt("%d samples", r.p.getLatencySamples()));
        r.param("trigPre", 0.f);
        r.p.updateLatency();
        check(r.p.getLatencySamples() == 0, "MIDI trigger with Pre-duck 0: no latency");
    }
    {
        // Linear phase: the audio comes out late, so the curve starts late with it (here a pre-duck of 0)
        Mode lin { "Linear phase", false, true, 2.f };
        const auto a = renderWith(lin, 64, { on(9000) }, 40000);
        const auto b = renderWith(lin, 4096, { on(9000) }, 40000);
        const auto none = renderWith(lin, 512, {}, 40000);
        size_t first = 0;
        for (size_t i = 6000; i < a.size(); ++i) if (a[i] < 0.8f * none[i]) { first = i; break; }
        check(maxDiff(a, b) < 1e-4f, "Linear phase: block size does not change a MIDI-triggered curve");
        check(first > 9000 + 1000, "Linear phase: the curve starts with the delayed audio, not the note", fmt("first dip at %zu", first));
    }
    {
        // A note in the very first block, before any audio has gone through: it must be delayed like any other
        Mode lin { "Linear phase", false, true, 2.f };
        const auto a = renderWith(lin, 512, { on(0) }, 20000);
        const auto none = renderWith(lin, 512, {}, 20000);
        float low = 2.f;
        size_t lowAt = 0;
        for (size_t i = 0; i < a.size(); ++i)
            if (none[i] > 0.9f && a[i] / none[i] < low) { low = a[i] / none[i]; lowAt = i; }
        check(lowAt > 3000, "Linear phase: a note in the first block is delayed with the audio", fmt("lowest point at %zu", lowAt));

        // A delayed note that is still waiting when the DAW restarts the audio must not fire afterwards
        auto r = rigFor(lin);
        r->render(dc(1024, 1.f), std::vector<int> { 512 }, {}, [](juce::MidiBuffer& mb, int block) {
            if (block == 1) mb.addEvent(juce::MidiMessage::noteOn(1, 36, (juce::uint8) 100), 400);
        });
        r->p.prepareToPlay(48000.0, 4096);
        const auto after = r->render(dc(20000, 1.f), std::vector<int> { 512 })[0];
        check(maxDiff(after, none) < 1e-4f, "a waiting note is forgotten when playback is prepared again", fmt("largest difference %.3f", maxDiff(after, none)));
    }
}

// ---------------------------------------------------------------------------------------------
// 9. Timing at 130 bpm
// ---------------------------------------------------------------------------------------------
static void testTiming()
{
    section("9. Timing: locked to the 130 bpm transport, sample accurate");
    for (int engine : { -1, 0, 1, 2 })
    {
        Rig live(44100, 512, true), reference(44100);
        for (auto* r : { &live, &reference })
        {
            r->allCurves(triangleCurve());
            r->param("mb", engine < 0 ? 0.f : 1.f);
            if (engine >= 0) r->param("mbEngine", (float) engine);
            r->param("offset", 0.125f);
            r->host.bpm = 167;
            r->host.ppq = 23.75;
        }
        live.p.linkPdc(1764); // what the companion sends
        live.host.ppq += 1764.0 * 167 / 60 / 44100;
        const auto input = noise(12000, 51);
        const auto a = live.render(input, 197), b = reference.render(input, 197);
        check(maxDiff(a[0], b[0]) < 1.e-5f && maxDiff(a[1], b[1]) < 1.e-5f &&
              live.p.getLatencySamples() == reference.p.getLatencySamples(),
              fmt("Live Sync removes 1764 upstream samples without added latency, engine %d", engine));
    }
    {
        Rig live(48000, 512, true), other;
        live.p.linkPdc(12345);
        other.p.linkPdc(12345);
        check(live.p.liveDelaySamples() == 12345 && other.p.liveDelaySamples() == 0, "PDC is ignored outside Live");
        live.param("mode", 1.f); other.param("mode", 1.f);
        const auto input = dc(4096, 1.f);
        check(live.render(input) == other.render(input), "PDC leaves free-running Hz unchanged");
        juce::MemoryBlock state;
        live.p.getStateInformation(state);
        Rig fresh(48000, 512, true);
        fresh.p.setStateInformation(state.getData(), (int) state.getSize());
        check(fresh.p.liveDelaySamples() == 0, "PDC is never part of saved state");
    }
    struct Rate { const char* name; int division; bool dotted, triplet; };
    for (auto rate : { Rate { "1/4", 5, false, false }, Rate { "1/8 triplet", 6, false, true }, Rate { "1/2 dotted", 4, true, false }, Rate { "1 bar", 3, false, false }, Rate { "1/16", 7, false, false } })
        for (double startPpq : { 0.0, 7.3 })
        {
            Rig r; r.param("smooth", 0.f); r.allCurves(triangleCurve());
            r.param("division", (float) rate.division); r.param("dotted", rate.dotted ? 1.f : 0.f); r.param("triplet", rate.triplet ? 1.f : 0.f);
            r.host.ppq = startPpq;
            const auto out = r.render(dc(48000 * 3, 1.f), 512);
            const double beats = FreeLfoProcessor::divisionBeats[(size_t) rate.division] * FreeLfoProcessor::rateModifier(rate.dotted, rate.triplet);
            const auto curve = triangleCurve();
            float worst = 0.f;
            for (size_t i = 0; i < out[0].size(); ++i)
            {
                const double ppq = startPpq + (double) i * kTestBpm / 60.0 / 48000.0;
                // the plugin reads its curve at the start of each block and then steps per sample, so compare to the same arithmetic
                const double blockStart = startPpq + (double) (i / 512 * 512) * kTestBpm / 60.0 / 48000.0;
                const double phase = blockStart / beats + (double) (i % 512) * kTestBpm / 60.0 / 48000.0 / beats;
                (void) ppq;
                worst = std::max(worst, std::fabs(out[0][i] - curve.evaluate((float) (phase - std::floor(phase)))));
            }
            check(worst < 3e-3f, fmt("%s starting at beat %.1f, 130 bpm", rate.name, startPpq), fmt("worst deviation from the exact LFO position %.5f", worst));
        }
    {
        // The LFO position only depends on the song position: same beat at a different tempo = same gain
        Rig a, b; a.param("smooth", 0.f); b.param("smooth", 0.f); a.allCurves(triangleCurve()); b.allCurves(triangleCurve());
        a.host.ppq = b.host.ppq = 12.34; a.host.bpm = 130.0; b.host.bpm = 77.0;
        const auto oa = a.render(dc(64, 1.f), 64), ob = b.render(dc(64, 1.f), 64);
        check(std::fabs(oa[0][0] - ob[0][0]) < 1e-6f, "same song position at 130 bpm and 77 bpm gives the same LFO position");
    }
    for (double sr : { 44100.0, 48000.0, 96000.0, 192000.0 })
    {
        Rig r(sr, 512); r.param("mode", 1.f); r.param("hz", 2.f); r.param("smooth", 0.f); r.allCurves(triangleCurve());
        const auto out = r.render(dc((size_t) (sr * 4), 1.f), 512);
        std::vector<double> ups;
        for (size_t i = 1; i < out[0].size(); ++i) if (out[0][i - 1] < 0.75f && out[0][i] >= 0.75f && out[0][i] > out[0][i - 1]) ups.push_back((double) i);
        double period = 0.0;
        if (ups.size() >= 3) period = (ups.back() - ups.front()) / (double) (ups.size() - 1);
        check(ups.size() >= 6 && std::fabs(period - sr / 2.0) < 1.5, fmt("Hz mode: 2 Hz at %.0f Hz sample rate", sr), fmt("period %.2f samples, expected %.2f", period, sr / 2.0));
    }
    {
        // MIDI retrigger restarts the cycle at the exact sample of the note
        Rig r; r.param("mode", 1.f); r.param("hz", 2.f); r.param("retrigger", 1.f); r.param("smooth", 0.f); r.allCurves(triangleCurve());
        const auto out = r.render(dc(24000, 1.f), std::vector<int> { 512 }, {}, [](juce::MidiBuffer& m, int block) {
            if (block == 12) m.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8) 100), 100);
        });
        const size_t note = 12 * 512 + 100;
        // The restart is sample-exact; the gain glides to the new position over a few ms so there is no click
        const size_t later = note + 1000;                      // 21 ms later the glide is over: the gain follows the restarted cycle
        const float expected = 0.5f + 0.5f * (1000.f / 24000.f) / 0.25f;
        check(out[0][note - 1] > 0.9f && std::fabs(out[0][later] - expected) < 0.01f && maxStep(out[0], note - 2, note + 400) < 0.03f,
              "MIDI note restarts the LFO at its sample, without a click (Hz mode, retrigger on)",
              fmt("gain before %.3f, 21 ms after %.3f (expected %.3f), largest step %.4f", out[0][note - 1], out[0][later], expected, maxStep(out[0], note - 2, note + 400)));
    }
    {
        // Pressing play on a spot where the curve is at 0: nothing may get through before the gain gets there.
        // The transport is stopped (the LFO free-runs), then starts at beat 0.75 (the curve's 0), and the sound starts with it.
        for (float smooth : { 0.f, 10.f })
            for (size_t blockSize : { (size_t) 64, (size_t) 512 })
            {
                Rig r; r.param("smooth", smooth); r.allCurves(triangleCurve());
                r.host.playing = false; r.host.ppq = 0.75;
                const size_t stopped = 4 * blockSize, total = stopped + 4800;
                Stereo in = dc(total, 0.f);
                for (size_t i = stopped; i < total; ++i) in[0][i] = in[1][i] = 0.5f;
                const auto out = r.render(in, (int) blockSize, [&](int b) { if ((size_t) b == stopped / blockSize) r.host.playing = true; });
                // the curve itself climbs from 0 to 2.2% in those 5 ms, so that much is right; the stopped LFO's old gain is not
                float worst = 0.f; // loudest sample in the first 5 ms of the sound
                for (size_t i = stopped; i < stopped + 240; ++i) worst = std::max(worst, std::fabs(out[0][i]));
                check(worst < 0.0125f, fmt("pressing play on a spot at 0%% lets nothing through (Smooth %.0f, %zu-sample blocks)", smooth, blockSize),
                      fmt("loudest sample in the first 5 ms %.4f of 0.5 (%.1f%%)", worst, worst / 0.5f * 100.f));
            }
        // the same in Multiband (both types): a sound across all bands starts on a spot where every curve is at 0
        for (float engine : { 0.f, 1.f })
        {
            Rig r; r.param("mb", 1.f); r.param("mbEngine", engine); r.param("smooth", 0.f); r.allCurves(triangleCurve());
            r.host.playing = false; r.host.ppq = 0.75;
            const size_t stopped = 4 * 256, total = stopped + 9600;
            Stereo in = dc(total, 0.f);
            for (size_t i = stopped; i < total; ++i) in[0][i] = in[1][i] = 0.3f * (float) std::sin(0.05 * (double) i);
            const auto out = r.render(in, 256, [&](int b) { if ((size_t) b == stopped / 256) r.host.playing = true; });
            float worst = 0.f;
            for (size_t i = stopped; i < stopped + 240; ++i) worst = std::max(worst, std::fabs(out[0][i])); // the first 5 ms
            check(worst < 0.03f, fmt("pressing play on a spot at 0%% lets nothing through (Multiband, engine %.0f)", engine),
                  fmt("loudest sample in the first 5 ms %.4f of 0.3", worst));
        }
    }
    {
        // Every note restarts the cycle, however many land in one block, so the block size never changes the result.
        // The notes at 6244, 6544 and 10300 / 11900 share a block at the larger sizes; the note-offs must do nothing.
        auto renderWith = [](int blockSize) {
            Rig r(48000.0, 4096); r.param("mode", 1.f); r.param("hz", 2.f); r.param("retrigger", 1.f); r.param("smooth", 0.f); r.allCurves(triangleCurve());
            return r.render(dc(24576, 1.f), std::vector<int> { blockSize }, {}, [blockSize](juce::MidiBuffer& m, int block) {
                auto add = [&](int at, const juce::MidiMessage& msg) { if (at / blockSize == block) m.addEvent(msg, at % blockSize); };
                for (int at : { 6244, 6544, 10300, 11900 }) add(at, juce::MidiMessage::noteOn(1, 60, (juce::uint8) 100));
                add(14000, juce::MidiMessage::noteOff(1, 60));
                add(14100, juce::MidiMessage::noteOn(1, 60, (juce::uint8) 0)); // a note-off written as velocity 0
            })[0];
        };
        const auto small = renderWith(64);
        for (int blockSize : { 512, 4096 })
        {
            const auto big = renderWith(blockSize);
            float worst = 0.f;
            for (size_t i = 0; i < small.size() && i < big.size(); ++i) worst = std::max(worst, std::fabs(small[i] - big[i]));
            check(big.size() == small.size() && worst < 1e-4f, fmt("MIDI retrigger: several notes per block, %d sample blocks match 64", blockSize),
                  fmt("largest difference %.5f", worst));
        }
        const auto big = renderWith(4096);
        // an eighth of a second (a quarter of the 2 Hz cycle) after the last note, the triangle is at its peak
        check(std::fabs(big[11900 + 6000] - 1.f) < 0.01f, "MIDI retrigger: the last note in a block sets the position",
              fmt("gain %.3f, expected 1.000", big[11900 + 6000]));
    }
}

// ---------------------------------------------------------------------------------------------
// 10. Sidechain bus, state, real-time safety, threads
// ---------------------------------------------------------------------------------------------
// 10b. Sidechain trigger: a kick in the sidechain starts the curve
// ---------------------------------------------------------------------------------------------
// A rig with the sidechain bus on; renders main + sidechain together
struct ScRig
{
    Rig r;
    bool ok = false;
    explicit ScRig(double sr = 48000.0) : r(sr)
    {
        juce::AudioProcessor::BusesLayout layout;
        layout.inputBuses = { juce::AudioChannelSet::stereo(), juce::AudioChannelSet::stereo() };
        layout.outputBuses = { juce::AudioChannelSet::stereo() };
        ok = r.p.setBusesLayout(layout);
        r.p.prepareToPlay(sr, 512);
    }
    Stereo render(const Stereo& in, const Stereo& sc, const std::vector<int>& sizes)
    {
        const size_t n = in[0].size();
        Stereo out { Sig(n), Sig(n) };
        size_t pos = 0; int bi = 0;
        while (pos < n)
        {
            const int size = (int) std::min<size_t>((size_t) sizes[(size_t) bi++ % sizes.size()], n - pos);
            juce::AudioBuffer<float> buf(4, size); juce::MidiBuffer midi;
            for (int i = 0; i < size; ++i)
                for (int ch = 0; ch < 2; ++ch) { buf.setSample(ch, i, in[(size_t) ch][pos + (size_t) i]); buf.setSample(2 + ch, i, sc[(size_t) ch][pos + (size_t) i]); }
            r.p.processBlock(buf, midi);
            for (int i = 0; i < size; ++i) for (int ch = 0; ch < 2; ++ch) out[(size_t) ch][pos + (size_t) i] = buf.getSample(ch, i);
            pos += (size_t) size;
            if (r.host.playing) r.host.ppq += (double) size * r.host.bpm / 60.0 / r.sr;
        }
        return out;
    }
};

// kicks (a 50 Hz body with a fast sweep and a click) starting at the given samples
static Stereo kicks(size_t n, const std::vector<size_t>& at, double sr, float amp = 0.9f)
{
    Stereo s { Sig(n, 0.f), Sig(n, 0.f) };
    for (size_t s0 : at)
    {
        double ph = 0.0;
        for (size_t i = 0; i < (size_t) (0.3 * sr) && s0 + i < n; ++i)
        {
            const double t = (double) i / sr;
            ph += 2.0 * 3.14159265358979323846 * (50.0 + 250.0 * std::exp(-t / 0.018)) / sr;
            const float v = amp * (float) (std::sin(ph) * std::exp(-t / 0.12) * (t < 0.0005 ? t / 0.0005 : 1.0));
            s[0][s0 + i] += v; s[1][s0 + i] += v;
        }
    }
    return s;
}

static void testPreDuckDefault()
{
    section("10c. Pre-duck is on by default (3 ms) while the trigger is on, and costs nothing while it is off");
    Rig r;
    check(r.p.apvts.getRawParameterValue("trigPre")->load() == 3.f, "the Pre-duck default is 3 ms");
    r.p.updateLatency();
    check(r.p.getLatencySamples() == 0, "trigger off: no latency");
    r.param("trigger", 1.f); r.p.updateLatency();
    check(r.p.getLatencySamples() == juce::roundToInt(0.003 * r.sr), "trigger on: 3 ms of latency, told to the DAW", fmt("%d samples", r.p.getLatencySamples()));
    r.param("trigPre", 0.f); r.p.updateLatency();
    check(r.p.getLatencySamples() == 0, "Pre-duck 0: no latency");
}

static void testSidechainTrigger()
{
    section("10b. Sidechain trigger: the kick starts the curve, with no delay of its own");
    constexpr double sr = 48000.0;
    const size_t n = (size_t) (sr * 4.2);
    std::vector<size_t> at;
    for (int k = 0; k < 5; ++k) at.push_back((size_t) (sr * (0.2 + 0.8 * k)));   // a kick every 0.8 s
    const auto sc = kicks(n, at, sr);
    Envelope ramp; ramp.points = { { 0.f, 0.f }, { 0.8f, 1.f }, { 1.f, 0.f } };   // up from 0 at the hit to 1 at 80% of the cycle (the closing drop is not played)

    auto setup = [&](ScRig& t, bool multiband, int engine = 0) {
        t.r.allCurves(ramp);
        t.r.param("mode", 1.f); t.r.param("hz", 2.f);   // one cycle takes 0.5 s
        t.r.param("trigger", 1.f); t.r.param("trigThresh", -24.f); t.r.param("trigHold", 50.f); t.r.param("trigPre", 0.f);   // Pre-duck 0: no delay, so the timing checks below see the kick as it is
        t.r.param("mb", multiband ? 1.f : 0.f); t.r.param("mbEngine", (float) engine);
        t.r.param("mbLink", 1.f);
        t.r.p.updateLatency();   // the host asks for the latency again after a change (the plugin's timer does this)
    };
    const auto in = dc(n, 1.f);

    {   // single band
        ScRig t; setup(t, false);
        const auto out = t.render(in, sc, { 512 });
        const unsigned hits = t.r.p.trigHits.load();
        check(t.ok && hits == 5, "five kicks give five hits", fmt("%u hits", hits));
        check(t.r.p.getLatencySamples() == 0, "with Pre-duck at 0 the trigger adds no latency");
        bool rests = true, ducks = true, mid = true, back = true;
        for (size_t s0 : at)
        {
            rests = rests && out[0][s0 - 100] > 0.999f;                          // before the kick: full level
            ducks = ducks && out[0][s0 + 48] < 0.08f;                              // 1 ms in: the duck has started (the cycle's start is 0)
            mid = mid && std::fabs(out[0][s0 + 9600] - 0.5f) < 0.06f;              // 0.2 s in (half of the 80% rise): half way up the ramp
            back = back && out[0][s0 + 20000] > 0.999f && out[0][s0 + 30000] > 0.999f;   // after the rise: it waits at full level, and the closing drop is never played
        }
        check(rests && ducks && mid && back, "waits at full level, ducks within 1 ms of the kick, runs once, then waits again",
              fmt("rest %d, duck %d, mid %d, back %d; at kick 0: %.3f / %.3f / %.3f / %.3f", rests, ducks, mid, back,
                  out[0][at[0] - 100], out[0][at[0] + 48], out[0][at[0] + 9600], out[0][at[0] + 30000]));
        check(std::fabs(out[0][at[0] + 9600] - out[1][at[0] + 9600]) < 1e-6f, "both channels get the same gain");

        // the result does not depend on how the host cuts the audio into blocks
        ScRig u; setup(u, false);
        const auto odd = u.render(in, sc, { 37, 100, 1, 511, 64 });
        check(maxDiff(out[0], odd[0]) < 1e-6f, "the same result with odd block sizes", fmt("max difference %g", maxDiff(out[0], odd[0])));
    }
    {   // hold-off: a second kick-like hit inside the hold-off is not a new hit
        ScRig t; setup(t, false); t.r.param("trigHold", 200.f);
        const auto twin = kicks(n, { (size_t) (sr * 0.2), (size_t) (sr * 0.2) + (size_t) (sr * 0.06) }, sr);
        t.render(in, twin, { 512 });
        check(t.r.p.trigHits.load() == 1, "a hit inside the hold-off is ignored", fmt("%u hits", t.r.p.trigHits.load()));
        ScRig q; setup(q, false); q.r.param("trigHold", 20.f);
        q.render(in, twin, { 512 });
        check(q.r.p.trigHits.load() == 2, "with a short hold-off the second one counts", fmt("%u hits", q.r.p.trigHits.load()));
    }
    {   // a roll: eight kicks 100 ms apart, each landing on the tail of the one before, are eight hits
        ScRig t; setup(t, false);
        std::vector<size_t> roll;
        for (int k = 0; k < 8; ++k) roll.push_back((size_t) (sr * (0.2 + 0.1 * k)));
        t.render(in, kicks(n, roll, sr), { 512 });
        check(t.r.p.trigHits.load() == 8, "a roll of eight kicks 100 ms apart gives eight hits", fmt("%u hits", t.r.p.trigHits.load()));
        ScRig q; setup(q, false);
        q.render(in, kicks(n, { (size_t) (sr * 0.5) }, sr, 0.9f), { 512 });
        check(q.r.p.trigHits.load() == 1, "one long kick is one hit (its rectified wobble is not a second kick)");
    }
    {   // the threshold: a kick below it does nothing, and hi-hat like highs never count
        ScRig t; setup(t, false); t.r.param("trigThresh", -6.f);
        t.render(in, kicks(n, at, sr, 0.1f), { 512 });
        check(t.r.p.trigHits.load() == 0, "a kick below the threshold does not trigger");
        ScRig h; setup(h, false);
        h.render(in, sine(n, 8000.0, sr, 0.9f), { 512 });
        check(h.r.p.trigHits.load() == 0, "a loud 8 kHz tone does not trigger (only the lows count)");
    }
    {   // off, or no sidechain connected: the plugin behaves as it always did
        ScRig on; setup(on, false);
        Rig plain; plain.allCurves(ramp); plain.param("mode", 1.f); plain.param("hz", 2.f);
        const auto expect = plain.render(in);
        Rig lonely; lonely.allCurves(ramp); lonely.param("mode", 1.f); lonely.param("hz", 2.f); lonely.param("trigger", 1.f); lonely.param("trigPre", 0.f);
        const auto got = lonely.render(in);
        check(maxDiff(got[0], expect[0]) == 0.f, "trigger on without a sidechain connected: unchanged");
        ScRig off; setup(off, false); off.r.param("trigger", 0.f);
        const auto o = off.render(in, sc, { 512 });
        check(maxDiff(o[0], expect[0]) == 0.f, "trigger off: the loud sidechain changes nothing");
    }
    for (int type : { 0, 2 })   // Multiband (Crossover) and Linear phase
    {
        ScRig t; setup(t, true, type);
        // the audio goes through the split: use a steady low tone so each band's gain shows in the level
        const auto tone = sine(n, 60.0, sr, 0.5f);
        const auto out = t.render(tone, sc, { 512 });
        const size_t late = type == 2 ? (size_t) t.r.p.getLatencySamples() : 0;
        check(t.ok && t.r.p.trigHits.load() == 5, type ? "Linear phase: five kicks give five hits" : "Multiband: five kicks give five hits");
        // level of the output around a kick, against the level far from one
        auto level = [&](size_t from, size_t len) { double a = 0; for (size_t i = from; i < from + len; ++i) a += (double) out[0][i] * out[0][i]; return std::sqrt(a / (double) len); };
        const size_t s0 = at[2];
        const double before = level(s0 + late - 2400, 1200), during = level(s0 + late + 200, 600), after = level(s0 + late + 30000, 1200);
        check(before > 0.2 && during < 0.3 * before && after > 0.2,
              type ? "Linear phase: the duck lands on the delayed kick, not before it" : "Multiband: the duck follows the kick",
              fmt("before %.3f, during %.3f, after %.3f", before, during, after));
        if (type == 2) check(t.r.p.getLatencySamples() > 0, "Linear phase keeps reporting its own latency with the trigger on");
        else check(t.r.p.getLatencySamples() == 0, "Multiband, Pre-duck 0: the trigger adds no latency");
    }
    {   // no memory is allocated on the audio thread with the trigger working (or only watching, with its panel open)
        for (int type : { 0, 1, 2 })
            for (const bool watching : { false, true })
                for (const bool editorOpen : { false, true })
                for (const float preMs : { 0.f, 8.f })
                {
                    ScRig t; setup(t, type > 0, type == 2 ? 2 : 0);
                    t.r.param("trigPre", preMs); t.r.p.updateLatency();
                    if (watching) { t.r.param("trigger", 0.f); t.r.p.trigMonitor.store(true); }
                    t.r.p.editorOpen.store(editorOpen);
                    const auto kk = kicks(512 * 8, { 100, 2100 }, sr);
                    juce::AudioBuffer<float> buf(4, 512); juce::MidiBuffer midi;
                    auto fill = [&](int blockNo) {
                        for (int i = 0; i < 512; ++i)
                        {
                            const size_t at = (size_t) ((blockNo % 8) * 512 + i);
                            buf.setSample(0, i, 0.1f); buf.setSample(1, i, 0.1f); buf.setSample(2, i, kk[0][at]); buf.setSample(3, i, kk[0][at]);
                        }
                    };
                    for (int i = 0; i < 100; ++i) { fill(i); t.r.p.processBlock(buf, midi); }
                    t_isAudioThread = true; g_allocs = 0; g_otherThreadAllocs = 0; g_countAllocs = true;
                    for (int i = 0; i < 1000; ++i) { fill(i); t.r.p.processBlock(buf, midi); }
                    g_countAllocs = false; t_isAudioThread = false;
                    check(g_allocs.load() == 0,
                          fmt("trigger %s, %s, editor %s, pre-duck %.0f ms: no allocations", watching ? "watching" : "on", type == 2 ? "Linear phase" : type ? "multiband" : "single band", editorOpen ? "open" : "closed", preMs),
                          fmt("%ld allocations", g_allocs.load()));
                    t.r.p.trigMonitor.store(false);
                }
    }
    {   // a curve whose last stretch rises (like the "Late rise" preset) plays through and rests at full level: never stuck low
        Envelope lateRise; lateRise.points = { { 0.f, 1.f }, { 0.03f, 0.f }, { 0.55f, 0.f }, { 1.f, 1.f } };
        ScRig t; setup(t, false); t.r.allCurves(lateRise);
        const auto out = t.render(in, sc, { 512 });
        bool ok = true;
        for (size_t s0 : at) ok = ok && out[0][s0 + 5000] < 0.01f && out[0][s0 + 25000] > 0.99f && out[0][s0 + 30000] > 0.999f;
        check(ok, "a curve ending in a rise plays through and then waits at full level (not stuck at the low point)");
    }
    {   // Pre-duck: the audio is delayed so the curve can start before the kick is heard
        Envelope dip; dip.points = { { 0.f, 1.f }, { 0.02f, 0.f }, { 0.1f, 1.f }, { 1.f, 1.f } };   // down to 0 after 10 ms (a 0.5 s cycle), back up by 50 ms
        auto peakOf = [](const Sig& x, size_t from, size_t len) { float m = 0.f; for (size_t i = from; i < from + len && i < x.size(); ++i) m = std::max(m, std::fabs(x[i])); return m; };
        const auto k = kicks(n, at, sr);
        for (const float preMs : { 0.f, 10.f })
        {
            ScRig t; setup(t, false); t.r.allCurves(dip); t.r.param("trigPre", preMs); t.r.p.updateLatency();
            const int pre = juce::roundToInt(preMs * 0.001 * sr);
            check(t.r.p.getLatencySamples() == pre, preMs > 0.f ? "pre-duck 10 ms: the plugin reports 480 samples of latency" : "pre-duck 0: no latency", fmt("%d samples", t.r.p.getLatencySamples()));
            const auto out = t.render(k, sc, { 512 });
            bool allOk = true; double worstRatio = 0.0, bestRatio = 1e9;
            for (size_t s0 : at)
            {
                const double heard = (double) peakOf(out[0], s0 + (size_t) pre, 120) / (double) peakOf(k[0], s0, 120);   // how much of the kick's first 2.5 ms gets through
                worstRatio = std::max(worstRatio, heard); bestRatio = std::min(bestRatio, heard);
            }
            if (preMs > 0.f) allOk = worstRatio < 0.1; else allOk = bestRatio > 0.5;
            check(allOk, preMs > 0.f ? "pre-duck 10 ms: the kick arrives into a gain that is already down (under 10% gets through)" : "pre-duck 0: the kick's start gets through (the duck starts with it)",
                  fmt("%.3f", preMs > 0.f ? worstRatio : bestRatio));
        }
        {   // odd block sizes: the same
            ScRig a1; setup(a1, false); a1.r.allCurves(dip); a1.r.param("trigPre", 10.f); a1.r.p.updateLatency();
            ScRig b1; setup(b1, false); b1.r.allCurves(dip); b1.r.param("trigPre", 10.f); b1.r.p.updateLatency();
            const auto x1 = a1.render(in, kicks(n, at, sr), { 512 }), x2 = b1.render(in, kicks(n, at, sr), { 37, 100, 1, 511, 64 });
            check(maxDiff(x1[0], x2[0]) < 1e-6f, "pre-duck: the same result with odd block sizes");
        }
        {   // bypassed: the dry sound is delayed by the same amount, so bypass never moves it in time
            ScRig t; setup(t, false); t.r.param("trigPre", 10.f); t.r.param("bypass", 1.f); t.r.p.updateLatency();
            const auto noiseIn = noise(n, 33);
            const auto out = t.render(noiseIn, kicks(n, at, sr, 0.f), { 512 });
            float worst = 0.f;
            for (size_t i = 5000; i < n; ++i) worst = std::max(worst, std::fabs(out[0][i] - noiseIn[0][i - 480]));
            check(worst < 1e-6f, "pre-duck, bypassed: the output is the input delayed by the latency, exactly", fmt("max difference %g", worst));
        }
        // trigger off: the pre-duck knob does nothing (no latency, no delay)
        { ScRig t; setup(t, false); t.r.param("trigger", 0.f); t.r.param("trigPre", 10.f); t.r.p.updateLatency();
          check(t.r.p.getLatencySamples() == 0, "pre-duck with the trigger off: no latency"); }
        // Linear phase: a pre-duck costs no extra latency, the trigger just listens earlier than the audio is delayed
        size_t linearLatency = 0;
        for (const float preMs : { 0.f, 10.f })
        {
            ScRig t; setup(t, true, 2); t.r.allCurves(dip); t.r.param("trigPre", preMs); t.r.p.updateLatency();
            const size_t D = (size_t) t.r.p.getLatencySamples();
            const auto tone = sine(n, 60.0, sr, 0.5f);
            const auto out = t.render(tone, sc, { 512 });
            auto level = [&](size_t from, size_t len) { double a = 0; for (size_t i = from; i < from + len; ++i) a += (double) out[0][i] * out[0][i]; return std::sqrt(a / (double) len); };
            const size_t s0 = at[2];
            const double before = level(s0 + D - 2400, 1200), atKick = level(s0 + D, 100);
            if (preMs == 0.f) linearLatency = D;
            else check(linearLatency > 0 && D == linearLatency, "Linear phase: Pre-duck adds no latency",
                       fmt("without %zu samples, with %zu", linearLatency, D));
            check(preMs > 0.f ? atKick < 0.15 * before : atKick > 0.3 * before,
                  preMs > 0.f ? "Linear phase, pre-duck 10 ms: the sound is already down when the kick arrives" : "Linear phase, pre-duck 0: the duck starts with the kick",
                  fmt("before %.3f, at the kick %.3f", before, atKick));
        }
    }
    {   // a point pinned to the kick line follows Pre-duck and the cycle length
        Envelope pin; pin.points = { { 0.f, 1.f }, { 0.5f, 0.f }, { 1.f, 1.f } };
        pin.points[1].kick = true;
        ScRig t; setup(t, false); t.r.allCurves(pin);
        auto pinX = [&] { for (const auto& pt : t.r.p.getEnvelope(0).points) if (pt.kick) return pt.x; return -1.f; };
        t.r.param("mode", 1.f); t.r.param("hz", 8.f); t.r.param("trigPre", 10.f);
        { juce::AudioBuffer<float> b(4, 512); juce::MidiBuffer m; t.r.p.processBlock(b, m); }
        check(std::fabs(pinX() - 0.08f) < 0.002f, "pinned point: 10 ms at 8 Hz sits at 0.08 of the cycle", fmt("%.4f", pinX()));
        t.r.param("hz", 4.f);
        { juce::AudioBuffer<float> b(4, 512); juce::MidiBuffer m; t.r.p.processBlock(b, m); }
        check(std::fabs(pinX() - 0.04f) < 0.002f, "pinned point: at 4 Hz it moves to 0.04", fmt("%.4f", pinX()));
        t.r.param("trigPre", 0.f);
        check(std::fabs(pinX() - 0.002f) < 0.0005f, "pinned point: with Pre-duck at 0 it stops at the left edge", fmt("%.4f", pinX()));
        t.r.param("trigPre", 10.f);
        const float before = pinX();
        t.r.param("trigger", 0.f); t.r.param("trigPre", 20.f);
        check(pinX() == before, "pinned point: stays put while the trigger is off");
    }
    {   // the playhead waits (resting) until a kick, runs during the curve, rests again after it
        ScRig t; setup(t, false); t.r.allCurves(ramp);
        t.r.param("mode", 1.f); t.r.param("hz", 2.f);
        const size_t m = 48000 * 2;
        const auto k = kicks(m, { 4800 }, sr);
        auto state = [&](size_t upTo) { ScRig u; setup(u, false); u.r.allCurves(ramp); u.r.param("mode", 1.f); u.r.param("hz", 2.f);
            const auto kk = kicks(upTo, { 4800 }, sr); Stereo in { Sig(upTo, 1.f), Sig(upTo, 1.f) };
            u.render(in, kk, { 512 }); return u.r.p.uiResting[0].load(); };
        (void) k;
        check(state(2400) && ! state(7200) && state(40000), "playhead: resting before the kick, moving during the curve, resting after it");
    }
    {   // a 44.1 kHz host works the same
        ScRig t(44100.0); t.r.allCurves(ramp); t.r.param("mode", 1.f); t.r.param("hz", 2.f); t.r.param("trigger", 1.f);
        const size_t m = 44100 * 2;
        const auto k = kicks(m, { 4410 }, 44100.0);
        const auto out = t.render(dc(m, 1.f), k, { 512 });
        check(t.r.p.trigHits.load() == 1 && out[0][4410 + 44] < 0.08f && out[0][4410 - 50] > 0.999f, "44.1 kHz: the duck starts within 1 ms of the kick");
    }
}

// ---------------------------------------------------------------------------------------------
static void testSidechainBus()
{
    section("10. The sidechain input is for display only: it never leaks into the output");
    for (int type : { 0, 1, 2 })
    {
        const bool multiband = type > 0;
        const float engine = type == 2 ? 1.f : 0.f;
        const auto a = noise(48000, 14), b = noise(48000, 15, 1.0f);
        Rig plain; plain.param("mb", multiband ? 1.f : 0.f); plain.param("mbEngine", engine);
        const auto expect = plain.render(a);

        Rig r; r.param("mb", multiband ? 1.f : 0.f); r.param("mbEngine", engine);
        r.p.editorOpen.store(true);   // the display analysis (incl. the kick split in Multiband) must not touch the audio either
        juce::AudioProcessor::BusesLayout layout;
        layout.inputBuses = { juce::AudioChannelSet::stereo(), juce::AudioChannelSet::stereo() };
        layout.outputBuses = { juce::AudioChannelSet::stereo() };
        const bool accepted = r.p.setBusesLayout(layout);
        r.p.prepareToPlay(48000.0, 512);
        Stereo out { Sig(48000), Sig(48000) };
        if (accepted)
            for (int pos = 0; pos < 48000; pos += 512)
            {
                const int size = std::min(512, 48000 - pos);
                juce::AudioBuffer<float> buf(4, size); juce::MidiBuffer midi;
                for (int i = 0; i < size; ++i)
                {
                    buf.setSample(0, i, a[0][(size_t) (pos + i)]); buf.setSample(1, i, a[1][(size_t) (pos + i)]);
                    buf.setSample(2, i, b[0][(size_t) (pos + i)]); buf.setSample(3, i, b[1][(size_t) (pos + i)]);
                }
                r.p.processBlock(buf, midi);
                for (int i = 0; i < size; ++i) { out[0][(size_t) (pos + i)] = buf.getSample(0, i); out[1][(size_t) (pos + i)] = buf.getSample(1, i); }
                r.host.ppq += (double) size * kTestBpm / 60.0 / 48000.0;
            }
        check(accepted && maxDiff(out[0], expect[0]) == 0.f && maxDiff(out[1], expect[1]) == 0.f,
              type == 2 ? "multiband Dynamic EQ: output identical with and without a loud sidechain" : multiband ? "multiband: output identical with and without a loud sidechain" : "single band: output identical with and without a loud sidechain");
    }
}

static void testState()
{
    section("11. Saving and loading a project restores everything");
    Rig a;
    std::mt19937 rng(5);
    std::uniform_real_distribution<float> u(0.f, 1.f);
    for (auto* prm : a.p.getParameters()) prm->setValueNotifyingHost(u(rng));
    a.param("mb", 1.f);
    Envelope e; e.points = { { 0.f, 0.3f }, { 0.4f, 0.9f, -0.1f, 0.1f, 0.1f, 0.f, 0.3f, 0.4f }, { 1.f, 0.3f } };
    for (int s = 0; s < FreeLfoProcessor::numSlots; ++s) { a.p.setEnvelope(e, s); e.points[1].x += 0.05f; }
    juce::MemoryBlock block;
    a.p.getStateInformation(block);

    Rig b;
    b.p.setStateInformation(block.getData(), (int) block.getSize());
    const auto in = noise(48000, 16);
    const auto oa = a.render(in), ob = b.render(in);
    bool curvesMatch = true;
    for (int s = 0; s < FreeLfoProcessor::numSlots; ++s) curvesMatch = curvesMatch && a.p.getEnvelope(s).serialize() == b.p.getEnvelope(s).serialize();
    check(curvesMatch, "all four curves restored exactly");
    check(maxDiff(oa[0], ob[0]) == 0.f && maxDiff(oa[1], ob[1]) == 0.f, "a restored instance sounds identical to the original");
}

static void testPointLimitState()
{
    section("11b. Saved projects and the 64-point limit");
    auto many = [](int n) {
        Envelope m; m.points.clear();
        for (int i = 0; i < n; ++i) m.points.push_back({ (float) i / (float) (n - 1), i % 2 == 0 ? 0.2f : 0.8f });
        m.normalize();
        return m;
    };
    {
        Rig a; for (int s = 0; s < FreeLfoProcessor::numSlots; ++s) a.p.setEnvelope(many(150), s);
        juce::MemoryBlock block; a.p.getStateInformation(block);
        Rig b; b.p.setStateInformation(block.getData(), (int) block.getSize());
        bool same = true;
        for (int s = 0; s < FreeLfoProcessor::numSlots; ++s) same = same && b.p.getEnvelope(s).serialize() == many(150).serialize();
        const auto in = noise(48000, 51);
        const auto oa = a.render(in), ob = b.render(in);
        check(same && maxDiff(oa[0], ob[0]) == 0.f, "a project with 150 points per curve loads unchanged and sounds the same");
    }
    {
        Rig a; for (int s = 0; s < FreeLfoProcessor::numSlots; ++s) a.p.setEnvelope(many(2000), s);
        juce::MemoryBlock block; a.p.getStateInformation(block);
        Rig b; b.p.setEnvelope(many(7), 0); b.p.setStateInformation(block.getData(), (int) block.getSize());
        bool defaults = b.p.getEnvelope(0).serialize() == Envelope().serialize();
        for (int band = 0; band < 3; ++band) { Envelope d; d.resetToBandPump(band); defaults = defaults && b.p.getEnvelope(band + 1).serialize() == d.serialize(); }
        check(defaults, "damaged data (over 512 points) falls back to each curve's own default");
    }
}

// A kick on the sidechain, locked to the transport: the whole path from the audio to a fitted curve and back to audio.
static void testCurveFromKick()
{
    section("11d. Curve from kick (sidechain)");
    using kickfit::Status;
    constexpr int bs = 256;
    const double sr = 48000.0, beat = 60.0 / kTestBpm;
    struct KickRig
    {
        Rig r;
        long t = 0;
        bool sidechainOk = false;
        KickRig()
        {
            juce::AudioProcessor::BusesLayout layout;
            layout.inputBuses = { juce::AudioChannelSet::stereo(), juce::AudioChannelSet::stereo() };
            layout.outputBuses = { juce::AudioChannelSet::stereo() };
            sidechainOk = r.p.setBusesLayout(layout);
            r.p.prepareToPlay(48000.0, 512);
        }
        bool plucks = false;   // false: a constant 0.5 signal; true: a plucked 220 Hz tone on every 16th
        bool lateOnly = false; // the sound stays nearly silent through the first half of each beat
        // plays `seconds` of that signal with a kick on every beat of the sidechain; returns the output
        Sig play(double seconds, float kickLevel = 0.9f)
        {
            Sig out;
            const double beatSeconds = 60.0 / kTestBpm;
            for (int done = 0; done < (int) (seconds * 48000.0); done += bs)
            {
                juce::AudioBuffer<float> buf(4, bs);
                juce::MidiBuffer midi;
                for (int i = 0; i < bs; ++i, ++t)
                {
                    const double into = std::fmod((double) t / 48000.0, beatSeconds);
                    const float k = kickLevel * (float) (std::sin(2.0 * juce::MathConstants<double>::pi * (50.0 * into + 2.4 * (1.0 - std::exp(-into / 0.02)))) * std::exp(-into / 0.09));
                    const float in = plucks ? (float) (0.5 * std::sin(2.0 * juce::MathConstants<double>::pi * 220.0 * (double) t / 48000.0)
                                                       * std::exp(-std::fmod(into, beatSeconds / 4.0) / 0.05))
                                            : (lateOnly && into < 0.5 * beatSeconds ? 0.05f : 0.5f);
                    buf.setSample(0, i, in); buf.setSample(1, i, in); buf.setSample(2, i, k); buf.setSample(3, i, k);
                }
                r.p.processBlock(buf, midi);
                for (int i = 0; i < bs; ++i) out.push_back(buf.getSample(0, i));
                r.host.ppq += (double) bs * kTestBpm / 60.0 / 48000.0;
            }
            return out;
        }
    };
    auto curves = [](FreeLfoProcessor& p) { std::string s; for (int k = 0; k < FreeLfoProcessor::numSlots; ++k) s += p.getEnvelope(k).serialize() + "|"; return s; };
    auto status = [](FreeLfoProcessor& p, int slot) { return p.fitCurveToKick(slot).status; };
    {   // undo and redo bring the Pre-duck line back
        KickRig k;
        k.r.param("trigger", 1.f); k.r.param("trigPre", 0.f);
        auto pre = [&] { return k.r.p.apvts.getRawParameterValue("trigPre")->load(); };
        auto before = k.r.p.captureUndoState(); before.preMs = pre();
        k.r.param("trigPre", 12.f);
        k.r.p.pushUndo(std::move(before));
        check(k.r.p.undo() && std::fabs(pre()) < 1e-3f, "undo puts the Pre-duck line back", fmt("%.2f ms", pre()));
        check(k.r.p.redo() && std::fabs(pre() - 12.f) < 1e-2f, "redo moves it forward again", fmt("%.2f ms", pre()));
    }
    {   // with the sidechain trigger: up at both ends, down on the kick line, pinned there
        for (const float preMs : { 0.f, 10.f })
            for (auto style : { kickfit::Style::safe, kickfit::Style::precise })
            {
                KickRig k;
                k.r.p.editorOpen.store(true);
                k.r.param("trigger", 1.f); k.r.param("trigPre", preMs); k.r.p.updateLatency();
                k.r.host.playing = true;
                k.play(8.0 * beat);
                const auto result = k.r.p.fitCurveToKick(0, style);
                const auto curve = k.r.p.getEnvelope(0);
                const char* what = style == kickfit::Style::safe ? "Simple" : "Detailed";
                if (result.status != Status::ok) { check(false, fmt("trigger on, Pre-duck %.0f ms, %s: a curve is made", preMs, what), fmt("status %d", (int) result.status)); continue; }
                const auto& pts = curve.points;
                int pinned = 0; float pinnedX = -1.f, pinnedY = -1.f;
                for (const auto& q : pts) if (q.kick) { ++pinned; pinnedX = q.x; pinnedY = q.y; }
                const float wantX = preMs * 0.001f / (float) beat;
                const bool ends = pts.front().y == 1.f && pts.back().y == 1.f;
                const bool down = preMs > 0.f ? (pinned == 1 && std::fabs(pinnedX - wantX) < 1e-4f && pinnedY == 0.f)
                                              : (pinned == 0 && pts.size() > 2 && pts[1].y == 0.f && pts[1].x < 0.01f);
                check(ends && down, fmt("trigger on, Pre-duck %.0f ms, %s: starts and ends at full level, down to 0%% on the kick line", preMs, what),
                      fmt("first %.2f, last %.2f, %d pinned at %.4f (want %.4f), %zu points", pts.front().y, pts.back().y, pinned, pinnedX, wantX, pts.size()));
                if (preMs > 0.f) check(curve.evaluate(wantX * 0.25f) > 0.8f && curve.evaluate(wantX * 0.75f) < 0.2f, fmt("trigger on, Pre-duck %.0f ms, %s: the way down is an S, easing out of full level and into 0%%", preMs, what),
                                       fmt("%.2f a quarter of the way, %.2f three quarters", curve.evaluate(wantX * 0.25f), curve.evaluate(wantX * 0.75f)));
                check(curve.evaluate(0.5f) > 0.5f || curve.evaluate(0.8f) > 0.5f, fmt("trigger on, Pre-duck %.0f ms, %s: the sound is back up before the end", preMs, what));
            }
        KickRig off; off.r.p.editorOpen.store(true); off.r.host.playing = true; off.play(8.0 * beat);
        const auto result = off.r.p.fitCurveToKick(0, kickfit::Style::safe);
        bool pinned = false; for (const auto& q : off.r.p.getEnvelope(0).points) pinned = pinned || q.kick;
        check(result.status == Status::ok && ! pinned, "trigger off: the fit is the same as before (nothing pinned)");
    }
    {   // Detailed fits to the loudest of the sound's last four cycles, and never to cycles from before a settings change
        for (int slot : { 0, 1 })
        {
            // how far Detailed opens early in the cycle, while the kick is still loud
            auto opening = [&](const std::function<void(KickRig&)>& history) {
                KickRig k;
                k.r.p.editorOpen.store(true);
                if (slot > 0) { k.r.param("mb", 1.f); k.r.param("xLow", 400.f); }
                history(k);
                const auto result = k.r.p.fitCurveToKick(slot, kickfit::Style::precise);
                return result.status == Status::ok ? result.curve.evaluate(0.16f) : -1.f;
            };
            auto play = [&](KickRig& k, double beats, bool late) { k.lateOnly = late; k.play(beats * beat); };
            const float full = opening([&](KickRig& k) { play(k, 6.0, false); });
            const float lateAlone = opening([&](KickRig& k) { play(k, 6.0, true); });
            const float remembered = opening([&](KickRig& k) { play(k, 4.0, false); play(k, 2.0, true); });
            const float forgotten = opening([&](KickRig& k) { play(k, 4.0, false); play(k, 5.3, true); });
            const float afterChange = opening([&](KickRig& k) {
                play(k, 5.0, false);
                k.r.param("offset", 0.5f); k.r.param("offsetL", 0.5f); k.r.param("offsetM", 0.5f); k.play(0.05);
                k.r.param("offset", 0.f); k.r.param("offsetL", 0.f); k.r.param("offsetM", 0.f); play(k, 1.4, true);
            });
            const char* where = slot > 0 ? "Multiband" : "Full Band";
            const auto detail = fmt("opens to: full %.2f, late %.2f, 2 beats after %.2f, 5 after %.2f, after a change %.2f", full, lateAlone, remembered, forgotten, afterChange);
            if (slot == 0)
            {
                check(full >= 0.f && lateAlone > full + 0.2f, fmt("%s: a sound that comes in late leaves Detailed more room", where), detail);
                check(std::fabs(remembered - full) < 0.05f, fmt("%s: beats from just before still count", where), detail);
                check(std::fabs(forgotten - lateAlone) < 0.05f, fmt("%s: after four cycles they are forgotten", where), detail);
                check(std::fabs(afterChange - lateAlone) < 0.08f, fmt("%s: nothing from before a settings change is used", where), detail);
            }
            else // the band split smears the test signal, so only what must hold for any signal is checked
                check(full >= 0.f && remembered <= forgotten + 0.01f && std::fabs(forgotten - lateAlone) < 0.08f && std::fabs(afterChange - lateAlone) < 0.1f,
                      fmt("%s: the same history rules per band", where), detail);
        }
    }


    {
        Rig plain;
        plain.p.editorOpen.store(true);
        plain.render(noise(48000, 3));
        check(status(plain.p, 0) == Status::noSidechain, "without a sidechain it says so and changes nothing");
    }

    for (float offset : { 0.f, 0.25f })
    {
        KickRig k;
        k.r.param("offset", offset);
        k.r.p.editorOpen.store(true);
        const auto before = curves(k.r.p);
        k.play(beat * 0.5);
        const bool early = status(k.r.p, 0) == Status::notReady && curves(k.r.p) == before;
        k.play(beat * 2.0);
        const auto res = k.r.p.fitCurveToKick(0);
        const bool made = k.sidechainOk && res.status == Status::ok && curves(k.r.p) != before;
        check(early && made, fmt("offset %.2f: refused before one full cycle, fits after", offset), fmt("%d points", (int) res.curve.points.size()));

        // the point of it all: a steady signal is now ducked while the kick hits and back at full level before the next one
        k.play(beat * 3.0);
        const long startT = k.t;
        const auto out = k.play(beat * 4.0);
        float onHit = 0.f, between = 1.f;
        for (size_t i = 0; i < out.size(); ++i)
        {
            const double into = std::fmod((double) (startT + (long) i) / sr, beat);
            if (into > 0.005 && into < 0.025) onHit = std::max(onHit, std::fabs(out[i]));
            if (into > 0.75 * beat && into < 0.90 * beat) between = std::min(between, std::fabs(out[i]));
        }
        check(onHit < 0.05f && between > 0.47f, fmt("offset %.2f: the output ducks on the kick and recovers", offset),
              fmt("0.5 in: at most %.3f on the hit, at least %.3f between hits", onHit, between));
        k.r.p.undo();
        check(curves(k.r.p) == before, fmt("offset %.2f: one undo brings the old curve back", offset));
    }

    // Simple and Detailed at full depth (the usual setting) and at low depth, heard through the plugin
    for (float depth : { 1.f, 0.25f })
        for (bool plucks : { false, true })
        {
            double kept[2] = {};
            for (int style = 0; style < 2; ++style)
            {
                KickRig k;
                k.plucks = plucks;
                k.r.param("depth", depth);
                k.r.p.editorOpen.store(true);
                k.play(beat * 3.0);
                const auto res = k.r.p.fitCurveToKick(0, style == 0 ? kickfit::Style::safe : kickfit::Style::precise);
                k.play(beat * 3.0);
                const long startT = k.t;
                const auto out = k.play(beat * 8.0);
                double energy = 0.0, full = 0.0;
                float onHit = 0.f;
                for (size_t i = 0; i < out.size(); ++i)
                {
                    const double sec = (double) (startT + (long) i) / sr, into = std::fmod(sec, beat);
                    const double in = plucks ? 0.5 * std::sin(2.0 * juce::MathConstants<double>::pi * 220.0 * sec) * std::exp(-std::fmod(into, beat / 4.0) / 0.05) : 0.5;
                    energy += (double) out[i] * out[i];
                    full += in * in;
                    if (into > 0.004 && into < 0.012) onHit = std::max(onHit, std::fabs(out[i]));
                }
                kept[style] = 100.0 * energy / full;
                // on the kick's loudest moment the gain is 1 - depth
                const float expected = 0.5f * (1.f - depth);
                const char* name = style == 0 ? "Simple" : "Detailed";
                check(res.status == Status::ok && onHit < expected + 0.04f && (plucks || onHit > expected - 0.01f),
                      fmt("%s, depth %.2f, %s: ducked by the depth on the hit", name, depth, plucks ? "plucked bass" : "steady signal"),
                      fmt("%d points, peak on the hit %.3f (expected about %.3f), %.0f%% of the energy kept", (int) res.curve.points.size(), onHit, expected, kept[style]));
            }
            check(plucks ? kept[1] > kept[0] + (depth > 0.5f ? 5.0 : 1.0) : kept[1] > kept[0] - 3.0,
                  fmt("depth %.2f, %s: Detailed keeps %s", depth, plucks ? "plucked bass" : "steady signal", plucks ? "more of the sound than Simple" : "about as much as Simple or more"),
                  fmt("Simple %.0f%%, Detailed %.0f%%", kept[0], kept[1]));
        }

    {
        KickRig k;
        k.r.p.editorOpen.store(true);
        k.play(beat * 3.0);
        k.r.host.playing = false;
        k.play(beat * 3.0, 0.f);
        const bool kept = status(k.r.p, 0) == Status::ok;
        k.r.param("division", 4.f);
        k.play(0.05, 0.f);
        const bool notAtNewRate = status(k.r.p, 0) == Status::notReady;
        check(kept && notAtNewRate, "stopped: Auto Curve still reads the last cycle, but not after a rate change");
    }
    {
        KickRig k;
        k.r.p.editorOpen.store(true);
        k.play(beat * 3.0);
        k.r.param("division", 4.f); // half-length cycles: what was recorded no longer matches
        k.play(0.05);
        const bool stale = status(k.r.p, 0) == Status::notReady;
        k.r.param("division", 5.f);
        k.play(beat * 3.0);
        check(stale && status(k.r.p, 0) == Status::ok, "after a rate change it waits for a new full cycle");
        k.r.p.editorOpen.store(false);
        k.play(0.1);
        k.r.p.editorOpen.store(true);
        check(status(k.r.p, 0) == Status::notReady, "nothing recorded while the window was closed is trusted");
        k.play(beat * 3.0, 0.f);
        const auto before = curves(k.r.p);
        check(status(k.r.p, 0) == Status::quiet && curves(k.r.p) == before, "a silent sidechain is reported and changes nothing");
        k.r.param("division", 3.f); // one bar: four kicks
        k.play(beat * 9.0);
        const auto res = k.r.p.fitCurveToKick(0);
        check(res.status == Status::severalHits && res.hits == 4 && curves(k.r.p) == before, "four kicks in one cycle are counted and refused", fmt("%d hits", res.hits));
        k.r.param("division", 4.f); // half a bar: two kicks, which Detailed can follow
        k.play(beat * 5.0);
        const auto simple = k.r.p.fitCurveToKick(0);
        const auto two = k.r.p.fitCurveToKick(0, kickfit::Style::precise);
        const auto& e = two.curve;
        check(simple.status == Status::severalHits && two.status == Status::ok && two.hits == 2 && e.points.size() <= 16
              && e.evaluate(0.02f) < 0.2f && e.evaluate(0.40f) > e.evaluate(0.52f) + 0.3f && e.evaluate(0.9f) > e.evaluate(0.52f) + 0.3f,
              "two kicks in one cycle: Simple refuses, Detailed ducks both",
              fmt("%d points; open %.2f on the first, %.2f between, %.2f on the second, %.2f after", (int) e.points.size(), e.evaluate(0.02f), e.evaluate(0.40f), e.evaluate(0.52f), e.evaluate(0.9f)));
    }

    for (float engine : { 0.f, 1.f })
    {
        KickRig k;
        k.r.param("mb", 1.f); k.r.param("mbEngine", engine);
        k.r.p.editorOpen.store(true);
        k.play(beat * 4.0);
        const auto before = curves(k.r.p);
        k.r.p.refreshBandKick();
        {   // the band's part has no delay: slid against the whole kick, the low band matches it best where it is
            auto miss = [&](int shift) {
                double sum = 0.0;
                for (int i = 8; i < FreeLfoProcessor::waveBins - 8; ++i)
                    for (const auto* pair : { &k.r.p.bandScMax, &k.r.p.bandScMin })
                    {
                        const auto& full = pair == &k.r.p.bandScMax ? k.r.p.fullScMax : k.r.p.fullScMin;
                        const double d = (*pair)[0][(size_t) (i + shift)].load() - full[0][(size_t) i].load();
                        sum += d * d;
                    }
                return sum;
            };
            int best = 0;
            for (int shift = -8; shift <= 8; ++shift) if (miss(shift) < miss(best)) best = shift;
            check(best == 0, fmt("multiband %s: the low band's picture of the kick is not late", engine > 0.5f ? "Dynamic EQ" : "Crossover"), fmt("best fit %d slices off", best));
        }
        {   // the "whole kick" view: unfiltered in every band, while each band's own part stays filtered
            auto loudest = [](const auto& mx) { float m = 0.f; for (auto& v : mx) m = std::max(m, v.load()); return m; };
            const float whole = loudest(k.r.p.fullScMax[2]);
            check(whole > 0.8f && loudest(k.r.p.fullScMax[0]) > 0.8f && loudest(k.r.p.bandScMax[2]) < 0.3f * whole,
                  fmt("multiband %s: the whole kick is recorded unfiltered beside each band's part", engine > 0.5f ? "Dynamic EQ" : "Crossover"),
                  fmt("whole %.2f, high band's part %.3f", whole, loudest(k.r.p.bandScMax[2])));
        }
        const auto low = k.r.p.fitCurveToKick(1);
        const bool onlyLow = low.status == Status::ok && k.r.p.getEnvelope(0).serialize() + "|" == before.substr(0, k.r.p.getEnvelope(0).serialize().size() + 1)
                             && k.r.p.getEnvelope(1).evaluate(0.01f) < 0.05f;
        const auto afterLow = curves(k.r.p);
        const auto high = k.r.p.fitCurveToKick(3);
        const char* type = engine > 0.5f ? "Dynamic EQ" : "Crossover";
        check(onlyLow, fmt("multiband %s: the low band gets a curve from the kick's lows", type));
        check(high.status == Status::bandQuiet && curves(k.r.p) == afterLow, fmt("multiband %s: a band with hardly any kick is left alone", type));
        check(status(k.r.p, 0) == Status::notReady, fmt("multiband %s: the single curve has no recording", type));
    }
}

// Linked multiband controls drive one band's parameter: the DAW must hear it called "All Bands ...".
static void testLinkedNames()
{
    section("11e. Linked multiband controls are named \"All Bands\" for the DAW");
    Rig r;
    struct Listener : juce::AudioProcessorListener
    {
        int renames = 0;
        void audioProcessorParameterChanged(juce::AudioProcessor*, int, float) override {}
        void audioProcessorChanged(juce::AudioProcessor*, const ChangeDetails& d) override { if (d.parameterInfoChanged) ++renames; }
    } listener;
    r.p.addListener(&listener);
    auto name = [&r](const char* id) { return r.p.apvts.getParameter(id)->getName(128); };
    auto expect = [&](const char* what, std::initializer_list<std::pair<const char*, const char*>> wanted) {
        bool good = true;
        juce::String got;
        for (const auto& w : wanted) { good = good && name(w.first) == w.second; got << name(w.first) << "; "; }
        check(good, what, got.toStdString());
    };

    r.param("mbLink", 0.f);
    r.p.refreshParameterNames();
    listener.renames = 0;
    expect("nothing linked: every parameter is named after its band",
           { { "depthL", "Low Depth" }, { "depthM", "Mid Depth" }, { "depthH", "High Depth" }, { "divM", "Mid Rate" } });
    r.param("linkDepth", 1.f);
    r.p.refreshParameterNames();
    expect("Depth linked, 3 bands: the Mid parameter is All Bands Depth, nothing else changes",
           { { "depthM", "All Bands Depth" }, { "depthL", "Low Depth" }, { "smoothM", "Mid Smooth (ms)" }, { "divM", "Mid Rate" } });
    const bool told = listener.renames == 1;
    r.p.refreshParameterNames();
    check(told && listener.renames == 1, "the DAW is told once per change", fmt("%d notices", listener.renames));
    r.param("mbBands", 0.f);
    r.p.refreshParameterNames();
    expect("Depth linked, 2 bands: the Low parameter is the shared one", { { "depthL", "All Bands Depth" }, { "depthM", "Mid Depth" } });
    r.param("mbBands", 1.f);
    r.param("mbLink", 1.f); r.param("linkSmooth", 1.f); r.param("linkOffset", 1.f);
    r.p.refreshParameterNames();
    expect("everything linked: rate, mode, dotted, triplet, Hz, smooth and offset too",
           { { "divM", "All Bands Rate" }, { "modeM", "All Bands Mode" }, { "dotM", "All Bands Dotted" }, { "tripM", "All Bands Triplet" },
             { "hzM", "All Bands Frequency" }, { "smoothM", "All Bands Smooth (ms)" }, { "offsetM", "All Bands Phase Offset" }, { "divL", "Low Rate" } });
    r.param("mbLink", 0.f); r.param("linkDepth", 0.f); r.param("linkSmooth", 0.f); r.param("linkOffset", 0.f);
    listener.renames = 0;
    r.p.refreshParameterNames();
    expect("unlinking brings the band names back", { { "depthM", "Mid Depth" }, { "divM", "Mid Rate" } });
    r.param("mbBands", 0.f);
    r.p.refreshParameterNames();
    check(listener.renames == 1, "with nothing linked, changing the band count sends no notice", fmt("%d notices", listener.renames));
    r.p.removeListener(&listener);
}

static void testBadValues()
{
    section("11c. A setting or curve that turns into NaN / Inf never breaks the audio, or leaves it broken");
    const auto in = noise(24000, 61);
    auto allOk = [](const Stereo& s) { return allFinite(s[0]) && allFinite(s[1]) && maxAbs(s[0]) < 400.f && maxAbs(s[1]) < 400.f; };
    const float bad[] = { std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(), -std::numeric_limits<float>::infinity() };
    struct Mode { const char* name; float mb, engine, hz; };
    const Mode modes[] = { { "single band", 0.f, 0.f, 0.f }, { "single band, Hz", 0.f, 0.f, 1.f }, { "multiband crossover", 1.f, 0.f, 0.f },
                           { "multiband Dynamic EQ", 1.f, 1.f, 0.f }, { "multiband, Hz, unlinked", 1.f, 0.f, 1.f } };
    for (const auto& m : modes)
    {
        std::string broke, stuck;
        Rig probe;
        for (auto* prm : probe.p.getParameters())
        {
            auto* ranged = dynamic_cast<juce::AudioParameterFloat*>(prm);
            if (ranged == nullptr) continue;
            const auto id = ranged->paramID;
            for (float v : bad)
            {
                Rig r;
                r.param("mb", m.mb); r.param("mbEngine", m.engine); r.param("mode", m.hz); r.param("smooth", 5.f);
                for (const char* sfx : { "L", "M", "H" }) { r.param((juce::String("mode") + sfx).toRawUTF8(), m.hz); r.param((juce::String("smooth") + sfx).toRawUTF8(), 5.f); }
                if (m.hz > 0.f) r.param("mbLink", 0.f);
                r.render(in);
                auto* raw = r.p.apvts.getRawParameterValue(id);
                const float good = raw->load();
                raw->store(v);   // however it got there: typed text, damaged project data, a misbehaving host
                if (!allOk(r.render(in))) broke += " " + id.toStdString();
                raw->store(good);
                r.render(in);
                if (!allOk(r.render(in))) stuck += " " + id.toStdString();
            }
        }
        check(broke.empty(), fmt("%s: output stays valid while any one setting is NaN / Inf", m.name), broke);
        check(stuck.empty(), fmt("%s: and is valid again once the setting is", m.name), stuck);
    }
    {
        Envelope loaded = Envelope::deserialize("0,nan,0,0,0,0;0.5,inf,nan,0,0,nan;nan,1,0,nan,0,0,0,nan;1,nan,0,0,0,0;");
        bool finite = true;
        for (const auto& pt : loaded.points)
            for (float v : { pt.x, pt.y, pt.inDx, pt.inDy, pt.outDx, pt.outDy, pt.bend, pt.bendX }) finite = finite && std::isfinite(v);
        Rig r; r.p.setEnvelope(loaded, 0);
        check(finite && allOk(r.render(in)), "curve text containing nan / inf (pasted, or in a damaged project) gives a valid curve");
    }
    {
        Rig a; juce::MemoryBlock block; a.p.getStateInformation(block);
        auto xml = juce::AudioProcessor::getXmlFromBinary(block.getData(), (int) block.getSize());
        for (auto* node : xml->getChildIterator())
            if (node->hasAttribute("value")) node->setAttribute("value", "nan");
        juce::MemoryBlock damaged; juce::AudioProcessor::copyXmlToBinary(*xml, damaged);
        Rig b; b.p.setStateInformation(damaged.getData(), (int) damaged.getSize());
        bool finiteParams = true;
        for (auto* prm : b.p.getParameters()) finiteParams = finiteParams && std::isfinite(prm->getValue());
        check(finiteParams && allOk(b.render(in)), "a project whose every setting reads nan loads with usable settings");
    }
}

static void testRealTimeSafety()
{
    section("12. Real-time safety: no memory allocation on the audio thread");
    for (int type : { 0, 1, 2, 3 })
        for (bool editorOpen : { false, true })
        for (bool bypassed : { false, true })
        {
            const bool multiband = type > 0;
            Rig r; r.param("mb", multiband ? 1.f : 0.f); r.param("mbEngine", type == 2 ? 1.f : type == 3 ? 2.f : 0.f); r.param("bypass", bypassed ? 1.f : 0.f); r.p.editorOpen.store(editorOpen);
            juce::AudioBuffer<float> buf(2, 512); juce::MidiBuffer midi;
            midi.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8) 100), 10);
            for (int i = 0; i < 200; ++i) { for (int k = 0; k < 512; ++k) { buf.setSample(0, k, 0.1f); buf.setSample(1, k, 0.1f); } r.p.processBlock(buf, midi); }
            t_isAudioThread = true; g_allocs = 0; g_otherThreadAllocs = 0; g_countAllocs = true;
            for (int i = 0; i < 2000; ++i) r.p.processBlock(buf, midi);
            g_countAllocs = false; t_isAudioThread = false;
            check(g_allocs.load() == 0, fmt("%s, editor %s%s", type == 3 ? "multiband Linear phase" : type == 2 ? "multiband Dynamic EQ" : multiband ? "multiband" : "single band", editorOpen ? "open" : "closed", bypassed ? ", bypassed" : ""),
                  fmt("%ld allocations in 2000 blocks (%ld by other threads, not counted)", g_allocs.load(), g_otherThreadAllocs.load()));
        }

    // the bypass crossfade itself (switching on and off, every few blocks) must not allocate either
    for (bool multiband : { false, true })
    {
        Rig r; r.param("mb", multiband ? 1.f : 0.f); r.p.editorOpen.store(true);
        juce::AudioBuffer<float> buf(2, 512); juce::MidiBuffer midi;
        for (int i = 0; i < 200; ++i) { for (int k = 0; k < 512; ++k) { buf.setSample(0, k, 0.1f); buf.setSample(1, k, 0.1f); } r.p.processBlock(buf, midi); }
        t_isAudioThread = true; g_allocs = 0; g_otherThreadAllocs = 0;
        for (int i = 0; i < 2000; ++i)
        {
            if (i % 5 == 0) { g_countAllocs = false; r.param("bypass", (i / 5) % 2 == 0 ? 1.f : 0.f); }   // the switch itself is a UI-side call
            g_countAllocs = true;
            r.p.processBlock(buf, midi);
        }
        g_countAllocs = false; t_isAudioThread = false;
        check(g_allocs.load() == 0, multiband ? "multiband, bypass switching on and off" : "single band, bypass switching on and off",
              fmt("%ld allocations in 2000 blocks", g_allocs.load()));
    }
}

static void testThreads()
{
    section("13. Editing the curve and parameters from the UI thread while audio runs");
    Rig r; r.param("mb", 1.f);
    std::atomic<bool> stop { false };
    std::thread editor([&] {
        std::mt19937 rng(3);
        std::uniform_real_distribution<float> u(0.f, 1.f);
        const auto params = r.p.getParameters();
        while (!stop.load())
        {
            Envelope e;
            const int n = 2 + (int) (u(rng) * 8);
            e.points.clear();
            for (int i = 0; i < n; ++i) e.points.push_back({ (float) i / (float) (n - 1), u(rng), -u(rng) * 0.1f, (u(rng) - 0.5f), u(rng) * 0.1f, (u(rng) - 0.5f) });
            e.normalize();
            for (int s = 0; s < FreeLfoProcessor::numSlots; ++s) r.p.setEnvelope(e, s);
            for (auto* prm : params) if (u(rng) < 0.1f)
            {
                auto* pp = dynamic_cast<juce::RangedAudioParameter*>(prm);
                if (pp != nullptr && (pp->paramID == "inGain" || pp->paramID == "outGain" || pp->paramID.startsWith("gain"))) continue;   // their boosts would trip the runaway limit
                prm->setValueNotifyingHost(u(rng));
            }
        }
    });
    bool finite = true;
    double worstMs = 0.0, totalMs = 0.0;
    int blocks = 0;
    const auto start = std::chrono::steady_clock::now();
    juce::AudioBuffer<float> buf(2, 256); juce::MidiBuffer midi;
    std::mt19937 rng(9);
    std::uniform_real_distribution<float> u(-1.f, 1.f);
    while (std::chrono::steady_clock::now() - start < std::chrono::seconds(3))
    {
        for (int k = 0; k < 256; ++k) { buf.setSample(0, k, u(rng)); buf.setSample(1, k, u(rng)); }
        const auto t0 = std::chrono::steady_clock::now();
        r.p.processBlock(buf, midi);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        worstMs = std::max(worstMs, ms); totalMs += ms; ++blocks;
        for (int ch = 0; ch < 2; ++ch) for (int k = 0; k < 256; ++k) if (!std::isfinite(buf.getSample(ch, k)) || std::fabs(buf.getSample(ch, k)) > 6.f) finite = false;
        r.host.ppq += 256.0 * kTestBpm / 60.0 / 48000.0;
    }
    stop = true; editor.join();
    check(finite, "no NaN / runaway output while the curve and parameters change constantly", fmt("%d blocks", blocks));
    check(worstMs < (kLenientTiming ? 100.0 : 10.0), "the audio thread never stalls waiting for the editor", fmt("average %.4f ms, worst %.3f ms per 256-sample block (budget 5.3 ms)", totalMs / blocks, worstMs));
}

// ---------------------------------------------------------------------------------------------
// 14. CPU
// ---------------------------------------------------------------------------------------------
static double timeBlocks(Rig& r, int block, const Stereo& source, int count)
{
    juce::AudioBuffer<float> buf(2, block); juce::MidiBuffer midi;
    auto fill = [&] { for (int k = 0; k < block; ++k) { buf.setSample(0, k, source[0][(size_t) k]); buf.setSample(1, k, source[1][(size_t) k]); } };
    for (int i = 0; i < 100; ++i) { fill(); r.p.processBlock(buf, midi); }
    double total = 0.0;
    for (int i = 0; i < count; ++i)
    {
        fill();
        r.host.ppq += (double) block * kTestBpm / 60.0 / r.sr;
        const auto t0 = std::chrono::steady_clock::now();
        r.p.processBlock(buf, midi);
        total += std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    }
    return 100.0 * (total / count) / ((double) block / r.sr);   // percent of one core
}

static void testCpu()
{
    section("14. CPU (share of ONE core; lower is better)");
    std::printf("      %-34s %9s %9s %9s %9s\n", "", "44.1 kHz", "48 kHz", "96 kHz", "192 kHz");
    struct Mode { const char* name; std::function<void(Rig&)> setup; bool editor; };
    const Mode modes[] = {
        { "single band, editor closed", [](Rig&) {}, false },
        { "single band, editor open", [](Rig&) {}, true },
        { "multiband 24 dB/oct, editor closed", [](Rig& r) { r.param("mb", 1.f); }, false },
        { "multiband 96 dB/oct, editor closed", [](Rig& r) { r.param("mb", 1.f); r.param("slopeLow", 5.f); r.param("slopeHigh", 5.f); }, false },
        { "multiband Dynamic EQ, editor closed", [](Rig& r) { r.param("mb", 1.f); r.param("mbEngine", 1.f); }, false },
        { "multiband Dynamic EQ, editor open", [](Rig& r) { r.param("mb", 1.f); r.param("mbEngine", 1.f); }, true },
        { "multiband Linear phase, editor closed", [](Rig& r) { r.param("mb", 1.f); r.param("mbEngine", 2.f); }, false },
        { "multiband Linear phase, editor open", [](Rig& r) { r.param("mb", 1.f); r.param("mbEngine", 2.f); }, true },
        { "multiband 96 dB/oct, editor open", [](Rig& r) { r.param("mb", 1.f); r.param("slopeLow", 5.f); r.param("slopeHigh", 5.f); }, true },
    };
    const double limit = kLenientTiming ? 20.0 : 5.0;
    double worst = 0.0;
    int remeasured = 0;
    for (int block : { 32, 512 })
    {
        std::printf("    blocks of %d samples\n", block);
        for (const auto& m : modes)
        {
            std::printf("      %-34s", m.name);
            for (double sr : { 44100.0, 48000.0, 96000.0, 192000.0 })
            {
                Rig r(sr, block); m.setup(r); r.p.editorOpen.store(m.editor);
                const auto source = noise((size_t) block, 17);
                const int count = block == 32 ? 20000 : 4000;
                double pct = timeBlocks(r, block, source, count);
                // This is wall-clock time, so a pause of the whole machine (busy CI runners do that) reads as CPU load.
                // A suspicious figure is measured again, keeping the lowest: real cost shows up every time.
                for (int again = 0; again < 2 && pct > limit * 0.25; ++again, ++remeasured)
                    pct = std::min(pct, timeBlocks(r, block, source, count));
                worst = std::max(worst, pct);
                std::printf(" %8.3f%%", pct);
            }
            std::printf("\n");
        }
    }
    check(worst < limit, fmt("worst case across all of the above stays under %.0f%% of one core", limit), fmt("worst %.3f%%, %d suspicious readings measured again", worst, remeasured));

    // Denormals: a signal that decays into denormal numbers must not make the CPU spike
    Rig n; n.param("mb", 1.f); n.param("slopeLow", 5.f); n.param("slopeHigh", 5.f);
    Rig d; d.param("mb", 1.f); d.param("slopeLow", 5.f); d.param("slopeHigh", 5.f);
    const double normal = timeBlocks(n, 256, noise(256, 18, 0.5f), 4000);
    const double tiny = timeBlocks(d, 256, noise(256, 19, 1e-39f), 4000);
    check(tiny < normal * (kLenientTiming ? 5.0 : 2.5), "denormal-range input costs no more CPU than normal input (flush-to-zero works)", fmt("normal %.3f%%, denormal input %.3f%%", normal, tiny));
}

static void testTypedDivisions()
{
    using P = FreeLfoProcessor;
    check(P::parseDivisionText("1/8") == 6 && P::parseDivisionText(" 1/4 D") == 5 && P::parseDivisionText("1/16T") == 7, "typed rates: 1/8, 1/4 D, 1/16T");
    check(P::parseDivisionText("8") == 6 && P::parseDivisionText("1") == 3 && P::parseDivisionText("1 bar") == 3 && P::parseDivisionText("2 bars") == 2, "typed rates: 8, 1, 1 bar, 2 bars");
    check(P::parseDivisionText("banana") == -1 && P::parseDivisionText("") == -1, "typed rates: nonsense is rejected");
}

// ---------------------------------------------------------------------------------------------
// With the DAW stopped, the graph keeps what it showed during playback. The audio must not know.
// ---------------------------------------------------------------------------------------------
static void testScopeFreeze()
{
    section("11f. Graph held while the DAW is stopped");
    {
        Rig a, b;
        a.p.showFullKick.store(false);
        a.p.hideKick.store(true);
        a.p.hidePlayhead.store(true);
        juce::MemoryBlock saved;
        a.p.getStateInformation(saved);
        b.p.setStateInformation(saved.getData(), (int) saved.getSize());
        const bool on = ! b.p.showFullKick.load() && b.p.hideKick.load() && b.p.hidePlayhead.load();
        a.p.showFullKick.store(true);
        a.p.hideKick.store(false);
        a.p.hidePlayhead.store(false);
        a.p.getStateInformation(saved);
        b.p.setStateInformation(saved.getData(), (int) saved.getSize());
        check(on && b.p.showFullKick.load() && ! b.p.hideKick.load() && ! b.p.hidePlayhead.load(),
              "how the kick is drawn (whole, hidden) and the hidden playhead are saved with the project");
    }
    const Sig tone = [] { Sig s(48000); for (size_t i = 0; i < s.size(); ++i) s[i] = 0.5f * (float) std::sin(0.05 * (double) i); return s; }();
    const Stereo loud { tone, tone }, quiet { Sig(48000), Sig(48000) };

    for (int kind = 0; kind < 4; ++kind) // single synced, single Hz, multiband crossover, multiband Dynamic EQ
    {
        const char* name = kind == 0 ? "single, synced" : kind == 1 ? "single, Hz mode" : kind == 2 ? "multiband crossover" : "multiband Dynamic EQ";
        auto setup = [kind](Rig& r) {
            r.allCurves(triangleCurve());
            if (kind == 1) r.param("mode", 1.f);
            if (kind >= 2) { r.param("mb", 1.f); r.param("mbEngine", kind == 3 ? 1.f : 0.f); }
        };
        auto picture = [kind](FreeLfoProcessor& p) {
            std::vector<float> v;
            for (int i = 0; i < FreeLfoProcessor::waveBins; ++i)
            {
                if (kind < 2) { v.push_back(p.waveMin[(size_t) i].load()); v.push_back(p.waveMax[(size_t) i].load()); }
                else for (int b = 0; b < 3; ++b) { v.push_back(p.bwMin[(size_t) b][(size_t) i].load()); v.push_back(p.bwMax[(size_t) b][(size_t) i].load()); }
            }
            if (kind < 2) v.push_back(p.uiPhase.load()); else for (auto& ph : p.bandPhase) v.push_back(ph.load());
            for (auto& n : p.wrapCount) v.push_back((float) n.load());
            return v;
        };

        Rig open, closed;
        setup(open); setup(closed);
        open.p.editorOpen.store(true);
        bool sameAudio = open.render(loud) == closed.render(loud);
        const auto played = picture(open.p);
        const bool liveBefore = ! open.p.scopeFrozen.load();
        open.host.playing = closed.host.playing = false;
        sameAudio = sameAudio && open.render(quiet) == closed.render(quiet) && open.render(loud) == closed.render(loud);
        check(liveBefore && open.p.scopeFrozen.load() && picture(open.p) == played, fmt("%s: stopping keeps the graph and the playhead", name));
        check(sameAudio, fmt("%s: the audio is identical to the window-closed audio, playing and stopped", name));

        open.p.editorOpen.store(false); open.render(quiet);
        open.p.editorOpen.store(true); open.render(quiet);
        check(picture(open.p) == played, fmt("%s: closing and reopening the window while stopped keeps it", name));

        open.host.playing = true; open.render(quiet);
        check(! open.p.scopeFrozen.load() && picture(open.p) != played, fmt("%s: playing again updates the graph", name));
    }

    {
        Rig r; r.allCurves(triangleCurve()); r.p.editorOpen.store(true); r.host.playing = false;
        r.render(loud);
        const float heard = r.p.waveMax[10].load();
        r.render(quiet);
        check(! r.p.scopeFrozen.load() && heard > 0.4f && r.p.waveMax[10].load() == 0.f, "a DAW that never played: the graph stays live");
    }
    {
        Rig r; r.allCurves(triangleCurve()); r.p.editorOpen.store(true);
        r.render(loud);
        r.p.editorOpen.store(false); r.render(loud);
        r.host.playing = false; r.p.editorOpen.store(true); r.render(quiet);
        check(! r.p.scopeFrozen.load(), "playback with the window closed: an older picture is not held");
    }
    {
        Rig r; r.allCurves(triangleCurve()); r.p.editorOpen.store(true);
        r.render(loud);
        r.host.playing = false; r.param("mb", 1.f); r.render(loud);
        const bool otherLive = ! r.p.scopeFrozen.load();
        r.param("mb", 0.f); r.render(quiet);
        check(otherLive && r.p.scopeFrozen.load(), "changing tabs while stopped: only the graph that was recorded is held");
    }
    {
        Rig r;
        check(r.p.getLatencySamples() == 0, "no latency reported to the DAW");
        r.param("mb", 1.f); r.render(quiet);
        check(r.p.getLatencySamples() == 0, "no latency reported to the DAW in Multiband");
    }
}

// The "kick + output" view: the finished output and the sidechain, added sample by sample, without touching the audio.
static void testCombinedView()
{
    section("11g. Kick + output view");
    struct Result { float peak; std::vector<float> audio; int red; };
    auto run = [](int kind, float kickScale, float outDb, bool windowOpen, int blockSize, bool reversed = false, double kickHz = 200.0) {
        Rig r;
        juce::AudioProcessor::BusesLayout layout;
        layout.inputBuses = { juce::AudioChannelSet::stereo(), juce::AudioChannelSet::stereo() };
        layout.outputBuses = { juce::AudioChannelSet::stereo() };
        r.p.setBusesLayout(layout);
        r.p.prepareToPlay(48000.0, 512);
        r.allCurves(flatCurve(1.f));
        if (kind > 0) { r.param("mb", 1.f); r.param("mbEngine", kind == 2 ? 1.f : 0.f); }
        r.param("outGain", outDb);
        r.param("polarity", reversed ? 1.f : 0.f);
        r.p.editorOpen.store(windowOpen);
        Result res { 0.f, {}, 0 };
        juce::MidiBuffer midi;
        for (long t = 0; t < 96000;)
        {
            juce::AudioBuffer<float> buf(4, blockSize);
            for (int i = 0; i < blockSize; ++i, ++t)
            {
                const float x = 0.4f * (float) std::sin(2.0 * juce::MathConstants<double>::pi * 200.0 * (double) t / 48000.0); // on the low split
                const float k = kickScale * 0.4f * (float) std::sin(2.0 * juce::MathConstants<double>::pi * kickHz * (double) t / 48000.0);
                buf.setSample(0, i, x); buf.setSample(1, i, x); buf.setSample(2, i, k); buf.setSample(3, i, k);
            }
            r.p.processBlock(buf, midi);
            for (int i = 0; i < blockSize; ++i) res.audio.push_back(buf.getSample(0, i));
            r.host.ppq += blockSize * r.host.bpm / 60.0 / 48000.0;
        }
        const int slot = kind > 0 ? 1 : 0;
        for (int i = 0; i < FreeLfoProcessor::waveBins; ++i)
            res.peak = std::max({ res.peak, std::fabs(r.p.mixMin[(size_t) slot][(size_t) i].load()), std::fabs(r.p.mixMax[(size_t) slot][(size_t) i].load()) });
        {
            float o[512], k[512], both[512];
            for (int i = 0; i < 512; ++i)
            {
                o[i] = r.p.mixOutPower[(size_t) slot][(size_t) i].load(); k[i] = r.p.mixKickPower[(size_t) slot][(size_t) i].load();
                both[i] = r.p.mixSumPower[(size_t) slot][(size_t) i].load();
            }
            bool marked[512];
            overlap::markCancel(o, k, both, kind > 0 ? r.p.bandCycleSeconds[0].load() : r.p.cycleSeconds.load(), marked);
            res.red = (int) std::count(marked, marked + 512, true);
        }
        return res;
    };
    const auto cancel = run(0, -1.f, 0.f, true, 512), add = run(0, 1.f, 0.f, true, 512);
    check(cancel.peak < 1e-6f, "a kick exactly opposite to the output cancels to nothing", fmt("peak %.7f", cancel.peak));
    check(std::fabs(add.peak - 0.8f) < 0.005f, "a kick in step with the output adds up", fmt("peak %.4f, expected 0.8", add.peak));
    const auto trimmed = run(0, -1.f, -6.0206f, true, 512);
    check(std::fabs(trimmed.peak - 0.2f) < 0.01f, "it uses the finished output (OUT gain included)", fmt("peak %.4f, expected 0.2", trimmed.peak));
    const auto dyn = run(2, -1.f, 0.f, true, 512), cross = run(1, -1.f, 0.f, true, 512);
    check(dyn.peak < 1e-6f, "multiband Dynamic EQ with open curves: the same cancellation", fmt("peak %.7f", dyn.peak));
    check(cross.peak > 0.2f, "multiband Crossover: its phase shift shows up against the unfiltered kick", fmt("peak %.3f", cross.peak));
    check(run(0, -1.f, 0.f, true, 20000).peak < 1.f, "a block larger than the host promised is handled");
    for (int kind = 0; kind < 3; ++kind)
        check(run(kind, 0.7f, 0.f, true, 512).audio == run(kind, 0.7f, 0.f, false, 512).audio,
              fmt("%s: recording it leaves the audio bit for bit the same", kind == 0 ? "single" : kind == 1 ? "multiband crossover" : "multiband Dynamic EQ"));
    {   // the red marker, out of 512 slices
        auto red = [&](const char* what, int got, bool all) {
            check(all ? got == 512 : got == 0, fmt("red marker: %s", what), fmt("%d of 512 slices", got));
        };
        red("opposite signals are marked everywhere", cancel.red, true);
        red("signals in step are not", add.red, false);
        red("reversing the input polarity clears it", run(0, -1.f, 0.f, true, 512, true).red, false);
        red("reversing the polarity of signals in step makes them cancel", run(0, 1.f, 0.f, true, 512, true).red, true);
        red("different frequencies are not marked", run(0, 1.f, 0.f, true, 512, false, 600.0).red, false);
        red("a kick too quiet to take much away is not marked", run(0, -0.1f, 0.f, true, 512).red, false);
        red("a partly opposite kick at half the level is marked", run(0, -0.5f, 0.f, true, 512).red, true);
        red("no kick signal, no mark", run(0, 0.f, 0.f, true, 512).red, false);
        red("multiband Dynamic EQ, opposite", dyn.red, true);
        red("multiband Dynamic EQ, in step", run(2, 1.f, 0.f, true, 512).red, false);
    }
    {
        Rig a, b;
        check(! a.p.showCancel.load(), "the red phase warning is off until asked for");
        a.p.showCombined.store(true);
        a.p.showCancel.store(true);
        juce::MemoryBlock saved;
        a.p.getStateInformation(saved);
        b.p.setStateInformation(saved.getData(), (int) saved.getSize());
        check(b.p.showCombined.load() && ! b.p.hideCurve.load(), "the kick + output view is saved with the project");
        check(b.p.showCancel.load(), "the phase warning is saved with the project");
    }
}

// ---------------------------------------------------------------------------------------------
// "Maximize" (Full Band): the curve is judged on what comes out of the plugin, added to the kick.
// ---------------------------------------------------------------------------------------------
namespace detailedFit
{
    struct Case { const char* name; double bassHz; float bassLevel, kickLevel, tau; bool reversed, pluck, locked; };
    struct Score
    {
        bool ok = false, tip = false, wholeCycle = false; int points = 0; double over = 0, kept = 0, weakened = 0, open25 = 0; std::string curve;
        std::vector<float> data; // the newest cycle's headroom recording
    };
    static Score run(const Case& c, kickfit::Style style, float depth = 1.f)
    {
        Rig r;
        juce::AudioProcessor::BusesLayout layout;
        layout.inputBuses = { juce::AudioChannelSet::stereo(), juce::AudioChannelSet::stereo() };
        layout.outputBuses = { juce::AudioChannelSet::stereo() };
        r.p.setBusesLayout(layout);
        r.p.prepareToPlay(48000.0, 512);
        r.allCurves(flatCurve(1.f));
        r.param("depth", depth);
        r.param("polarity", c.reversed ? 1.f : 0.f);
        r.p.editorOpen.store(true);
        const double beat = 60.0 / kTestBpm, twoPi = 2.0 * juce::MathConstants<double>::pi;
        std::vector<float> in, out, kick;
        long t = 0;
        auto play = [&](double beats) {
            for (long end = t + (long) (beats * beat * 48000.0); t < end;)
            {
                juce::AudioBuffer<float> buf(4, 256);
                juce::MidiBuffer midi;
                std::array<float, 256> dry {}, k {};
                for (int i = 0; i < 256; ++i, ++t)
                {
                    const double sec = (double) t / 48000.0, into = std::fmod(sec, beat);
                    const double sweep = 48.0 * into + 100.0 * 0.025 * (1.0 - std::exp(-into / 0.025)); // 148 Hz falling to 48 Hz
                    const double env = std::min(1.0, into / 0.002) * (into < 0.04 ? 1.0 : std::exp(-(into - 0.04) / c.tau));
                    k[(size_t) i] = c.kickLevel * (float) (std::sin(twoPi * sweep) * env);
                    const double bassTime = c.locked ? into : sec;
                    double bass = std::sin(twoPi * c.bassHz * bassTime) + 0.0;
                    if (c.pluck) bass *= std::exp(-std::fmod(into, beat / 4.0) / 0.07);
                    dry[(size_t) i] = c.bassLevel * (float) bass;
                    buf.setSample(0, i, dry[(size_t) i]); buf.setSample(1, i, dry[(size_t) i]);
                    buf.setSample(2, i, k[(size_t) i]); buf.setSample(3, i, k[(size_t) i]);
                }
                r.p.processBlock(buf, midi);
                for (int i = 0; i < 256; ++i)
                {
                    in.push_back(dry[(size_t) i] * (c.reversed ? -1.f : 1.f)); out.push_back(buf.getSample(0, i)); kick.push_back(k[(size_t) i]);
                }
                r.host.ppq += 256 * kTestBpm / 60.0 / 48000.0;
            }
        };
        play(8.0);
        Score score;
        for (auto& v : r.p.headroomData[1]) score.data.push_back(v.load()); // a finished cycle
        const auto fit = r.p.fitCurveToKick(0, style);
        score.tip = fit.flipHelps;
        score.wholeCycle = fit.wholeCycle;
        if (fit.status != kickfit::Status::ok) return score;
        score.ok = true;
        score.points = (int) fit.curve.points.size();
        score.open25 = fit.curve.evaluate(0.25f);
        score.curve = fit.curve.serialize();
        play(0.5); // the new curve glides in
        const size_t from = out.size();
        play(16.0);
        float alone = 0.f, both = 0.f;
        double eIn = 0.0, eOut = 0.0;
        for (size_t i = from; i < out.size(); ++i)
        {
            alone = std::max({ alone, std::fabs(in[i]), std::fabs(kick[i]) });
            both = std::max(both, std::fabs(out[i] + kick[i]));
            eIn += (double) in[i] * in[i]; eOut += (double) out[i] * out[i];
        }
        score.over = 20.0 * std::log10(both / alone);   // dB the sum goes over the louder one alone
        score.kept = 100.0 * eOut / eIn;                // share of the sound's energy that survives
        // how much of the time the kick is sounding does adding the sound take more than 2.5 dB off it (26 ms stretches)
        int sounding = 0, weak = 0;
        for (size_t a = from; a + 1248 <= out.size(); a += 312)
        {
            double kk = 0.0, ss = 0.0;
            for (size_t i = a; i < a + 1248; ++i) { kk += (double) kick[i] * kick[i]; ss += (double) (kick[i] + out[i]) * (kick[i] + out[i]); }
            if (kk / 1248.0 < 0.5 * std::pow(0.2 * c.kickLevel, 2.0)) continue;
            ++sounding;
            if (ss < 0.56 * kk) ++weak;
        }
        score.weakened = sounding > 0 ? 100.0 * weak / sounding : 0.0;
        return score;
    }
}

static void testMaximizeRecovery()
{
    section("Maximize: recover between collisions");
    constexpr int n = 512;
    for (double duration : { 0.25, 0.5, 1.0 })
    {
        std::vector<float> kick(n), room(n, 1.f);
        for (int i = 0; i < n; ++i)
        {
            const double t = i * duration / n;
            kick[(size_t) i] = (float) std::exp(-t / 0.055);
            if (t >= 0.112 && t < 0.152) room[(size_t) i] = 0.12f;
            // A tiny hole in the middle of a collision is too short to use.
            if (t >= 0.130 && t < 0.134) room[(size_t) i] = 1.f;
        }
        const auto fit = kickfit::analyse(kick, duration, kickfit::Style::maximize, {}, room);
        auto at = [&](double t) { return fit.curve.evaluate((float) (t / duration)); };
        float attack = 0.f, clash = 0.f;
        for (int i = 0; i < 152; ++i)
        {
            if (i < 30) attack = std::max(attack, at(i * 0.001));
            if (i >= 112) clash = std::max(clash, at(i * 0.001));
        }
        check(fit.status == kickfit::Status::ok && !fit.wholeCycle && attack < 1e-5f && clash < 0.15f
              && at(0.078) > 0.90f && at(0.207) > 0.90f && fit.curve.points.size() <= 16,
              fmt("Maximize, %.0f ms: holds the attack, opens before and after a later clash, ignores a 4 ms gap", duration * 1000.0),
              fmt("attack %.3f, before %.3f, clash %.3f, after %.3f", attack, at(0.078), clash, at(0.207)));
    }
}

static void testHeadroomFit()
{
    section("11h. Maximize (Full Band) against Detailed");
    using detailedFit::Case;
    const Case cases[] = {
        { "808 at 55 Hz, locked to the beat",   55.0, 0.8f, 0.9f, 0.12f, false, false, true },
        { "same, input polarity reversed",      55.0, 0.8f, 0.9f, 0.12f, true,  false, true },
        { "49 Hz sub, loud as the kick",        49.0, 0.9f, 0.9f, 0.12f, false, false, true },
        { "65 Hz, short tight kick",            65.4, 0.8f, 0.9f, 0.07f, false, false, true },
        { "55 Hz, long kick",                   55.0, 0.7f, 0.9f, 0.22f, false, false, true },
        { "55 Hz, different on every beat",     55.0, 0.8f, 0.9f, 0.12f, false, false, false },
        { "quiet channels (all 12 dB down)",    55.0, 0.2f, 0.225f, 0.12f, false, false, true },
        { "kick 6 dB louder than the bass",     55.0, 0.45f, 0.9f, 0.12f, false, false, true },
        { "plucked 110 Hz bass",               110.0, 0.8f, 0.9f, 0.12f, false, true,  true },
    };
    std::printf("  %-36s | %-34s | %-34s\n", "", "Detailed: kept over dB kick hurt pts", "Maximize: kept over dB kick hurt pts");
    double oldSum = 0.0, newSum = 0.0, worstOver = -100.0, worstHurt = 0.0;
    int compared = 0;
    for (const auto& c : cases)
    {
        const auto o = detailedFit::run(c, kickfit::Style::precise), n = detailedFit::run(c, kickfit::Style::maximize);
        auto line = [](const detailedFit::Score& s) {
            return s.ok ? fmt("%5.1f%%  %+5.2f    %4.1f%%     %2d", s.kept, s.over, s.weakened, s.points) : std::string("no curve");
        };
        std::printf("  %-36s | %-34s | %-34s\n", c.name, line(o).c_str(), line(n).c_str());
        if (n.ok) { worstOver = std::max(worstOver, n.over); worstHurt = std::max(worstHurt, n.weakened); }
        if (o.ok && n.ok) { oldSum += o.kept; newSum += n.kept; ++compared; }
    }
    check(compared == (int) std::size(cases), "both make a curve for every case");
    const auto longKick = detailedFit::run(cases[4], kickfit::Style::maximize);
    check(longKick.ok && longKick.kept > 38.0 && longKick.over < 0.5 && longKick.weakened < 3.0,
          "Maximize recovers useful bass on a long kick without losing punch or overshooting",
          fmt("kept %.1f%%, over %+.2f dB, weakened %.1f%%", longKick.kept, longKick.over, longKick.weakened));
    check(worstHurt < 3.0, "Maximize: the kick is hardly ever weakened by more than 2.5 dB", fmt("worst %.1f%% of the time it sounds", worstHurt));
    for (float depth : { 0.5f, 0.8f }) // the curve makes up for Depth, as far as it can
    {
        const auto half = detailedFit::run(cases[0], kickfit::Style::maximize, depth);
        // below full depth even a closed curve lets (1 - depth) of the sound through: that sets how low the sum can be
        const double floor = 20.0 * std::log10((cases[0].kickLevel + (1.f - depth) * cases[0].bassLevel) / cases[0].kickLevel);
        check(half.ok && half.over < floor + 0.3, fmt("Maximize at depth %.1f: no further over than that depth forces", depth),
              fmt("%+.2f dB over, a closed curve could give up to %+.2f", half.over, floor));
    }
    check(worstOver < 0.5, "Maximize: added to the kick it stays within 0.5 dB of the louder one alone", fmt("worst %+.2f dB", worstOver));
    check(newSum > oldSum, "Maximize: keeps more of the sound than Detailed on average", fmt("%.1f%% against %.1f%%", newSum / std::max(1, compared), oldSum / std::max(1, compared)));
}

// The "try Ø IN" tip: what reversing would give is worked out from one recording, so it must match really reversing
static Stereo sineWave(size_t n, double sr, double hz, double phaseSeconds, float amp)
{
    Stereo s { Sig(n), Sig(n) };
    for (size_t i = 0; i < n; ++i)
    {
        const float v = amp * (float) std::sin(2.0 * 3.14159265358979323846 * hz * ((double) i / sr + phaseSeconds));
        s[0][i] = s[1][i] = v;
    }
    return s;
}

static void testAlignAndRing()
{
    section("15. Align (delay against the kick, Auto) and Ring mod");
    constexpr double sr = 48000.0;
    const size_t n = (size_t) (sr * 2.0);

    {   // the analysis alone: a bass that runs 3 ms ahead of the kick's 50 Hz body needs 3 ms of delay (or a flip)
        const auto k = kicks((size_t) sr, { 2400 }, sr);
        for (bool flipped : { false, true })
        {
            const auto b = sineWave((size_t) sr, sr, 50.0, 0.003, flipped ? -0.5f : 0.5f);
            const auto r = autoalign::analyse(k[0].data(), b[0].data(), (int) sr, sr);
            // this kick starts 2.5 cycles in, so its tail runs with the plain sine: a normal bass keeps its polarity
            const bool wantInvert = flipped;
            check(r.valid && r.invert == wantInvert && std::fabs(r.delayMs - 3.f) < 0.35f && r.match > 0.4f,
                  fmt("analysis finds 3 ms for a bass 3 ms ahead%s", flipped ? " (upside down)" : ""),
                  fmt("valid %d, %.2f ms, invert %d, match %.2f", (int) r.valid, r.delayMs, (int) r.invert, r.match));
        }
        Sig silent((size_t) sr, 0.f);
        check(! autoalign::analyse(silent.data(), silent.data(), (int) sr, sr).valid, "a silent recording finds nothing");
        const auto noiseA = noise((size_t) sr, 7, 0.3f), tone = sineWave((size_t) sr, sr, 800.0, 0.0, 0.5f);
        check(! autoalign::analyse(noiseA[0].data(), tone[0].data(), (int) sr, sr).valid, "a kick and a tone that share no low end find nothing");
    }

    {   // Delay: exactly that many samples, no latency reported, nothing at 0
        ScRig t;
        const auto in = noise(n, 61, 0.4f);
        const Stereo none { Sig(n, 0.f), Sig(n, 0.f) };
        t.r.param("depth", 0.f);
        t.r.param("alignMs", 5.f);
        const auto out = t.render(in, none, { 512, 77, 480 });
        bool exact = true;
        const size_t shift = 240;   // 5 ms
        for (size_t i = n - 20000; i < n; ++i) exact = exact && out[0][i] == in[0][i - shift] && out[1][i] == in[1][i - shift];
        check(t.ok && exact, "5 ms of delay is exactly 240 samples once it has settled");
        check(t.r.p.getLatencySamples() == 0, "the delay reports no latency");
        t.r.param("alignMs", 0.f);
        const auto back = t.render(in, none, { 512 });
        bool slid = false;
        for (size_t i = 0; i < 100; ++i) slid = slid || std::fabs(back[0][i] - in[0][i]) > 1.f;
        check(! slid, "back to 0 glides home without a jump");
        const auto settled = t.render(in, none, { 512 });
        check(maxDiff(settled[0], in[0]) == 0.f && maxDiff(settled[1], in[1]) == 0.f, "back at 0 the null is bit-exact again");
    }

    {   // Ring mod
        const auto in = dc(n, 0.5f);
        auto run = [&](float amount, float smooth, float kickLevel) {
            ScRig t;
            t.r.param("depth", 0.f); t.r.param("ringAmt", amount); t.r.param("ringSmooth", smooth);
            const Stereo sc { Sig(n, kickLevel), Sig(n, kickLevel) };
            return t.render(in, sc, { 512 });
        };
        const auto off = run(0.f, 0.f, 0.3f);
        check(maxDiff(off[0], in[0]) == 0.f, "amount 0: bit-exact null");
        const auto quiet = run(1.f, 0.f, 0.f);
        check(maxDiff(quiet[0], in[0], 9000) == 0.f, "no kick: the sound passes untouched");
        const auto full = run(1.f, 0.f, 0.3f);
        check(std::fabs(full[0][n - 1]) < 1e-3f, "100 %: a kick at a quarter of full scale cancels the sound", fmt("%.5f left", full[0][n - 1]));
        const auto half = run(0.5f, 0.f, 0.2f);
        check(std::fabs(half[0][n - 1] - 0.375f) < 1e-4f, "50 %: the gain follows 1 - amount x level", fmt("%.5f instead of 0.375", half[0][n - 1]));
        {   // a plain rig has no sidechain: nothing happens
            Rig r; r.param("depth", 0.f); r.param("ringAmt", 1.f);
            check(maxDiff(r.render(in)[0], in[0]) == 0.f, "no sidechain connected: the sound passes untouched");
        }
        {   // smooth: a 50 Hz kick swings through zero. Without smoothing the sound comes back at every swing, with it it stays down.
            const auto body = sineWave(n, sr, 50.0, 0.0, 0.8f);
            auto lowest = [&](float smooth) {
                ScRig t;
                t.r.param("depth", 0.f); t.r.param("ringAmt", 1.f); t.r.param("ringSmooth", smooth);
                const auto o = t.render(in, body, { 512 });
                float hi = 0.f;
                for (size_t i = n - 4800; i < n; ++i) hi = std::max(hi, std::fabs(o[0][i]));
                return hi;
            };
            const float rough = lowest(0.f), smooth = lowest(1.f);
            check(rough > 0.3f && smooth < 0.05f, "Smooth 0 comes back at every swing of the kick, Smooth 100 % stays ducked",
                  fmt("loudest %.3f at 0, %.3f at 100 %%", rough, smooth));
        }
    }

    {   // Auto: records a second of both, then sets the delay and the polarity
        const auto sc = kicks(n, { 9600, 48000 }, sr);
        auto trial = [&](float bassPhase, float startPolarity, float& delayOut, float& polarityOut, bool& okOut) {
            ScRig t;
            t.r.param("depth", 0.f);
            t.r.param("polarity", startPolarity);
            const auto bass = sineWave(n, sr, 50.0, bassPhase, 0.5f);
            t.r.p.alignStart();
            t.render(bass, sc, { 480 });
            okOut = t.r.p.alignState() == FreeLfoProcessor::alignReady;
            const auto res = t.r.p.alignFinish();
            okOut = okOut && res.valid && t.r.p.alignState() == FreeLfoProcessor::alignIdle;
            delayOut = t.r.p.apvts.getRawParameterValue("alignMs")->load();
            polarityOut = t.r.p.apvts.getRawParameterValue("polarity")->load();
        };
        float d = 0.f, pol = 0.f; bool ok = false;
        trial(0.003, 0.f, d, pol, ok);
        check(ok && std::fabs(d - 3.f) < 0.4f && pol > 0.5f, "Auto: sets 3 ms and reverses the polarity", fmt("ok %d, %.2f ms, polarity %.0f", (int) ok, d, pol));
        trial(0.003, 1.f, d, pol, ok);
        check(ok && std::fabs(d - 3.f) < 0.4f && pol > 0.5f, "Auto: with the polarity already reversed, it stays reversed", fmt("ok %d, %.2f ms, polarity %.0f", (int) ok, d, pol));
        trial(0.013, 0.f, d, pol, ok);
        check(ok && std::fabs(d - 3.f) < 0.4f && pol < 0.5f || ok && std::fabs(d - 13.f) < 0.4f && pol < 0.5f,
              "Auto: a bass 10 ms further along is fixed by 13 ms, or 3 ms flipped", fmt("ok %d, %.2f ms, polarity %.0f", (int) ok, d, pol));
        ScRig t;   // nothing connected, or nothing playing: nothing is set
        t.r.p.alignStart();
        const Stereo none { Sig(n, 0.f), Sig(n, 0.f) };
        t.render(sineWave(n, sr, 50.0, 0.0, 0.5f), none, { 512 });
        const auto res = t.r.p.alignFinish();
        check(! res.valid && t.r.p.apvts.getRawParameterValue("alignMs")->load() == 0.f, "Auto with a silent kick changes nothing");
    }

    {   // no allocation on the audio thread with all of it running
        ScRig t;
        t.r.param("alignMs", 7.f); t.r.param("ringAmt", 0.6f); t.r.p.alignStart();
        const auto in = sineWave(512, sr, 80.0, 0.0, 0.4f);
        juce::AudioBuffer<float> buf(4, 512); juce::MidiBuffer midi;
        for (int i = 0; i < 100; ++i) { for (int k = 0; k < 512; ++k) for (int ch = 0; ch < 4; ++ch) buf.setSample(ch, k, in[0][(size_t) k]); t.r.p.processBlock(buf, midi); }
        t_isAudioThread = true; g_allocs = 0; g_otherThreadAllocs = 0; g_countAllocs = true;
        for (int i = 0; i < 500; ++i)
        {
            for (int k = 0; k < 512; ++k) for (int ch = 0; ch < 4; ++ch) buf.setSample(ch, k, in[0][(size_t) k]);
            t.r.p.processBlock(buf, midi);
        }
        g_countAllocs = false; t_isAudioThread = false;
        check(g_allocs.load() == 0, "align, ring mod and Auto's recording allocate nothing on the audio thread", fmt("%ld allocations", g_allocs.load()));
    }
}

// the size of one sine in a stretch, by projecting onto a sine and a cosine of that frequency
static float toneSize(const Sig& x, size_t from, size_t to, double sr, double hz)
{
    double a = 0.0, b = 0.0;
    for (size_t i = from; i < to; ++i)
    {
        const double w = 2.0 * 3.14159265358979323846 * hz * (double) i / sr;
        a += x[i] * std::sin(w); b += x[i] * std::cos(w);
    }
    return (float) (2.0 * std::sqrt(a * a + b * b) / (double) (to - from));
}

static void testSpectraAndAdaptive()
{
    section("16. Spectral duck (cuts only where the kick is) and Adaptive (re-measures at every kick)");
    constexpr double sr = 48000.0;
    const size_t n = (size_t) (sr * 2.0);

    {   // Spectral duck
        const auto body = kicks(n, { 4800, 28800, 52800, 76800 }, sr);   // a kick every half second
        Stereo sound { Sig(n), Sig(n) };
        const auto low = sineWave(n, sr, 50.0, 0.1, 0.3f), high = sineWave(n, sr, 1000.0, 0.0, 0.3f);
        for (int ch = 0; ch < 2; ++ch) for (size_t i = 0; i < n; ++i) sound[(size_t) ch][i] = low[(size_t) ch][i] + high[(size_t) ch][i];
        float lengthMs = 400.f;
        auto run = [&](float amount, const Stereo& kick) {
            ScRig t; t.r.param("depth", 0.f); t.r.param("spectraAmt", amount); t.r.param("spectraLen", lengthMs);
            return t.render(sound, kick, { 512 });
        };
        const auto off = run(0.f, body);
        check(maxDiff(off[0], sound[0]) == 0.f, "amount 0: bit-exact null");
        const Stereo silentKick { Sig(n, 0.f), Sig(n, 0.f) };
        check(maxDiff(run(1.f, silentKick)[0], sound[0]) == 0.f, "no kick playing: the sound is left alone");
        {
            const auto o = run(1.f, silentKick);
            float worst = 0.f;
            for (size_t i = 4800; i < n; ++i) worst = std::max(worst, std::fabs(o[0][i] - sound[0][i]));
            check(worst < 1e-3f, "no kick: the output equals the input", fmt("worst difference %.5f", worst));
        }
        const auto full = run(1.f, body), half = run(0.5f, body);
        const size_t from = 28800 + 1440, to = from + 4800;   // 30 to 130 ms after the third kick: five cycles of 50 Hz
        const float lowFull = toneSize(full[0], from, to, sr, 50.0), highFull = toneSize(full[0], from, to, sr, 1000.0);
        const float lowHalf = toneSize(half[0], from, to, sr, 50.0);
        check(lowFull < 0.3f * 0.35f, "100 %: the 50 Hz the kick has is cut by 9 dB or more", fmt("%.3f left of 0.300", lowFull));
        check(highFull > 0.3f * 0.97f && highFull < 0.3f * 1.03f, "the 1 kHz it does not have is left alone", fmt("%.3f of 0.300", highFull));
        check(lowHalf > lowFull && lowHalf < 0.3f * 0.95f, "50 %: cuts less than 100 %", fmt("%.3f", lowHalf));
        {   // Length: the cut is over after it, however long the kick rings
            lengthMs = 100.f;
            const auto shortCut = run(1.f, body);
            const size_t late = 28800 + 4800 + 1920;   // 140 ms after the kick: past the 100 ms window, with 80 ms to spare before the next kick
            const float back = toneSize(shortCut[0], late, late + 2400, sr, 50.0), during = toneSize(shortCut[0], 28800 + 960, 28800 + 960 + 2400, sr, 50.0);
            check(during < 0.3f * 0.7f && back > 0.3f * 0.95f, "Length 100 ms: cut during it, the full sound back after it",
                  fmt("%.3f during, %.3f after (of 0.300)", during, back));
            lengthMs = 400.f;
        }
        Rig r; r.param("depth", 0.f); r.param("spectraAmt", 1.f);
        check(maxDiff(r.render(sound)[0], sound[0]) == 0.f, "no sidechain connected: untouched");
    }

    {   // Adaptive: latency and the plain delay
        ScRig t; t.r.param("depth", 0.f); t.r.param("adaptive", 1.f);
        t.r.p.updateLatency();
        const int expected = juce::roundToInt(0.2 * sr);
        check(t.r.p.getLatencySamples() == expected, "Adaptive on: 200 ms of latency reported", fmt("%d samples", t.r.p.getLatencySamples()));
        const auto in = noise(n, 71, 0.4f);
        const Stereo none { Sig(n, 0.f), Sig(n, 0.f) };
        const auto out = t.render(in, none, { 512, 100 });
        bool exact = true;
        for (size_t i = (size_t) expected + 2000; i < n; ++i) exact = exact && out[0][i] == in[0][i - (size_t) expected];
        check(exact, "with no kick to measure, the sound just comes out 200 ms late, unchanged");
        t.r.param("adaptive", 0.f); t.r.p.updateLatency();
        check(t.r.p.getLatencySamples() == 0, "Adaptive off again: no latency");
        t.r.param("mb", 1.f); t.r.param("mbEngine", 2.f); t.r.param("adaptive", 0.f); t.r.p.updateLatency();
        const int linearAlone = t.r.p.getLatencySamples();
        t.r.param("adaptive", 1.f); t.r.p.updateLatency();
        check(linearAlone > 0 && t.r.p.getLatencySamples() == linearAlone, "Linear phase: Adaptive adds nothing to its own delay", fmt("%d with, %d without", t.r.p.getLatencySamples(), linearAlone));
    }

    {   // Only the click crosses the threshold. The quieter body still gives Adaptive a tail to measure.
        auto sc = kicks(n, { 14400 }, sr, 0.15f);
        for (auto& channel : sc) channel[14400] = 0.95f;
        const auto bass = sineWave(n, sr, 50.0, 0.003, 0.5f);
        for (bool full : { false, true })
        {
            ScRig t(sr);
            t.r.param("trigger", 1.f);
            t.r.param("adaptive", 1.f);
            t.r.param("trigThresh", -12.f);
            t.r.param("trigFull", full ? 1.f : 0.f);
            t.render(bass, sc, { 512 });
            const auto hits = t.r.p.trigHits.load();
            const float delay = t.r.p.adaptReadMs.load();
            check(full ? hits == 1 && delay >= 0.f : hits == 0 && delay < 0.f,
                  full ? "Full band: Trigger and Adaptive both catch the click"
                       : "Low-pass: Trigger and Adaptive both ignore the click",
                  fmt("%u hits, Adaptive delay %.3f ms", hits, delay));
        }
    }

    {   // Adaptive and a curve locked to the song: the curve moves with the late audio; a pre-duck moves it ahead again, with no extra latency
        auto make = [&](bool adaptive, float preMs) {
            auto t = std::make_unique<ScRig>();
            t->r.allCurves(triangleCurve());
            t->r.param("mode", 0.f); t->r.param("division", 5.f); t->r.param("depth", 1.f);
            t->r.param("adaptive", adaptive ? 1.f : 0.f); t->r.param("trigPre", preMs);
            t->r.p.updateLatency();
            t->r.host.playing = true; t->r.host.bpm = 130.0; t->r.host.ppq = 0.0;
            return t;
        };
        const size_t len = (size_t) (sr * 3.0);
        const auto flat = dc(len, 1.f);
        const Stereo none { Sig(len, 0.f), Sig(len, 0.f) };
        auto plain = make(false, 0.f); const auto p0 = plain->render(flat, none, { 512 });
        auto late = make(true, 0.f); const auto p1 = late->render(flat, none, { 512 });
        auto ahead = make(true, 20.f); const auto p2 = ahead->render(flat, none, { 512 });
        const size_t L = (size_t) juce::roundToInt(0.2 * sr), pre = (size_t) juce::roundToInt(0.02 * sr);
        float d1 = 0.f, d2 = 0.f;
        for (size_t i = L + 9600; i < len; ++i) { d1 = std::max(d1, std::fabs(p1[0][i] - p0[0][i - L])); d2 = std::max(d2, std::fabs(p2[0][i] - p0[0][i - L + pre])); }
        check(d1 < 2e-3f, "Adaptive in Sync mode: the curve lands where it would with no latency", fmt("largest difference %.4f", d1));
        check(d2 < 2e-3f && ahead->r.p.getLatencySamples() == (int) L, "Adaptive in Sync mode: a 20 ms pre-duck moves the curve ahead, with no extra latency", fmt("largest difference %.4f, latency %d", d2, ahead->r.p.getLatencySamples()));
    }

    {   // Adaptive: follows the bass when it changes note
        const size_t len = (size_t) (sr * 4.4);
        const auto sc = kicks(len, { 9600, 48000, 86400, 124800, 163200 }, sr);
        Stereo bass { Sig(len), Sig(len) };
        for (size_t i = 0; i < len; ++i)
        {
            const double t = (double) i / sr;
            const float v = 0.5f * (float) std::sin(2.0 * 3.14159265358979323846 * 50.0 * (t + (t < 2.2 ? 0.003 : 0.013)));
            bass[0][i] = bass[1][i] = v;
        }
        ScRig t; t.r.param("depth", 0.f); t.r.param("adaptive", 1.f); t.r.p.updateLatency();
        auto slice = [&](const Stereo& s, size_t a, size_t b) { return Stereo { Sig(s[0].begin() + (long) a, s[0].begin() + (long) b), Sig(s[1].begin() + (long) a, s[1].begin() + (long) b) }; };
        const size_t cut = (size_t) (sr * 2.4);
        t.render(slice(bass, 0, cut), slice(sc, 0, cut), { 480 });
        const float ms1 = t.r.p.adaptReadMs.load(); const bool inv1 = t.r.p.adaptReadInvert.load();
        t.render(slice(bass, cut, len), slice(sc, cut, len), { 480 });
        const float ms2 = t.r.p.adaptReadMs.load(); const bool inv2 = t.r.p.adaptReadInvert.load();
        check(std::fabs(ms1 - 3.f) < 0.6f && inv1, "Adaptive: the first note is fixed by 3 ms, flipped", fmt("%.2f ms, invert %d", ms1, (int) inv1));
        check(std::fabs(ms2 - 3.f) < 0.6f && ! inv2, "Adaptive: after the bass moves 10 ms, it follows: 3 ms, not flipped", fmt("%.2f ms, invert %d", ms2, (int) inv2));
        t.r.param("adaptive", 0.f); t.r.p.updateLatency();
        const auto flat = dc(n, 0.5f);
        const Stereo none { Sig(n, 0.f), Sig(n, 0.f) };
        t.render(flat, none, { 512 });
        const auto settled = t.render(flat, none, { 512 });
        check(maxDiff(settled[0], flat[0]) == 0.f, "Adaptive off: back to the plain sound, bit for bit");
    }
}

// ---------------------------------------------------------------------------------------------
// 17. The kick's start: how much of the sound is still there when a kick begins (Audio trigger)
// ---------------------------------------------------------------------------------------------
struct KickKind { const char* name; int shape; float amp; };   // shape: 0 click + body, 1 hard-start sine, 2 slow attack sine, 3 click only high, 4 late body
static Stereo makeKick(const KickKind& k, size_t n, const std::vector<size_t>& at, double sr)
{
    Stereo s { Sig(n, 0.f), Sig(n, 0.f) };
    const double twoPi = 2.0 * 3.14159265358979323846;
    unsigned seed = 12345;
    auto rnd = [&] { seed = seed * 1664525u + 1013904223u; return (float) ((seed >> 8) & 0xFFFF) / 32768.f - 1.f; };
    for (size_t s0 : at)
    {
        double ph = 0.0;
        for (size_t i = 0; i < (size_t) (0.4 * sr) && s0 + i < n; ++i)
        {
            const double t = (double) i / sr;
            float v = 0.f;
            switch (k.shape)
            {
                case 0: ph += twoPi * (50.0 + 250.0 * std::exp(-t / 0.018)) / sr;
                        v = (float) (std::sin(ph) * std::exp(-t / 0.12) * (t < 0.0005 ? t / 0.0005 : 1.0)); break;
                case 1: ph += twoPi * 55.0 / sr; v = (float) (std::sin(ph + 1.5707963) * std::exp(-t / 0.15)); break;   // starts at full level
                case 2: ph += twoPi * 45.0 / sr; v = (float) (std::sin(ph) * std::exp(-t / 0.2) * std::min(1.0, t / 0.006)); break;
                case 3: v = t < 0.003 ? rnd() * (float) (1.0 - t / 0.003) : 0.f; break;   // a click only: nothing below 150 Hz to speak of
                case 4: { ph += twoPi * 48.0 / sr;   // a click first, the body only 4 ms later
                          const float click = t < 0.002 ? 0.5f * rnd() * (float) (1.0 - t / 0.002) : 0.f;
                          const float body = t < 0.004 ? 0.f : (float) (std::sin(ph) * std::exp(-(t - 0.004) / 0.12) * std::min(1.0, (t - 0.004) / 0.003));
                          v = click + body; break; }
            }
            s[0][s0 + i] += k.amp * v; s[1][s0 + i] += k.amp * v;
        }
    }
    return s;
}

// Plays DC (so the output is exactly the gain the sound gets) under kicks with the trigger on, and reports for each kick how loud
// the sound still is from the first sample of the kick on: the loudest it gets in the first `window` seconds, as dB below full level.
struct OverlapResult { double worstDb = -200.0; float lagMs = 0.f; int kicksSeen = 0; unsigned hits = 0; };
static OverlapResult measureOverlap(const KickKind& kind, float preMs, double sr, double windowSeconds, bool fullBand = false, float threshold = -24.f, float smoothMs = 0.f, int path = 0)   // path: 0 single band, 1 Multiband crossover, 2 Linear phase, 3 Adaptive
{
    OverlapResult res;
    const size_t n = (size_t) (sr * 4.4);
    std::vector<size_t> at;
    for (int k = 0; k < 5; ++k) at.push_back((size_t) (sr * (0.3 + 0.8 * k)));
    const auto sc = makeKick(kind, n, at, sr);
    ScRig t(sr);
    Envelope e; e.points = { { 0.f, 0.f }, { 0.2f, 0.f }, { 0.7f, 1.f }, { 1.f, 0.f } };   // fully down from the hit, for 100 ms
    t.r.allCurves(e);
    t.r.param("mode", 1.f); t.r.param("hz", 2.f); t.r.param("depth", 1.f); t.r.param("smooth", smoothMs);
    t.r.param("trigger", 1.f); t.r.param("trigThresh", threshold); t.r.param("trigHold", 50.f); t.r.param("trigPre", preMs);
    t.r.param("trigFull", fullBand ? 1.f : 0.f);
    if (path == 1 || path == 2) { t.r.param("mb", 1.f); t.r.param("mbEngine", path == 2 ? 2.f : 0.f); t.r.param("mbLink", 1.f);
                                      for (const char* id : { "smoothL", "smoothM", "smoothH" }) t.r.param(id, smoothMs); }
    if (path == 3) t.r.param("adaptive", 1.f);
    t.r.p.updateLatency();
    const auto out = t.render(dc(n, 1.f), sc, { 512 });
    const size_t latency = (size_t) t.r.p.getLatencySamples();
    res.lagMs = t.r.p.trigLagWorstMs.load();
    res.hits = t.r.p.trigHits.load();
    for (size_t k = 1; k < at.size(); ++k)   // the first kick is skipped: the curve starts from rest
    {
        double peak = 0.0;
        for (size_t i = 0; i < (size_t) (0.4 * sr); ++i) peak = std::max(peak, (double) std::fabs(sc[0][at[k] + i]));
        size_t onset = at[k];
        while (std::fabs(sc[0][onset]) < 0.02 * peak) ++onset;   // the first sample that is audibly there: 34 dB under its own peak
        double worst = 0.0;
        for (size_t i = onset + latency; i < onset + latency + (size_t) (windowSeconds * sr); ++i) worst = std::max(worst, (double) std::fabs(out[0][i]));
        res.worstDb = std::max(res.worstDb, 20.0 * std::log10(std::max(1e-9, worst)));
        ++res.kicksSeen;
    }
    return res;
}

static void testKickOverlap()
{
    section("17. Kick start: the sound under the kick, from its first audible sample (Audio trigger, sound = full-scale DC)");
    constexpr double sr = 48000.0;
    struct Case { KickKind kind; bool full; };
    const Case cases[] = { { { "click + body", 0, 0.9f }, false }, { { "hard-start sine", 1, 0.9f }, false }, { { "slow attack", 2, 0.9f }, false },
                           { { "click, body 4 ms later", 4, 0.9f }, false }, { { "quiet click + body", 0, 0.2f }, false },
                           { { "click only (Full band)", 3, 0.9f }, true } };
    for (const float smoothMs : { 0.f, 20.f })
    for (const auto& c : cases)
    {
        // pass 1 with no pre-duck: how late is this kick found?
        const auto first = measureOverlap(c.kind, 0.f, sr, 0.005, c.full, -24.f, smoothMs);
        const float pre = FreeLfoProcessor::recommendedPreMs(first.lagMs);
        // pass 2 with the recommended pre-duck
        const auto safe = measureOverlap(c.kind, pre, sr, 0.005, c.full, -24.f, smoothMs);
        std::printf("    Smooth %2.0f ms  %-24s found %4.2f ms late; no pre-duck: %6.1f dB; Pre-duck %4.1f ms: %7.1f dB\n", smoothMs, c.kind.name, first.lagMs, first.worstDb, pre, safe.worstDb);
        check(safe.hits == 5 && safe.kicksSeen == 4, fmt("Smooth %.0f, %s: every kick is found", smoothMs, c.kind.name), fmt("%u hits", safe.hits));
        check(safe.worstDb < -60.0, fmt("Smooth %.0f, %s: with the recommended Pre-duck the sound is 60 dB down from the kick's first sample on", smoothMs, c.kind.name), fmt("loudest %.1f dB", safe.worstDb));
    }
    {   // the same through the other signal paths (the quick, hard cases)
        const char* names[] = { "single band", "Multiband crossover", "Linear phase", "Adaptive" };
        for (int path = 1; path <= 3; ++path)
            for (const KickKind kind : { KickKind { "click + body", 0, 0.9f }, KickKind { "click, body 4 ms later", 4, 0.9f } })
            {
                const auto first = measureOverlap(kind, 0.f, sr, 0.005, false, -24.f, 20.f, path);
                const float pre = FreeLfoProcessor::recommendedPreMs(first.lagMs);
                const auto safe = measureOverlap(kind, pre, sr, 0.005, false, -24.f, 20.f, path);
                std::printf("    %-20s %-24s found %4.2f ms late; Pre-duck %4.1f ms: %7.1f dB\n", names[path], kind.name, first.lagMs, pre, safe.worstDb);
                check(safe.hits == 5 && safe.worstDb < -60.0, fmt("%s, %s: 60 dB down from the kick's first sample on", names[path], kind.name), fmt("%u hits, loudest %.1f dB", safe.hits, safe.worstDb));
            }
    }
    {   // and the other half of the proof: it is not just always silent: with nothing near a kick, the sound passes at full level
        const auto r = measureOverlap({ "click + body", 0, 0.9f }, 5.f, sr, 0.005, false, 6.f);   // threshold above any kick: nothing is found
        check(r.hits == 0 && r.worstDb > -0.1, "control: with no kick found, the sound plays at full level (the test would see a leak)", fmt("%u hits, %.1f dB", r.hits, r.worstDb));
    }
    {   // the recommendation is the shortest that works, not just a big number
        const KickKind k { "click + body", 0, 0.9f };
        const auto none = measureOverlap(k, 0.f, sr, 0.005, false, -24.f, 20.f);
        check(none.worstDb > -3.0, "without a Pre-duck the first samples of a kick do get through (this is why the panel shows the lag)", fmt("%.1f dB", none.worstDb));
    }
}

// Everything added with Align, Ring mod, Spectral duck, Adaptive and the kick-start work, under rough conditions
static void testNewFeaturesRobust()
{
    section("18. New features: allocations, odd rates and block sizes, saved state");
    const char* names[] = { "Align 6 ms", "Ring mod", "Spectral duck", "Adaptive", "all on", "auto align running" };
    for (double sr : { 44100.0, 48000.0, 96000.0, 192000.0 })
        for (int feature = 0; feature < 6; ++feature)
            for (int block : { 64, 480, 1024 })
            {
                Rig r(sr, block);
                juce::AudioProcessor::BusesLayout layout;
                layout.inputBuses = { juce::AudioChannelSet::stereo(), juce::AudioChannelSet::stereo() };
                layout.outputBuses = { juce::AudioChannelSet::stereo() };
                if (! r.p.setBusesLayout(layout))
                {
                    check(false, fmt("%s, %.0f Hz, block %d: sidechain layout rejected", names[feature], sr, block));
                    continue;
                }
                r.p.prepareToPlay(sr, block);
                r.param("trigger", 1.f); r.param("trigPre", 5.f);
                if (feature == 0 || feature == 4) r.param("alignMs", 6.f);
                if (feature == 1 || feature == 4) { r.param("ringLen", 90.f); r.param("ringAmt", 0.8f); r.param("ringSmooth", 0.5f); }
                if (feature == 2 || feature == 4) r.param("spectraAmt", 0.8f);
                if (feature == 3 || feature == 4) r.param("adaptive", 1.f);
                r.p.updateLatency();
                if (feature == 5) r.p.alignStart();
                const double beat = 60.0 / kTestBpm;
                long n = 0; bool finite = true; float peak = 0.f;
                // Include the first hit and the entire one-second Auto align capture in the allocation check.
                const int blocks = (int) std::ceil(sr * 1.1 / block);
                {
                    juce::AudioBuffer<float> buf(4, block); juce::MidiBuffer midi;
                    t_isAudioThread = true; g_allocs = 0; g_otherThreadAllocs = 0; g_countAllocs = true;
                    for (int b = 0; b < blocks; ++b)
                    {
                        for (int i = 0; i < block; ++i, ++n)
                        {
                            const double into = std::fmod((double) n / sr, beat);
                            const float k = (float) (std::sin(2.0 * juce::MathConstants<double>::pi * 55.0 * into) * std::exp(-into / 0.1));
                            const float s = 0.4f * (float) std::sin(2.0 * juce::MathConstants<double>::pi * 55.0 * (double) n / sr);
                            buf.setSample(0, i, s); buf.setSample(1, i, s); buf.setSample(2, i, k); buf.setSample(3, i, k);
                        }
                        r.p.processBlock(buf, midi);
                        for (int c = 0; c < 2; ++c)
                            for (int i = 0; i < block; ++i)
                            {
                                const float v = buf.getSample(c, i);
                                finite = finite && std::isfinite(v);
                                peak = std::max(peak, std::fabs(v));
                            }
                    }
                    g_countAllocs = false; t_isAudioThread = false;
                }
                const bool aligned = feature == 5 ? r.p.alignState() == FreeLfoProcessor::alignReady
                                   : (feature != 3 && feature != 4) || r.p.adaptReadMs.load() >= 0.f;
                const auto hits = r.p.trigHits.load();
                check(finite && peak > 0.1f && peak <= 0.4001f && hits >= 2 && aligned && g_allocs.load() == 0,
                      fmt("%s, %.0f Hz, blocks of %d: kicks detected, signal present and bounded, no C++ allocations", names[feature], sr, block),
                      fmt("finite %d, peak %.5f, %u hits, alignment ok %d, %ld allocations", (int) finite, peak, hits, (int) aligned, g_allocs.load()));
            }
    {   // the new settings are saved and come back; a project from before them loads with them off
        Rig a;
        a.param("ringLen", 90.f); a.param("ringSens", 0.75f); a.param("trigger", 1.f);
        a.param("alignMs", 7.5f); a.param("ringAmt", 0.6f); a.param("ringSmooth", 0.3f); a.param("adaptive", 1.f);
        a.param("spectraAmt", 0.7f); a.param("spectraLen", 220.f); a.param("trigFull", 1.f); a.param("trigPre", 9.f);
        juce::MemoryBlock saved; a.p.getStateInformation(saved);
        Rig b; b.p.setStateInformation(saved.getData(), (int) saved.getSize());
        auto get = [](Rig& x, const char* id) { return x.p.apvts.getRawParameterValue(id)->load(); };
        check(std::fabs(get(b, "alignMs") - 7.5f) < 0.01f && std::fabs(get(b, "ringAmt") - 0.6f) < 0.01f && get(b, "adaptive") > 0.5f
              && std::fabs(get(b, "spectraAmt") - 0.7f) < 0.01f && std::fabs(get(b, "spectraLen") - 220.f) < 0.5f && get(b, "trigFull") > 0.5f
              && std::fabs(get(b, "ringLen") - 90.f) < 0.5f && std::fabs(get(b, "ringSens") - 0.75f) < 0.001f
              && std::fabs(get(b, "ringSmooth") - 0.3f) < 0.001f && get(b, "trigger") > 0.5f
              && std::fabs(get(b, "trigPre") - 9.f) < 0.01f, "Align, Ring mod, Spectral duck, Adaptive, Full band and Pre-duck survive a save and load");
        // an old project: the state with those settings removed
        auto xml = juce::AudioProcessor::getXmlFromBinary(saved.getData(), (int) saved.getSize());
        bool ok = xml != nullptr;
        if (ok)
        {
            const juce::StringArray gone { "trigger", "trigPre", "trigHold", "trigThresh", "ringLen", "ringSens", "alignMs", "ringAmt", "ringSmooth", "adaptive", "spectraAmt", "spectraLen", "trigFull" };
            for (int i = xml->getNumChildElements() - 1; i >= 0; --i)
                if (auto* c = xml->getChildElement(i); c->hasTagName("PARAM") && gone.contains(c->getStringAttribute("id"))) xml->removeChildElement(c, true);
            juce::MemoryBlock old; juce::AudioProcessor::copyXmlToBinary(*xml, old);
            // Reuse the populated instance so stale values cannot hide behind fresh defaults.
            b.p.setStateInformation(old.getData(), (int) old.getSize());
            for (const auto& id : gone)
            {
                auto* param = b.p.apvts.getParameter(id);
                ok = ok && param && std::fabs(param->getValue() - param->getDefaultValue()) < 1e-5f;
            }
            check(ok && b.p.wantedLatency() == 0, "loading a pre-Trigger project resets the newer settings and removes their latency");
        }
        else check(false, "state could be read as XML for the old-project check");
    }
}

static void testBandPictureInPieces()
{
    section("20. Band picture drawn a frame at a time");
    // as the window does it, it must come out as if it had all been filtered at once
    for (const float slopeIndex : { 2.f, 5.f })
        for (const float split : { 60.f, 200.f })
        {
            const double sr = 48000.0;
            auto make = [&](bool pieces) {
                auto r = std::make_unique<Rig>(sr, 512);
                juce::AudioProcessor::BusesLayout layout;
                layout.inputBuses = { juce::AudioChannelSet::stereo(), juce::AudioChannelSet::stereo() };
                layout.outputBuses = { juce::AudioChannelSet::stereo() };
                r->p.setBusesLayout(layout); r->p.prepareToPlay(sr, 512);
                r->param("mb", 1.f); r->param("xLow", split); r->param("slopeLow", slopeIndex); r->p.editorOpen.store(true);
                juce::AudioBuffer<float> buf(4, 512); juce::MidiBuffer midi;
                long n = 0;
                for (int b = 0; b < 200; ++b)
                {
                    for (int i = 0; i < 512; ++i, ++n)
                    {
                        const double into = std::fmod((double) n / sr, 60.0 / kTestBpm);
                        const float k = (float) (std::sin(2.0 * juce::MathConstants<double>::pi * (50.0 * into + 2.4 * (1.0 - std::exp(-into / 0.02)))) * std::exp(-into / 0.09));
                        for (int c = 0; c < 4; ++c) buf.setSample(c, i, k);
                    }
                    r->p.processBlock(buf, midi);
                    r->host.ppq += 512.0 * kTestBpm / 60.0 / sr;
                    if (pieces) r->p.refreshBandKick(0);
                }
                r->p.refreshBandKick(0);
                return r;
            };
            const auto a = make(true), b = make(false);
            float worst = 0.f, loudest = 0.f;
            for (int i = 0; i < FreeLfoProcessor::waveBins; ++i)
            {
                worst = std::max(worst, std::fabs(a->p.bandScMax[0][(size_t) i].load() - b->p.bandScMax[0][(size_t) i].load()));
                loudest = std::max(loudest, std::fabs(b->p.bandScMax[0][(size_t) i].load()));
            }
            check(loudest > 0.2f && worst < 0.02f, fmt("split %.0f Hz, slope %.0f: filtered a frame at a time it looks the same as all at once", split, slopeIndex),
                  fmt("largest difference %.4f of full scale, kick %.2f", worst, loudest));
        }
}

static void testPlaybackRegressions()
{
    section("Playback, kick protection and small buffers");
    const auto kick = makeKick({ "hard start", 1, 0.9f }, 72000, { 14400, 52800 }, 48000.);
    const auto bass = sine(72000, 55., 48000., 1.f);
    for (int path = 0; path < 5; ++path)
    {
        ScRig t;
        auto& r = t.r;
        Envelope e;
        e.points = { { 0.f, 0.f }, { 0.2f, 0.f }, { 0.7f, 1.f }, { 1.f, 0.f } };
        r.allCurves(e);
        r.param("trigger", 1.f);
        r.param("trigPre", 4.f);
        r.param("mode", 1.f);
        r.param("hz", 2.f);
        for (auto id : { "smooth", "smoothL", "smoothM", "smoothH" }) r.param(id, 20.f);
        if (path > 0 && path < 4) { r.param("mb", 1.f); r.param("mbEngine", (float) (path - 1)); }
        if (path == 4) r.param("adaptive", 1.f);
        r.param("spectraAmt", 1.f);
        r.p.updateLatency();
        const auto out = t.render(bass, kick, { 128 });
        float peak = 0.f;
        for (size_t hit : { 14400u, 52800u })
            for (size_t i = 0; i < 240; ++i)
                peak = std::max(peak, std::abs(out[0][hit + (size_t) r.p.getLatencySamples() + i]));
        const char* names[] = { "Full Band", "Crossover", "Dynamic EQ", "Linear phase", "Adaptive" };
        check(peak < 1e-3f && maxAbs(out[0], 35000) > 0.5f && r.p.trigHits.load() == 2,
              fmt("%s with Spectral duck: first 5 ms under both kicks stay down at least 60 dB", names[path]),
              fmt("peak %.2f dBFS", db(peak)));
    }

    for (int path = 0; path < 4; ++path)
    {
        ScRig t;
        auto& r = t.r;
        r.allCurves(flatCurve(1.f));
        if (path == 0) { r.param("trigger", 1.f); r.param("trigPre", 20.f); }
        if (path == 1) r.param("adaptive", 1.f);
        if (path == 2) { r.param("mb", 1.f); r.param("mbEngine", 2.f); }
        if (path == 3) r.param("alignMs", 18.f);
        r.p.updateLatency();
        auto play = [&](float level) { return t.render(dc(48000, level), dc(48000, 0.f), { 128, 31 }); };
        play(0.5f);
        r.param("bypass", 1.f);
        play(0.f);
        r.param("bypass", 0.f);
        const float peak = maxAbs(play(0.f)[0]);
        r.param("bypass", 1.f);
        play(0.5f);
        r.param("bypass", 0.f);
        const float diff = maxDiff(play(0.5f)[0], Sig(48000, 0.5f));
        const char* names[] = { "Pre-duck", "Adaptive", "Linear phase", "Delay" };
        check(peak < 1e-6f && diff < 1e-6f, fmt("%s: no replay or dropout when leaving bypass", names[path]),
              fmt("peak %.6f, steady deviation %.6f", peak, diff));
    }

    for (bool multi : { false, true })
    {
        auto run = [&](bool pinned, bool editor) {
            ScRig t;
            auto& r = t.r;
            r.p.editorOpen.store(editor);
            r.param("trigger", 1.f);
            r.param("trigPre", 10.f);
            r.param("mb", multi ? 1.f : 0.f);
            r.param("mbLink", 1.f);
            const char* hz = multi ? "hzM" : "hz";
            r.param(multi ? "modeM" : "mode", 1.f);
            r.param(hz, 8.f);
            Envelope pin;
            pin.points = { { 0.f, 1.f }, { pinned ? 0.08f : 0.04f, 0.f }, { 1.f, 1.f } };
            pin.points[1].kick = pinned;
            r.allCurves(pin);
            t.render(dc(4800, 1.f), dc(4800, 0.f), { 128 });
            r.param(hz, 4.f);
            return t.render(dc(72000, 1.f), kick, { 128 })[0];
        };
        const auto plain = run(false, false), closed = run(true, false), open = run(true, true);
        check(maxDiff(plain, closed, 4800) < 1e-6f && maxDiff(open, closed) == 0.f && std::abs(closed[14880]) < 0.01f,
              fmt("%s: automated pin follows Rate with no UI frame, same as a hand-placed point", multi ? "Multiband" : "Full Band"));
    }
    {
        ScRig t;
        Envelope pin;
        pin.points = { { 0.f, 1.f }, { 0.08f, 0.f }, { 1.f, 1.f } };
        pin.points[1].kick = true;
        t.r.allCurves(pin);
        t.r.param("trigger", 1.f);
        juce::AudioBuffer<float> buf(4, 128); buf.clear();
        juce::MidiBuffer midi;
        g_allocs = 0; t_isAudioThread = true; g_countAllocs = true;
        for (int i = 0; i < 100; ++i)
        {
            t.r.host.bpm = 90 + i;
            t.r.p.processBlock(buf, midi);
        }
        g_countAllocs = false; t_isAudioThread = false;
        check(g_allocs.load() == 0, "Pinned curve changes require no audio-thread allocations");
    }

    for (int engine = 0; engine < 3; ++engine)
    {
        auto sweep = [&](std::vector<int> sizes) {
            Rig r;
            r.param("mb", 1.f); r.param("mbEngine", (float) engine); r.param("soloL", 1.f);
            r.allCurves(flatCurve(1.f));
            const auto tone = sine(48000, 500., 48000.);
            r.render(tone, sizes);
            r.param("xLow", 900.f);
            return r.render(tone, sizes)[0];
        };
        const auto reference = sweep({ 128 });
        const float d = std::max(maxDiff(reference, sweep({ 16 })), maxDiff(reference, sweep({ 31, 16, 63, 32 })));
        check(d < 1e-5f && rms(reference, 36000) > 0.2, fmt("Engine %d: split glide matches across 16, 128 and variable blocks", engine),
              fmt("max difference %.6g", d));
    }

    for (int size : { 64, 512, 2048 })
    {
        ScRig t;
        auto& r = t.r;
        r.param("depth", 0.f);
        const auto silent = dc(48000, 0.f);
        t.render(silent, silent, { size });
        const auto shifted = sineWave(48000, 48000., 50., 0.003, 0.5f);
        const auto sc = kicks(48000, { 14400 }, 48000.);
        int changes[2] {};
        for (int attempt = 0; attempt < 2; ++attempt)
        {
            r.param("adaptive", 1.f);
            const auto out = t.render(shifted, sc, { size });
            int first = 19500;
            while (first < 32000 && std::abs(out[0][(size_t) first] - shifted[0][(size_t) first - 9600]) < 1e-5f) ++first;
            changes[attempt] = first;
            r.param("adaptive", 0.f);
            t.render(silent, silent, { size });
        }
        check(changes[0] >= 24000 && changes[0] < 24100 && changes[0] == changes[1],
              fmt("Adaptive starts at the delayed kick after enabling and re-enabling, blocks of %d", size),
              fmt("first changes at %d and %d", changes[0], changes[1]));
    }

    {
        ScRig t;
        t.r.param("mb", 1.f); t.r.param("xLow", 80.f);
        t.r.p.editorOpen.store(true);
        t.render(bass, sine(72000, 500., 48000.), { 128 });
        auto peak = [&] {
            t.r.p.refreshBandKick(0);
            float v = 0.f;
            for (auto& sample : t.r.p.bandScMax[0]) v = std::max(v, sample.load());
            return v;
        };
        const float before = peak();
        t.r.param("xLow", 900.f);
        const float after = peak();
        check(after > 0.4f && before < 0.15f, "Held band picture responds to split changes without new samples",
              fmt("peak %.3f to %.3f", before, after));
    }
}

static void testEffectPictures()
{
    section("21. Spectral duck and Ring mod on the graph while the Kick FX panel is open");
    const double sr = 48000.0, beat = 60.0 / kTestBpm;
    for (const bool multiband : { false, true })
    {
        Rig r(sr, 512);
        juce::AudioProcessor::BusesLayout layout;
        layout.inputBuses = { juce::AudioChannelSet::stereo(), juce::AudioChannelSet::stereo() };
        layout.outputBuses = { juce::AudioChannelSet::stereo() };
        r.p.setBusesLayout(layout); r.p.prepareToPlay(sr, 512);
        r.param("spectraAmt", 0.4f); r.param("spectraLen", 100.f); r.param("ringAmt", 1.f); r.param("mb", multiband ? 1.f : 0.f);
        r.p.editorOpen.store(true); r.p.effectPanelOpen.store(true);
        juce::AudioBuffer<float> buf(4, 512); juce::MidiBuffer midi; long n = 0;
        for (int b = 0; b < 300; ++b)
        {
            for (int i = 0; i < 512; ++i, ++n)
            {
                const double into = std::fmod((double) n / sr, beat);
                const float k = 0.9f * (float) (std::sin(2.0 * juce::MathConstants<double>::pi * 55.0 * into) * std::exp(-into / 0.06));
                for (int c = 0; c < 2; ++c) { buf.setSample(c, i, 0.2f); buf.setSample(c + 2, i, k); }
            }
            r.p.processBlock(buf, midi);
            r.host.ppq += 512.0 * kTestBpm / 60.0 / sr;
        }
        const size_t slot = multiband ? 1 : 0;
        auto sliceAt = [&](double seconds) { return (size_t) (seconds / beat * FreeLfoProcessor::waveBins); };
        const float early = r.p.spectraShown[slot][sliceAt(0.025)].load(), after = r.p.spectraShown[slot][sliceAt(0.2)].load();
        const float ducked = r.p.ringLow[slot][sliceAt(0.01)].load(), open = r.p.ringLow[slot][sliceAt(0.4)].load();
        check(std::fabs(early - 0.4f) < 0.01f && after < 0.01f && ducked < 0.3f && open > 0.9f,
              fmt("%s: the strip is on under the kick and gone after its length, the Ring mod line dips and comes back", multiband ? "Multiband" : "single band"),
              fmt("strip %.2f then %.2f, gain %.2f then %.2f", early, after, ducked, open));
    }
}

static void testRingLength()
{
    section("22. Ring mod Length and Sensitivity");
    const double sr = 48000.0, beat = 0.46;
    // a long 45 Hz kick under a constant sound: the output is the gain
    auto run = [&](float lengthMs, float sens) {
        Rig r(sr, 512);
        juce::AudioProcessor::BusesLayout layout;
        layout.inputBuses = { juce::AudioChannelSet::stereo(), juce::AudioChannelSet::stereo() };
        layout.outputBuses = { juce::AudioChannelSet::stereo() };
        r.p.setBusesLayout(layout); r.p.prepareToPlay(sr, 512);
        r.param("depth", 0.f); r.param("ringAmt", 1.f); r.param("ringSmooth", 0.5f); r.param("ringLen", lengthMs); r.param("ringSens", sens);
        juce::AudioBuffer<float> buf(4, 512); juce::MidiBuffer midi; Sig out; long n = 0;
        for (int b = 0; b < 250; ++b)
        {
            for (int i = 0; i < 512; ++i, ++n)
            {
                const double into = std::fmod((double) n / sr, beat);
                const float k = 0.9f * (float) (std::sin(2.0 * juce::MathConstants<double>::pi * 45.0 * into) * std::exp(-into / 0.3));
                for (int c = 0; c < 2; ++c) { buf.setSample(c, i, 0.5f); buf.setSample(c + 2, i, k); }
            }
            r.p.processBlock(buf, midi);
            for (int i = 0; i < 512; ++i) out.push_back(buf.getSample(0, i) / 0.5f);
        }
        return out;
    };
    // the average gain in a stretch after the kicks (seconds after each kick)
    auto gain = [&](const Sig& out, double from, double to) {
        double sum = 0.0; long count = 0;
        for (double kick = beat * 4; kick + beat < (double) out.size() / sr; kick += beat)
            for (long i = (long) ((kick + from) * sr); i < (long) ((kick + to) * sr); ++i) { sum += out[(size_t) i]; ++count; }
        return sum / (double) count;
    };
    const auto whole = run(500.f, 0.5f), shortened = run(100.f, 0.5f), gentle = run(500.f, 0.1f);
    check(gain(whole, 0.15, 0.25) < 0.4, "whole kick: the long tail still holds the sound down", fmt("gain %.2f", gain(whole, 0.15, 0.25)));
    check(gain(shortened, 0.15, 0.4) > 0.999, "Length 100 ms: the sound is fully back after it, however long the kick rings", fmt("gain %.4f", gain(shortened, 0.15, 0.4)));
    check(std::fabs(gain(shortened, 0.005, 0.045) - gain(whole, 0.005, 0.045)) < 0.02, "... and under the hit it ducks as much as before",
          fmt("%.3f against %.3f", gain(shortened, 0.005, 0.045), gain(whole, 0.005, 0.045)));
    check(gain(gentle, 0.15, 0.25) > gain(whole, 0.15, 0.25) + 0.2, "lower Sensitivity: the tail takes much less", fmt("gain %.2f against %.2f", gain(gentle, 0.15, 0.25), gain(whole, 0.15, 0.25)));
}

// ---------------------------------------------------------------------------------------------
// 23. Measurements, the way an audio engineer would test a plugin: level in against level out, distortion, aliasing, latency
// ---------------------------------------------------------------------------------------------
// Pictures of the same measurements, only when LFO_PLOTS_DIR is set: spectrograms of a sweep (a clean plugin is one diagonal line; aliasing
// shows as extra lines folding back) and spectra of a 10 kHz tone, as CSV for a plotting script.
static void writeMeasurementPlots(const juce::File& dir)
{
    constexpr double sr = 48000.0, pi = juce::MathConstants<double>::pi;
    dir.createDirectory();
    struct Case { const char* file; const char* label; float clip; double amp; };
    const Case cases[] = { { "sweep_neutral", "Neutral (clipper off)", 0.f, 0.5 }, { "sweep_soft", "Soft clipper, 1 dB over the ceiling", 1.f, 1.12 },
                           { "sweep_hard", "Hard clipper, 1 dB over the ceiling", 2.f, 1.12 } };
    for (const auto& c : cases)
    {
        Rig r(sr, 512);
        r.param("mb", 1.f); r.param("clip", c.clip);
        r.param("depth", 0.f); r.param("depthL", 0.f); r.param("depthM", 0.f); r.param("depthH", 0.f);
        const size_t n = (size_t) (4.0 * sr);
        Stereo in { Sig(n), Sig(n) };
        double phase = 0.0;
        for (size_t i = 0; i < n; ++i)      // a linear sweep, 20 Hz to 22 kHz: a straight diagonal when the plugin is clean
        {
            const double f = 20.0 + 22000.0 * (double) i / (double) n;
            phase += 2.0 * pi * f / sr;
            in[0][i] = in[1][i] = (float) (c.amp * std::sin(phase));
        }
        const auto out = r.render(in, 512)[0];
        const int frame = 4096, hop = 512, frames = (int) ((n - frame) / hop), wide = 3;
        juce::Image img(juce::Image::RGB, frames * wide, 420, true);
        std::vector<std::complex<double>> a((size_t) frame);
        for (int f = 0; f < frames; ++f)
        {
            for (int i = 0; i < frame; ++i)
                a[(size_t) i] = (double) out[(size_t) (f * hop + i)] * (0.5 - 0.5 * std::cos(2.0 * pi * i / frame));
            zerophase::fft(a, false);
            for (int y = 0; y < 420; ++y)
            {
                const size_t k = (size_t) ((double) (419 - y) / 419.0 * (frame / 2 - 1));
                const double d = 20.0 * std::log10(std::max(1e-12, std::abs(a[k]) * 4.0 / frame));
                const float t = (float) juce::jlimit(0.0, 1.0, (d + 140.0) / 140.0);
                const auto colour = juce::Colour::fromHSV(0.66f - 0.66f * t, 0.9f, t < 0.05f ? 0.15f + t * 8.f : 1.f, 1.f);
                for (int x = 0; x < wide; ++x) img.setPixelAt(f * wide + x, y, colour);
            }
        }
        juce::FileOutputStream stream(dir.getChildFile(juce::String(c.file) + ".png"));
        stream.setPosition(0); stream.truncate();
        juce::PNGImageFormat().writeImageToStream(img, stream);
    }
    // spectra of a 10 kHz tone: neutral, soft and hard clipper 1 dB over the ceiling
    constexpr size_t N = 32768;
    juce::FileOutputStream csv(dir.getChildFile("tone_spectra.csv"));
    csv.setPosition(0); csv.truncate();
    csv.writeText("hz,neutral_db,soft_db,hard_db\n", false, false, nullptr);
    std::vector<std::vector<double>> cols;
    for (const auto& c : cases)
    {
        Rig r(sr, 512);
        r.param("mb", 1.f); r.param("clip", c.clip);
        r.param("depth", 0.f); r.param("depthL", 0.f); r.param("depthM", 0.f); r.param("depthH", 0.f);
        const size_t total = N + 16384;
        Stereo in { Sig(total), Sig(total) };
        for (size_t i = 0; i < total; ++i) in[0][i] = in[1][i] = (float) ((c.clip > 0.f ? 1.12 : 0.89) * std::sin(2.0 * pi * 6827.0 * (double) i / (double) N));
        const auto out = r.render(in, 512)[0];
        std::vector<std::complex<double>> a(N);
        for (size_t i = 0; i < N; ++i) a[i] = (double) out[16384 + i];
        zerophase::fft(a, false);
        std::vector<double> col(N / 2);
        for (size_t k = 0; k < N / 2; ++k) col[k] = 20.0 * std::log10(std::max(1e-9, std::abs(a[k]) * 2.0 / (double) N));
        cols.push_back(col);
    }
    for (size_t k = 0; k < N / 2; k += 8)   // the loudest bin of every group of eight
    {
        double m[3] = { -300, -300, -300 };
        for (size_t j = k; j < k + 8; ++j) for (int c = 0; c < 3; ++c) m[c] = std::max(m[c], cols[(size_t) c][j]);
        csv.writeText(juce::String((double) k * sr / (double) N, 1) + "," + juce::String(m[0], 2) + "," + juce::String(m[1], 2) + "," + juce::String(m[2], 2) + "\n", false, false, nullptr);
    }
}

// More pictures, same switch (LFO_PLOTS_DIR): kick start, crossover and Linear phase, Spectral duck, trigger detection and CPU, as CSV files
static void writeMoreMeasurementPlots(const juce::File& dir)
{
    constexpr double sr = 48000.0, pi = juce::MathConstants<double>::pi;
    dir.createDirectory();
    auto open = [&](const char* name, const char* header) {
        auto f = std::make_unique<juce::FileOutputStream>(dir.getChildFile(name));
        f->setPosition(0); f->truncate();
        f->writeText(juce::String(header) + "\n", false, false, nullptr);
        return f;
    };
    auto row = [](juce::FileOutputStream& f, std::initializer_list<double> v) {
        juce::String line; bool first = true;
        for (double x : v) { line << (first ? "" : ",") << juce::String(x, 5); first = false; }
        f.writeText(line + "\n", false, false, nullptr);
    };

    // 1. Kick start: the kick and the gain the sound gets (DC in, so the output is the gain), with and without Pre-duck
    for (const auto& kind : { KickKind { "click + body", 0, 0.9f }, KickKind { "click, body 4 ms later", 4, 0.9f } })
    {
        std::vector<size_t> at;
        for (int k = 0; k < 5; ++k) at.push_back((size_t) (sr * (0.3 + 0.8 * k)));
        const size_t n = (size_t) (sr * 4.4);
        const auto sc = makeKick(kind, n, at, sr);
        long latency = 0;   // Pre-duck is a small delay the DAW makes up for: the sound comes out that many samples after it went in
        auto run = [&](float pre, float& lag) {
            ScRig t(sr);
            Envelope e; e.points = { { 0.f, 0.f }, { 0.2f, 0.f }, { 0.7f, 1.f }, { 1.f, 0.f } };
            t.r.allCurves(e);
            t.r.param("mode", 1.f); t.r.param("hz", 2.f); t.r.param("depth", 1.f); t.r.param("smooth", 0.f);
            t.r.param("trigger", 1.f); t.r.param("trigThresh", -24.f); t.r.param("trigHold", 50.f); t.r.param("trigPre", pre);
            t.r.p.updateLatency();
            auto out = t.render(dc(n, 1.f), sc, { 512 });
            lag = t.r.p.trigLagWorstMs.load();
            latency = t.r.p.getLatencySamples();
            return out[0];
        };
        float lag = 0.f, unused = 0.f;
        const auto without = run(0.f, lag);
        const float pre = FreeLfoProcessor::recommendedPreMs(lag);
        const auto with = run(pre, unused);
        const long withLatency = latency;
        juce::String name = juce::String("kickstart_") + juce::String(kind.shape) + ".csv";
        auto f = open(name.toRawUTF8(), "t_ms,kick,gain_no_preduck,gain_preduck");
        const size_t k0 = at[3];
        for (long i = -(long) (0.004 * sr); i < (long) (0.016 * sr); ++i)
            row(*f, { (double) i / sr * 1000.0, (double) sc[0][(size_t) ((long) k0 + i)], (double) without[(size_t) ((long) k0 + i)], (double) with[(size_t) ((long) k0 + i + withLatency)] });
        auto m = open((name + ".info").toRawUTF8(), "lag_ms,preduck_ms,latency_ms");
        row(*m, { (double) lag, (double) pre, (double) withLatency / sr * 1000.0 });
    }

    // 2. Crossover bands per slope, and the impulse of Crossover against Linear phase
    {
        auto f = open("crossover.csv", "hz,slope_db,low_db,high_db,sum_db");
        for (int sl = 0; sl < numSlopes; ++sl)
        {
            Crossover x; x.prepare(sr); x.setFrequencies(200.0, 2500.0); x.setSlope((Slope) sl);
            const size_t N = 16384;
            std::vector<std::complex<double>> lo(N), hi(N), sum(N);
            for (size_t i = 0; i < N; ++i) { double o[3]; x.process2(0, i == 0 ? 1.0 : 0.0, o); lo[i] = o[0]; hi[i] = o[2]; sum[i] = o[0] + o[2]; }
            zerophase::fft(lo, false); zerophase::fft(hi, false); zerophase::fft(sum, false);
            for (size_t k = 1; k < N / 2; k += 6)
            {
                const double hz = (double) k * sr / (double) N;
                if (hz < 20.0) continue;
                row(*f, { hz, (double) sl, 20.0 * std::log10(std::max(1e-9, std::abs(lo[k]))), 20.0 * std::log10(std::max(1e-9, std::abs(hi[k]))), 20.0 * std::log10(std::max(1e-9, std::abs(sum[k]))) });
            }
        }
        auto g = open("impulse.csv", "t_ms,crossover,linear_phase");
        Sig xo, lin; long xoLat = 0, linLat = 0;
        for (int engine : { 0, 2 })
        {
            Rig r(sr, 512);
            r.param("mb", 1.f); r.param("mbEngine", (float) engine);
            r.param("depth", 0.f); r.param("depthL", 0.f); r.param("depthM", 0.f); r.param("depthH", 0.f);
            r.p.updateLatency();
            Stereo in { Sig(12000), Sig(12000) };
            in[0][1000] = in[1][1000] = 1.f;
            (engine == 0 ? xo : lin) = r.render(in, 512)[0];
            (engine == 0 ? xoLat : linLat) = r.p.getLatencySamples();
        }
        for (long i = 900; i < 1000 + linLat + 700; ++i) row(*g, { (double) (i - 1000) / sr * 1000.0, (double) xo[(size_t) i], (double) lin[(size_t) i] });
    }

    // 3. Spectral duck: spectrum of a saw under a kick (off and on), and how the cut comes and goes for three lengths
    {
        const size_t n = (size_t) (sr * 1.2), k0 = (size_t) (sr * 0.3);
        const auto kick = kicks(n, { k0 }, sr);
        Stereo saw { Sig(n), Sig(n) };
        for (size_t i = 0; i < n; ++i)   // a saw at 55 Hz: every harmonic, so the picture shows which ones are cut
        {
            double v = 0.0;
            for (int h = 1; h <= 90; ++h) v += std::sin(2.0 * pi * 55.0 * h * (double) i / sr) / h;
            saw[0][i] = saw[1][i] = (float) (0.35 * v);
        }
        auto run = [&](float amount, float len) { ScRig t(sr); t.r.param("depth", 0.f); t.r.param("spectraAmt", amount); t.r.param("spectraLen", len); return t.render(saw, kick, { 512 })[0]; };
        const auto off = run(0.f, 250.f), on = run(1.f, 250.f);
        const size_t N = 8192, from = k0 + (size_t) (0.03 * sr);
        std::vector<std::complex<double>> a(N), b(N);
        for (size_t i = 0; i < N; ++i) { const double w = 0.5 - 0.5 * std::cos(2.0 * pi * (double) i / (double) N); a[i] = off[from + i] * w; b[i] = on[from + i] * w; }
        zerophase::fft(a, false); zerophase::fft(b, false);
        auto f = open("spectralduck_spectrum.csv", "hz,off_db,on_db");
        for (size_t k = 2; k < N / 2 && (double) k * sr / (double) N < 1200.0; ++k)
            row(*f, { (double) k * sr / (double) N, 20.0 * std::log10(std::max(1e-9, std::abs(a[k]) * 4.0 / (double) N)), 20.0 * std::log10(std::max(1e-9, std::abs(b[k]) * 4.0 / (double) N)) });
        const auto l100 = run(1.f, 100.f), l250 = run(1.f, 250.f), l500 = run(1.f, 500.f);
        auto g = open("spectralduck_time.csv", "t_ms,kick,len100,len250,len500");
        for (size_t t = 0; t + 480 <= n - k0 && t < (size_t) (0.7 * sr); t += 480)   // 10 ms steps: the loudest low-end level in each, relative to the uncut sound
        {
            auto level = [&](const Sig& x) { double e = 0.0, r0 = 0.0; for (size_t i = t; i < t + 480; ++i) { e += (double) x[k0 + i] * x[k0 + i]; r0 += (double) off[k0 + i] * off[k0 + i]; } return 10.0 * std::log10(std::max(1e-12, e / std::max(1e-12, r0))); };
            double kp = 0.0; for (size_t i = t; i < t + 480; ++i) kp = std::max(kp, (double) std::fabs(kick[0][k0 + i]));
            row(*g, { (double) t / sr * 1000.0, kp, level(l100), level(l250), level(l500) });
        }
    }

    // 5. Trigger detection: the kick, what the detector hears, where it fires
    {
        struct T { const char* file; KickKind kind; bool full; };
        const T cases[] = { { "trigger_0.csv", { "click + body", 0, 0.9f }, false }, { "trigger_2.csv", { "slow attack", 2, 0.9f }, false },
                            { "trigger_4.csv", { "click, body 4 ms later", 4, 0.9f }, false }, { "trigger_3.csv", { "click only", 3, 0.9f }, true } };
        for (const auto& c : cases)
        {
            const size_t n = (size_t) (sr * 0.5), k0 = (size_t) (sr * 0.05);
            const auto kick = makeKick(c.kind, n, { k0 }, sr);
            TriggerDetector d; d.prepare(sr); d.setThresholdDb(-24.0); d.setHoldMs(50.0); d.setFullBand(c.full);
            auto f = open(c.file, "t_ms,kick,heard,found");
            double foundAt = -1.0, onset = -1.0;
            for (size_t i = 0; i < (size_t) (0.04 * sr) + k0; ++i)
            {
                const bool hit = d.process((double) kick[0][i]);
                if (hit && foundAt < 0.0) foundAt = ((double) i - (double) k0) / sr * 1000.0;
                if (onset < 0.0 && i >= k0 && std::fabs(kick[0][i]) > 0.02f) onset = ((double) i - (double) k0) / sr * 1000.0;
                if (i + (size_t) (0.004 * sr) >= k0) row(*f, { ((double) i - (double) k0) / sr * 1000.0, (double) kick[0][i], d.level(), hit ? 1.0 : 0.0 });
            }
            auto m = open((juce::String(c.file) + ".info").toRawUTF8(), "found_ms,onset_ms,threshold");
            row(*m, { foundAt, onset, std::pow(10.0, -24.0 / 20.0) });
        }
    }

    // 6. CPU: average share of one core, per feature and sample rate (stereo, blocks of 512, kick in the sidechain)
    {
        struct Feat { const char* name; std::function<void(Rig&)> set; };
        const Feat feats[] = {
            { "Single band", [](Rig&) {} },
            { "Multiband Crossover", [](Rig& r) { r.param("mb", 1.f); r.param("mbEngine", 0.f); } },
            { "Multiband Dynamic EQ", [](Rig& r) { r.param("mb", 1.f); r.param("mbEngine", 1.f); } },
            { "Multiband Linear phase", [](Rig& r) { r.param("mb", 1.f); r.param("mbEngine", 2.f); } },
            { "Single + Trigger", [](Rig& r) { r.param("trigger", 1.f); } },
            { "Single + Spectral duck", [](Rig& r) { r.param("spectraAmt", 1.f); } },
            { "Single + Ring mod", [](Rig& r) { r.param("ringAmt", 1.f); } },
            { "Single + Adaptive", [](Rig& r) { r.param("adaptive", 1.f); } },
            { "Everything on (Dynamic EQ)", [](Rig& r) { r.param("mb", 1.f); r.param("mbEngine", 1.f); r.param("trigger", 1.f); r.param("spectraAmt", 1.f); r.param("ringAmt", 1.f); r.param("adaptive", 1.f); r.param("clip", 1.f); } },
        };
        auto f = open("cpu.csv", "feature,sample_rate,percent");
        for (const auto& feat : feats)
            for (const double rate : { 44100.0, 48000.0, 96000.0, 192000.0 })
            {
                const size_t n = (size_t) (rate * 3.0);
                std::vector<size_t> at;
                for (double t = 0.1; t < 2.9; t += 0.46) at.push_back((size_t) (rate * t));
                const auto kick = makeKick({ "k", 0, 0.9f }, n, at, rate);
                const auto in = noise(n, 5, 0.3f);
                double best = 1e9;
                for (int rep = 0; rep < 2; ++rep)
                {
                    ScRig t(rate);
                    feat.set(t.r); t.r.param("depth", 1.f); t.r.p.updateLatency();
                    const auto t0 = std::chrono::steady_clock::now();
                    t.render(in, kick, { 512 });
                    best = std::min(best, std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
                }
                f->writeText(juce::String(feat.name) + "," + juce::String(rate, 0) + "," + juce::String(100.0 * best / 3.0, 3) + "\n", false, false, nullptr);
            }
    }
}

static void testMeasurements()
{
    section("23. Measurements: level in vs out, distortion (THD+N), aliasing, reported latency");
    constexpr double sr = 48000.0;
    constexpr size_t N = 32768;                       // analysed stretch; test tones sit exactly on FFT bins, so nothing leaks
    constexpr double pi = juce::MathConstants<double>::pi;
    struct Setup { const char* name; bool mb; float engine; };
    const Setup setups[] = { { "single band", false, 0.f }, { "Multiband crossover", true, 0.f }, { "Multiband Dynamic EQ", true, 1.f }, { "Multiband Linear phase", true, 2.f } };
    auto make = [&](const Setup& s) {
        auto r = std::make_unique<Rig>(sr, 512);
        r->param("mb", s.mb ? 1.f : 0.f); r->param("mbEngine", s.engine);
        r->param("depth", 0.f); r->param("depthL", 0.f); r->param("depthM", 0.f); r->param("depthH", 0.f);
        r->p.updateLatency();
        return r;
    };
    // plays a sine of `bin` (on the analysis grid) at `amp`; returns the last N samples of the left channel
    auto play = [&](Rig& r, int bin, double amp, float depth = 0.f) {
        r.param("depth", depth); r.param("depthL", depth); r.param("depthM", depth); r.param("depthH", depth);
        const size_t total = N + 16384;
        Stereo in { Sig(total), Sig(total) };
        for (size_t i = 0; i < total; ++i) in[0][i] = in[1][i] = (float) (amp * std::sin(2.0 * pi * (double) bin * (double) i / (double) N));
        const auto out = r.render(in, 512);
        return Sig(out[0].begin() + 16384, out[0].end());
    };
    auto spectrum = [&](const Sig& x) {
        std::vector<std::complex<double>> a(x.size());
        for (size_t i = 0; i < x.size(); ++i) a[i] = (double) x[i];
        zerophase::fft(a, false);
        std::vector<double> mag(x.size() / 2 + 1);
        for (size_t k = 0; k < mag.size(); ++k) mag[k] = std::abs(a[k]) * 2.0 / (double) x.size();   // amplitude of a sine in that bin
        return mag;
    };
    // everything that is not the test tone, against the tone, in dB; harmonics counted apart from noise
    auto thdn = [&](const Sig& x, int bin) {
        const auto m = spectrum(x);
        double rest = 0.0;
        for (size_t k = 1; k < m.size(); ++k) if ((int) k != bin) rest += m[k] * m[k];
        return 10.0 * std::log10(std::max(1e-30, rest)) - 20.0 * std::log10(std::max(1e-30, m[(size_t) bin]));
    };
    auto rmsDb = [&](const Sig& x) { double e = 0.0; for (float v : x) e += (double) v * v; return 10.0 * std::log10(std::max(1e-30, e / (double) x.size())); };

    // a) level in against level out: a straight line of slope 1 from -100 dBFS up (what the "dynamics" graph shows for a compressor)
    std::printf("    level out against level in (1 kHz, gain 0 dB / flat curve at 50%%):\n");
    for (const auto& setup : setups)
    {
        auto r = make(setup);
        const int bin = 683;   // about 1 kHz
        double worstUnity = 0.0, worstHalf = 0.0;
        std::string line;
        for (int level = -100; level <= 0; level += 20)
        {
            const double amp = std::pow(10.0, level / 20.0);
            const double inDb = 20.0 * std::log10(amp) - 3.0103;   // RMS of a sine
            const double unity = rmsDb(play(*r, bin, amp)) - inDb;
            worstUnity = std::max(worstUnity, std::fabs(unity));
        }
        r->allCurves(flatCurve(0.5f));
        for (int level = -100; level <= 0; level += 20)
        {
            const double amp = std::pow(10.0, level / 20.0);
            const double inDb = 20.0 * std::log10(amp) - 3.0103;
            worstHalf = std::max(worstHalf, std::fabs(rmsDb(play(*r, bin, amp, 1.f)) - inDb + 6.0206));   // a curve at 50% at full depth is -6.02 dB
        }
        std::printf("      %-24s worst error: neutral %.4f dB, curve at 50%% %.4f dB (-100 to 0 dBFS)\n", setup.name, worstUnity, worstHalf);
        check(worstUnity < 0.05 && worstHalf < 0.05, fmt("%s: output level follows input level over 100 dB with a slope of exactly 1", setup.name),
              fmt("neutral %.4f dB, 50%% %.4f dB", worstUnity, worstHalf));
    }

    // b) distortion plus noise of the neutral plugin, at three frequencies and two levels
    std::printf("    distortion + noise, neutral (dB below the tone):\n");
    for (const auto& setup : setups)
    {
        auto r = make(setup);
        double worst = -400.0;
        for (const int bin : { 69, 683, 6827 })              // about 100 Hz, 1 kHz, 10 kHz
            for (const double amp : { 0.891, 0.1 })           // -1 dBFS, -20 dBFS
                worst = std::max(worst, thdn(play(*r, bin, amp), bin));
        std::printf("      %-24s THD+N worst %7.1f dB\n", setup.name, worst);
        check(worst < -100.0, fmt("%s: neutral THD+N is below -100 dB", setup.name), fmt("%.1f dB", worst));
    }

    // c) the output clipper (the one part that distorts on purpose): what it adds, and how much of that is aliasing
    std::printf("    output clipper, harmonics and what folds back (aliasing), dB below the tone:\n");
    for (const double amp : { 0.95, 1.12, 2.0 })              // -0.4 dBFS (the soft clipper's shoulder), +1 dB and +6 dB over the ceiling
        for (const int mode : { 1, 2 })
        for (const int bin : { 2731, 6827, 10923 })           // about 4, 10 and 16 kHz
        {
            if (mode == 2 && amp < 1.0) continue;             // the hard clipper does nothing below the ceiling
            auto r = make(setups[1]);
            r->param("clip", (float) mode);
            const auto m = spectrum(play(*r, bin, amp));
            double harmonics = 0.0, alias = 0.0, aliasWorst = 0.0;
            for (int k = 2; k <= 60; ++k)
            {
                long folded = (long) k * bin % (long) N;
                if (folded > (long) N / 2) folded = (long) N - folded;
                const double e = m[(size_t) folded] * m[(size_t) folded];
                if ((double) k * bin < (double) N / 2.0) harmonics += e;
                else { alias += e; aliasWorst = std::max(aliasWorst, e); }
            }
            const double tone = m[(size_t) bin] * m[(size_t) bin];
            std::printf("      %+5.1f dBFS %-5s %5.1f kHz  harmonics %6.1f dB   aliases %6.1f dB (worst one %6.1f dB)\n", 20.0 * std::log10(amp), mode == 1 ? "soft" : "hard", (double) bin * sr / (double) N / 1000.0,
                        10.0 * std::log10(std::max(1e-30, harmonics / tone)), 10.0 * std::log10(std::max(1e-30, alias / tone)), 10.0 * std::log10(std::max(1e-30, aliasWorst / tone)));
        }

    // d) latency: what the plugin tells the DAW against where an impulse really comes out
    std::printf("    latency, reported against measured (an impulse in, samples until it comes out):\n");
    for (const auto& setup : setups)
        for (const bool adaptive : { false, true })
        {
            if (adaptive && ! (setup.engine < 1.5f)) continue;   // Adaptive does nothing in Linear phase
            auto r = make(setup);
            if (adaptive) r->param("adaptive", 1.f);
            r->p.updateLatency();
            Stereo in { Sig(30000), Sig(30000) };
            in[0][1000] = in[1][1000] = 1.f;
            const auto out = r->render(in, 512);
            size_t at = 0; for (size_t i = 0; i < out[0].size(); ++i) if (std::fabs(out[0][i]) > std::fabs(out[0][at])) at = i;
            const long measured = (long) at - 1000, reported = r->p.getLatencySamples();
            std::printf("      %-24s%s reported %5ld, measured %5ld\n", setup.name, adaptive ? " + Adaptive" : "           ", reported, measured);
            check(std::labs(measured - reported) <= 1, fmt("%s%s: the latency told to the DAW is where the sound really comes out", setup.name, adaptive ? " + Adaptive" : ""),
                  fmt("reported %ld, measured %ld", reported, measured));
        }
}

static void testZeroPhase()
{
    section("19. Band pictures of the kick: filtered with no delay");
    Splitter split; split.set(200.0, 48000.0, Slope::dB24);
    std::vector<std::complex<double>> x(8192), y;
    x[4000] = 1.0;
    zerophase::fft(x, false);
    zerophase::apply(x, 48000.0, [&](double hz) { return split.lowMagnitude(hz, 48000.0); }, y);
    int peak = 0;
    for (int i = 0; i < 8192; ++i) if (y[(size_t) i].real() > y[(size_t) peak].real()) peak = i;
    double uneven = 0.0, dc = 0.0;
    for (int i = 1; i < 2000; ++i) uneven = std::max(uneven, std::fabs(y[(size_t) (4000 + i)].real() - y[(size_t) (4000 - i)].real()));
    for (const auto& v : y) dc += v.real();
    check(peak == 4000 && uneven < 1e-9 && std::fabs(dc - 1.0) < 1e-9, "a click stays where it was, spread evenly to both sides, at the same level for the lows",
          fmt("peak at %d, uneven by %.2g, level %.4f", peak, uneven, dc));
}

static void testPolarityTip()
{
    section("11i. Maximize: the polarity tip");
    using detailedFit::Case;
    Case c { "808", 55.0, 0.8f, 0.9f, 0.12f, false, false, true };
    const auto normal = detailedFit::run(c, kickfit::Style::maximize);
    c.reversed = true;
    const auto reversed = detailedFit::run(c, kickfit::Style::maximize);
    constexpr int step = headroom::values;
    double worst = normal.data.size() == reversed.data.size() && ! normal.data.empty() ? 0.0 : 1.0;
    for (size_t at = 0; worst < 0.5 && at + step <= normal.data.size(); at += step)
    {
        for (int j = 1; j < headroom::gains; ++j)
            worst = std::max(worst, (double) std::fabs(normal.data[at + (size_t) (headroom::flippedAt + j - 1)] - reversed.data[at + (size_t) j]));
        worst = std::max(worst, (double) std::fabs(normal.data[at + headroom::gains + 1] + reversed.data[at + headroom::gains + 1]));
    }
    check(worst < 1e-6, "what it records for reversed polarity is exactly what reversing gives", fmt("largest difference %.8f", worst));
    check(reversed.tip && ! normal.tip, "the tip shows on the polarity that opens less, not on the better one",
          fmt("kept %.1f%% with the tip, %.1f%% without", reversed.kept, normal.kept));
    // when it shows, following it really does help
    int shown = 0, helped = 0;
    for (double hz : { 49.0, 55.0, 65.4 })
        for (float tau : { 0.07f, 0.12f, 0.22f })
        {
            Case one { "", hz, 0.8f, 0.9f, tau, false, false, true };
            const auto a = detailedFit::run(one, kickfit::Style::maximize);
            one.reversed = true;
            const auto b = detailedFit::run(one, kickfit::Style::maximize);
            check(! (a.tip && b.tip), fmt("%.0f Hz, decay %.2f: never tells you to switch both ways", hz, (double) tau));
            for (int way = 0; way < 2; ++way)
                if ((way == 0 ? a : b).tip) { ++shown; if ((way == 0 ? b : a).kept > (way == 0 ? a : b).kept) ++helped; }
        }
    check(shown > 0 && helped == shown, "wherever it shows, switching keeps more of the sound", fmt("%d of %d", helped, shown));
}

int main()
{
    std::setvbuf(stdout, nullptr, _IONBF, 0); // so that after a crash the log still shows how far it got
    juce::ScopedJuceInitialiser_GUI init;
    std::printf("MUVMNT LFO audio tests (fake DAW at %.0f bpm)\n", kTestBpm);
    testTypedDivisions();
    testNull();
    testSilence();
    testMultibandTransparent();
    testKnobLinks();
    testMeters();
    testSpectrum();
    testBypass();
    testClipper();
    testDynamicEqMode();
    testLinearPhaseMode();
    testTrims();
    testPolarity();
    testBandVolumes();
    testBlockSizes();
    testSmoothingSlew();
    testClicks();
    testStability();
    testRobustness();
    testFuzz();
    testTiming();
    testLiveLink();
    testMidiTrigger();
    testModeSwitchMatch();
    testSidechainBus();
    testPreDuckDefault();
    testSidechainTrigger();
    testState();
    testDamagedProjects();
    testPointLimitState();
    testCurveFromKick();
    testScopeFreeze();
    testCombinedView();
    testHeadroomFit();
    testMaximizeRecovery();
    testPolarityTip();
    testAlignAndRing();
    testSpectraAndAdaptive();
    testKickOverlap();
    testNewFeaturesRobust();
    testZeroPhase();
    testBandPictureInPieces();
    testPlaybackRegressions();
    testEffectPictures();
    testRingLength();
    testMeasurements();
    if (const char* plots = std::getenv("LFO_PLOTS_DIR")) { writeMeasurementPlots(juce::File(plots)); writeMoreMeasurementPlots(juce::File(plots)); }
    testLinkedNames();
    testBadValues();
    testRealTimeSafety();
    testThreads();
    testCpu();
    std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
