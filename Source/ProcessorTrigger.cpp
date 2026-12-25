// Sidechain and MIDI trigger: finding hits, and the curve points pinned to the kick line.
#include "PluginProcessor.h"
#include "ProcessorDsp.h"

// ---- Sidechain trigger ----
bool FreeLfoProcessor::trigBegin(int scChannels)
{
    const bool scOn = pTrig != nullptr && pTrig->load() > 0.5f && scChannels > 0;
    const bool on = scOn || midiTriggerOn();   // a kick in the sidechain, or a MIDI note, starts the curve
    trigUsesSc = scOn;
    if (on != trigWasOn)
    {   // switched on or off (or the sidechain came or went): start from rest, the curve waits for the first hit
        trigDet.reset();
        for (int i = 0; i < 4; ++i) { trigPos[i] = 1.0; trigFast[i] = 0; }
        trigWasOn = on;
    }
    else if (scOn != trigScWasOn) trigDet.reset();
    trigScWasOn = scOn;
    if (scOn)
    {
        trigDet.setThresholdDb(readParam(pTrigThresh, -24.f));
        trigDet.setHoldMs(readParam(pTrigHold, 60.f));
        trigDet.setFullBand(readParam(pTrigFull, 0.f) > 0.5f);
    }
    return on;
}

// `delay` is how late the audio comes out compared with the notes (Linear phase, Adaptive), less the pre-duck: a note starts its curve then,
// as a kick in the sidechain does. Notes that fall after this block are kept for the next.
void FreeLfoProcessor::collectNoteOns(const juce::MidiBuffer& midi, int numSamples, int delay)
{
    int kept = 0;
    for (int k = 0; k < noteOnCount; ++k)
        if (noteOnAt[k] >= noteBlockSize) noteOnAt[kept++] = noteOnAt[k] - noteBlockSize;
    noteOnCount = midiTriggerOn() ? kept : 0;
    noteBlockSize = numSamples;
    if (! midiTriggerOn()) return;
    int last = -1;
    for (const auto m : midi)
    {
        if (m.numBytes < 3 || (m.data[0] & 0xf0) != 0x90 || m.data[2] == 0) continue;   // velocity 0 is a note-off
        const int at = juce::jlimit(0, juce::jmax(0, numSamples - 1), m.samplePosition) + juce::jmax(0, delay);
        if (at == last) continue;                                                       // a chord is one hit
        if (noteOnCount < maxNoteOns) noteOnAt[noteOnCount++] = at;
        last = at;
    }
    std::sort(noteOnAt, noteOnAt + noteOnCount);
}

// Where did the kick that was just found really begin? Looks back up to 25 ms in the raw sidechain for the last stretch of near-silence
// (6 ms below 2% of the loudest sample of that stretch: longer than any gap inside a kick, so a click and a body that comes a few ms
// later are one kick) and takes the sample after it. 0 when there is no such gap (a kick on the
// ringing tail of another: nothing to date it by).
int FreeLfoProcessor::findKickStart() const
{
    const double sr = getSampleRate();
    const int look = juce::jmin(trigHistSize - 2, (int) (0.025 * sr));
    const unsigned mask = (unsigned) trigHistSize - 1;
    const unsigned newest = trigHistPos - 1;
    float peak = 0.f;
    for (int k = 0; k < look; ++k) peak = juce::jmax(peak, std::fabs(trigHist[(newest - (unsigned) k) & mask]));
    if (peak < 1e-6f) return 0;
    const float quiet = 0.02f * peak;
    const int needed = juce::jmax(8, (int) (0.006 * sr));
    int run = 0;
    for (int k = 0; k < look; ++k)
    {
        if (std::fabs(trigHist[(newest - (unsigned) k) & mask]) < quiet) { if (++run >= needed) return juce::jmax(0, k - run); }
        else run = 0;
    }
    return 0;
}

bool FreeLfoProcessor::trigSample(const float* const* sc, int scChannels, int i)
{
    float m = 0.f;
    for (int c = 0; c < scChannels; ++c) m += sc[c][i];
    m /= (float) scChannels;
    trigHist[trigHistPos++ & ((unsigned) trigHistSize - 1)] = m;
    if (! trigDet.process(m)) return false;
    trigHits.fetch_add(1, std::memory_order_relaxed);
    const int lag = findKickStart();
    // the curve starts ahead by that, plus the 0.3 ms the quick duck lags a ramp by, so a point drawn at 0% on the kick line is at 0% on the kick
    trigBackdate = lag + (int) (0.0003 * getSampleRate());
    const float ms = (float) (lag * 1000.0 / getSampleRate());
    lagRing[lagCount++ & 7] = ms;
    float worst = 0.f;
    for (int j = 0; j < juce::jmin(lagCount, 8); ++j) worst = juce::jmax(worst, lagRing[j]);
    trigLagLatestMs.store(ms, std::memory_order_relaxed);
    trigLagWorstMs.store(worst, std::memory_order_relaxed);
    return true;
}

// A kick the detector catches at sample i of this piece, or a note-on placed there. Also sets trigBackdate.
bool FreeLfoProcessor::triggerHit(int i, int scChannels, NoteCursor& notes)
{
    const bool kick = trigUsesSc && trigSample(trigSrc, scChannels, i);
    const int at = notes.pieceStart + i;
    while (notes.next < noteOnCount && noteOnAt[notes.next] < at) ++notes.next;
    if (notes.next >= noteOnCount || noteOnAt[notes.next] != at || at >= notes.pieceEnd) return kick;
    ++notes.next;
    if (! kick) trigBackdate = (int) (0.0003 * getSampleRate());   // a note has no attack to date: just the quick duck's lag
    trigHits.fetch_add(1, std::memory_order_relaxed);
    return true;
}

// The editor and the processor read the same position. Moving a pin never
// requires a UI callback, including when a host renders faster than real time.
float FreeLfoProcessor::kickPosition(int slot) const
{
    if (! hasKickPoint(slot)) return -1.f;
    if (! preAvailable() || (slot > 0) != (pMb->load() > 0.5f))
        return slots[slot].lastPin.load(std::memory_order_relaxed);
    const double cycle = slot == 0 ? cycleSeconds.load() : bandCycleSeconds[(size_t) slot - 1].load();
    return cycle > 1e-4 ? (float) juce::jlimit(0.002, 0.998, readParam(pTrigPre, 0.f) * 0.001 / cycle) : -1.f;
}

void FreeLfoProcessor::EnvSlot::follow(float x)
{
    if (pin < 0 || x < 0.f) return;
    auto& pts = pinned.points;
    if (pts[(size_t) pin].x == x) return;
    pts[(size_t) pin].x = x;
    // Only the moving point can be out of order. Keep the two endpoints fixed.
    while (pin > 1 && pts[(size_t) pin - 1].x > x)
    {
        std::swap(pts[(size_t) pin - 1], pts[(size_t) pin]);
        --pin;
    }
    while ((size_t) pin + 2 < pts.size() && pts[(size_t) pin + 1].x < x)
    {
        std::swap(pts[(size_t) pin], pts[(size_t) pin + 1]);
        ++pin;
    }
    const auto& penultimate = pts[pts.size() - 2];
    audioEndX = penultimate.y > pts.back().y + 1e-4f ? penultimate.x : 1.f;
    valid.reset();
    lastPin.store(x, std::memory_order_relaxed);
}

void FreeLfoProcessor::trigWatch(const float* const* sc, int scChannels, int n)
{
    trigDet.setThresholdDb(readParam(pTrigThresh, -24.f));
    trigDet.setHoldMs(readParam(pTrigHold, 60.f));
    trigDet.setFullBand(readParam(pTrigFull, 0.f) > 0.5f);
    for (int i = 0; i < n; ++i) trigSample(sc, scChannels, i);
    trigLevel.store((float) trigDet.level(), std::memory_order_relaxed);
}
