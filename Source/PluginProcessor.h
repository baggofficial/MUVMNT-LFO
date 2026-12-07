#pragma once
#include <deque>
#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <atomic>
#include "Envelope.h"
#include "Crossover.h"
#include "DynamicEq.h"
#include "LinearPhaseCrossover.h"
#include "TriggerDetector.h"
#include "KickToCurve.h"
#include "Headroom.h"

class FreeLfoProcessor : public juce::AudioProcessor, private juce::Timer
{
public:
    FreeLfoProcessor();
    ~FreeLfoProcessor() override { stopTimer(); }
    // Linked controls rename their parameter to "All Bands ...": this tells the DAW if that has changed (message thread)
    void refreshParameterNames();
    // The Multiband types (the "mbEngine" parameter's choices)
    enum Engine { engineCrossover = 0, engineDynamicEq = 1, engineLinearPhase = 2 };
    // Latency is reported only while Multiband runs the Linear phase type; every other setting has none. Called from
    // the processor's timer (message thread), so a change of type reaches the DAW within about 100 ms.
    int wantedLatency() const;
    void updateLatency() { if (const int l = wantedLatency(); l != getLatencySamples()) setLatencySamples(l); }

    static constexpr float minBandDb = -12.f, maxBandDb = 6.f; // the range of a Multiband band's volume
    // what shows as 0.0 dB is a gain of exactly 1, whatever rounding the host's 0..1 value went through
    static float volumeGain(float db) { return std::abs(db) < 0.05f ? 1.f : juce::Decibels::decibelsToGain(db); }

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    juce::AudioProcessorParameter* getBypassParameter() const override { return bypassParam; }   // the host's bypass button drives this too

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "MUVMNT LFO"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock&) override;
    void setStateInformation(const void*, int) override;

    // Message-thread API for the editor
    // slot 0 = the single-band curve; slots 1..3 = the low / mid / high band curves (Multiband tab)
    static constexpr int numSlots = 4;
    Envelope getEnvelope(int slot = 0) const;
    int envelopeVersion(int slot) const { return slots[(size_t) juce::jlimit(0, numSlots - 1, slot)].version.load(std::memory_order_acquire); }   // bumps on every change: lets the editor skip copying an unchanged curve
    void setEnvelope(const Envelope& e, int slot = 0);
    bool hasKickPoint(int slot) const { return slotHasKick[(size_t) juce::jlimit(0, numSlots - 1, slot)].load(std::memory_order_relaxed); }
    // Bezier handles <-> simple bend, applied to every curve (single + the three bands) when the user flips the switch
    void convertCurveMode(bool toBezier);
    // Undo / redo for the curves (message thread only). One entry is a snapshot of all four curves plus the
    // Bezier switch, so an entry costs well under 2 KB; the history is capped at maxUndo entries (about 100 KB).
    struct UndoState
    {
        std::array<Envelope, numSlots> env;
        bool bezier = true;
        int bands = -1; // 0 = two bands, 1 = three; -1 = this step leaves the band count alone
    };
    static constexpr size_t maxUndo = 50;
    UndoState captureUndoState() const;
    void pushUndo(UndoState before);          // call just before a change; a new change clears the redo history
    bool canUndo() const { return !undoStack.empty(); }
    bool canRedo() const { return !redoStack.empty(); }
    size_t undoDepth() const { return undoStack.size(); }
    // Replace one curve with a preset / pasted curve: converted to the current style (Bezier handles or simple
    // bend), recorded for undo.
    void applyCurve(Envelope e, int slot);
    // Replace every band's curve at once (a multiband preset) and switch to its band count: one undo step for both.
    // With two bands only low and high are replaced.
    void applyBandCurves(const std::array<Envelope, 3>& curves, bool threeBands);
    // "Curve from kick" (message thread): builds a starting curve for `slot` from the last cycle of the sidechain signal
    // (precise: and of the sound being ducked) and applies it as one undo step. Anything but ok leaves every curve untouched.
    kickfit::Result fitCurveToKick(int slot, kickfit::Style style = kickfit::Style::safe);
    bool undo();
    bool redo();
    static const char* bandSuffix(int band) { return band == 0 ? "L" : band == 1 ? "M" : "H"; }

    juce::AudioProcessorValueTreeState apvts;
    std::atomic<float> uiPhase { 0.f };          // LFO phase at the end of the last block
    std::atomic<double> uiPhaseTimeMs { 0.0 };   // when it was published (for the editor to extrapolate)
    std::atomic<unsigned> blockCounter { 0 };    // bumps every block: tells the editor audio is flowing
    // True while the DAW is stopped and the graph keeps what it showed during playback: nothing on it is being recorded,
    // and the playhead line stays where it stopped. Only the display: the audio is processed the same either way.
    std::atomic<bool> scopeFrozen { false };

    // Input signal min/max per LFO-phase bin (audio thread writes, UI reads).
    // One LFO cycle is split into waveBins slots, so the display lines up with the curve.
    static constexpr int waveBins = 512;
    std::array<std::atomic<float>, waveBins> waveMin {}, waveMax {};
    // Same, for the optional sidechain input (e.g. the kick that triggers the pump).
    std::array<std::atomic<float>, waveBins> scMin {}, scMax {};
    std::atomic<bool> sidechainActive { false };
    // Sidechain trigger, for the editor: the detector's level (linear), and a counter that goes up on every hit
    std::atomic<float> trigLevel { 0.f };
    std::atomic<unsigned> trigHits { 0 };
    std::atomic<bool> trigMonitor { false };
    // True while the trigger's curve is waiting for the next kick (per curve: 0 = single, 1..3 = bands). The playhead then
    // stands still instead of being extrapolated forward between audio blocks.
    std::atomic<bool> uiResting[4] = { false, false, false, false };
    // Message thread: move each curve's pinned point (see EnvPoint::kick) to where the kick lands on that curve now
    void syncKickAnchors();   // the Trigger panel is open: keep the level and hit lamp alive while the trigger is off
    // How many sidechain slices have been recorded in a row at the current rate and offset, per curve slot
    // (up to waveBins = one whole cycle): "curve from kick" must not read leftovers from an earlier setting
    std::array<std::atomic<int>, 4> scFresh {};
    // The sound being ducked in the cycles before the one on the scope: the loudest |sample| per slice, per curve slot, newest
    // first; 0 where there is nothing. "Detailed" fits its curve to the loudest of these and the last cycle, because the next
    // beats are rarely quite like the last one. Recorded only while the sidechain is (24 KB).
    static constexpr int olderCycles = 3;
    std::array<std::array<std::array<std::atomic<float>, waveBins>, olderCycles>, 4> olderSound {};
    // "Maximize" in Full Band (see Headroom.h): per slice, the cycle being recorded and the ones before it. 96 KB.
    std::array<std::array<std::atomic<float>, waveBins * headroom::values>, olderCycles + 1> headroomData {};
    // Multiband: the sidechain signal split by a copy of the crossover, so each band can be compared with the same part of it.
    std::array<std::array<std::atomic<float>, waveBins>, 3> bandScMin {}, bandScMax {};
    // ... and the sidechain signal unsplit, folded onto each band's cycle: the "whole kick" view in Multiband. Display only;
    // Auto Curve and the overlap marker keep working from each band's own part. Always recorded alongside, so switching
    // views also works on a held graph.
    std::array<std::array<std::atomic<float>, waveBins>, 3> fullScMin {}, fullScMax {};
    std::atomic<bool> showFullKick { false };   // Multiband: the whole kick instead of the band's part; saved with the project
    std::atomic<bool> hideKick { false };       // the kick is not drawn at all, in either tab; saved with the project
    std::atomic<bool> hidePlayhead { false };   // the line sweeping across the graph is not drawn; saved with the project
    // The plugin's finished output plus the sidechain signal, added sample by sample (both as mono) and folded onto each
    // curve slot's cycle: where the two cancel, this is smaller than either. In Multiband that is the whole output and the
    // whole kick, on the band's cycle. Display only; recorded while the window is open and a sidechain is connected.
    std::array<std::array<std::atomic<float>, waveBins>, 4> mixMin {}, mixMax {};
    // ... and how strong each was in that slice: the mean square of the output, of the sidechain and of the two added.
    // Where the sum is clearly weaker than the louder one alone, they are cancelling (see overlap::markCancel).
    std::array<std::array<std::atomic<float>, waveBins>, 4> mixOutPower {}, mixKickPower {}, mixSumPower {};
    std::atomic<bool> showCombined { false };   // the "kick + output" view; saved with the project
    std::atomic<bool> showCancel { false };     // the red hatching where the two cancel; off until asked for; saved with the project
    std::atomic<bool> hideCurve { false };      // the curve is hidden to see the audio; lasts as long as the plugin, not saved
    std::atomic<double> cycleSeconds { 0.5 }; // length of one LFO cycle, for the editor's smoothing preview
    std::atomic<bool> editorOpen { false }; // set by the editor; the waveform analysis only runs while it is true
    // Rough pitch of the input at each phase bin (0 = low ... 1 = high, on a log axis; -1 = not measured yet).
    // The single-tab scope uses it to colour the waveform like a rainbow.
    std::array<std::atomic<float>, waveBins> waveHue {};
    // The OUTPUT level (-1..+1, input x the gain the plugin applies) at the last point of the cycle, for the newest 8 cycles: slot 0 = single tab, 1..3 = bands.
    // Shown by the thin meter beside the curve: a bass note that is away from 0 there will click when the curve drops.
    static constexpr int wrapHistory = 8;
    static constexpr float wrapWindow = 0.04f;   // the "end zone": the last 4% of the cycle, where the curve usually drops
    std::array<std::array<std::atomic<float>, wrapHistory>, 4> wrapVal {};              // output at the very last point
    std::array<std::array<std::atomic<float>, wrapHistory>, 4> wrapLo {}, wrapHi {};   // lowest / highest output in the end zone
    std::array<std::atomic<int>, 4> wrapCount {};
    void pushWrap(int slot, float v, float lo, float hi)
    {
        const int n = wrapCount[(size_t) slot].load(std::memory_order_relaxed);
        const size_t i = (size_t) (n % wrapHistory);
        wrapVal[(size_t) slot][i].store(v, std::memory_order_relaxed);
        wrapLo[(size_t) slot][i].store(lo, std::memory_order_relaxed);
        wrapHi[(size_t) slot][i].store(hi, std::memory_order_relaxed);
        wrapCount[(size_t) slot].store(n + 1, std::memory_order_release);
    }
    // How much bass and highs are present together (0..1); the scope tints that blend pink / purple.
    std::array<std::atomic<float>, waveBins> waveMix {};
    // The newest input samples (mono), for the live spectrum in the multiband strip. Only filled while the editor is open.
    static constexpr int specSize = 4096;
    std::array<std::atomic<float>, specSize> specFifo {};
    std::atomic<int> specPos { 0 };
    std::array<std::atomic<float>, specSize> specFifoOut {};   // the same samples after the plugin: the output spectrum
    // Peak meters (linear, 0..1+): input and output, with a fast fall (80 dB/s) applied here so the UI can just read them.
    std::atomic<float> meterIn { 0.f }, meterOut { 0.f };
    // Counts the blocks with a peak above 0 dBFS. The window may look too rarely to catch a short one in the falling
    // meter value, but it cannot miss a count that went up.
    std::atomic<unsigned> oversIn { 0 }, oversOut { 0 };
    static constexpr float overLevel = 1.00001f; // above 0 dBFS (the Hard clipper's exact 1.0 is not over)
    std::atomic<bool> showEndZone { false };   // the end-zone bar beside the end-of-cycle arrow (click the arrow meter to toggle); saved with the project

    // Multiband tab: each band's own input signal folded onto that band's own LFO cycle.
    std::array<std::array<std::atomic<float>, waveBins>, 3> bwMin {}, bwMax {};
    std::array<std::atomic<float>, 3> bandPhase {};
    std::array<std::atomic<double>, 3> bandCycleSeconds {};

    // Straight note values only, slowest to fastest, so turning the knob always speeds the LFO up. Dotted (x1.5 longer)
    // and triplet (x2/3) are separate switches that modify whatever value is selected.
    // Grid line counts the draggable grid number steps through (handy musical subdivisions: straight and triplet-friendly)
    static constexpr std::array<int, 12> gridStops { 2, 3, 4, 6, 8, 12, 16, 24, 32, 36, 48, 64 };
    static constexpr int defaultGridStop = 6; // index of 16

    static constexpr int numDivisions = 10;
    static const std::array<const char*, numDivisions> divisionNames;
    // Typed text -> division index ("1/8", "8", "2 bars", "1 bar", optional trailing D / T); -1 if it is not a division
    static int parseDivisionText(const juce::String& text);
    static const std::array<double, numDivisions> divisionBeats; // quarter-note beats per LFO cycle
    static double rateModifier(bool dotted, bool triplet) { return dotted ? 1.5 : triplet ? 2.0 / 3.0 : 1.0; }
    // Sync <-> Hz: the same speed in the other mode, at a tempo. Hz -> Sync picks the nearest note value (dotted and
    // triplet included; a plain one wins a tie).
    static double syncRateHz(int division, bool dotted, bool triplet, double bpm)
    {
        return bpm / 60.0 / (divisionBeats[(size_t) juce::jlimit(0, numDivisions - 1, division)] * rateModifier(dotted, triplet));
    }
    struct SyncChoice { int division = 5; bool dotted = false, triplet = false; };
    static SyncChoice nearestSync(double hz, double bpm)
    {
        SyncChoice best;
        double bestDistance = 1e9;
        for (int kind = 0; kind < 3; ++kind)   // plain first, so it wins a tie
            for (int d = 0; d < numDivisions; ++d)
            {
                const double distance = std::abs(std::log(syncRateHz(d, kind == 1, kind == 2, bpm) / juce::jmax(1e-6, hz)));
                if (distance < bestDistance - 1e-9) { bestDistance = distance; best = { d, kind == 1, kind == 2 }; }
            }
        return best;
    }
    // The tempo the DAW last reported (120 until it reports one): what a Sync <-> Hz switch converts with
    std::atomic<double> hostBpm { 120.0 };
    // Message thread, called when the user flips Sync / Hz (not for automation or loading): sets the rate of the mode
    // being switched to so it runs at the speed the other one ran at. suffix: "" for Full Band, or a band's suffix.
    void matchRateForModeSwitch(const juce::String& suffix, bool toHz);

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();
    void timerCallback() override { refreshParameterNames(); updateLatency(); }
    int namedState = 0; // the link settings the DAW was last told about; 0 = nothing linked
    void syncTable(int slot);
    // audio thread: which graph was recorded during the last playback (0 = single, 1 = multiband); -1 = none, because
    // the DAW hasn't played, or it played with the window closed. That graph is held while the DAW is stopped.
    int scopeRun = -1;
    bool scopeHold = false;
    // The cycle slice of every sample in the piece being processed, one list per LFO, so the finished output (known only
    // after the OUT trim and the clipper) can be recorded in the right place. Sized in prepareToPlay.
    std::array<std::vector<juce::uint16>, 3> mixBins;
    bool recordMix = false;
    int mixLastBin[4] = { -1, -1, -1, -1 };
    int mixCount[4] = {};   // samples so far in the slice being recorded
    int headroomCount = 0;  // the same for the headroom data
    // One sample of the sound (as it would leave with the curve fully open) and the kick, into this cycle's slice
    void noteHeadroom(size_t bin, bool isNew, float sound, float kick)
    {
        if (! (std::fabs(sound) < 1e9f)) sound = 0.f;
        if (! (std::fabs(kick) < 1e9f)) kick = 0.f;
        headroomCount = isNew ? 1 : headroomCount + 1;
        auto* at = &headroomData[0][bin * headroom::values];
        for (int j = 0; j < headroom::gains; ++j)
        {
            const float both = std::fabs(kick + (float) j / (headroom::gains - 1) * sound);
            if (isNew || both > at[j].load(std::memory_order_relaxed)) at[j].store(both, std::memory_order_relaxed);
        }
        for (int j = 1; j < headroom::gains; ++j) // the same with the sound's polarity reversed, for the Ø IN tip
        {
            const float both = std::fabs(kick - (float) j / (headroom::gains - 1) * sound);
            auto& slot = at[headroom::flippedAt + j - 1];
            if (isNew || both > slot.load(std::memory_order_relaxed)) slot.store(both, std::memory_order_relaxed);
        }
        const float powers[3] = { kick * kick, kick * sound, sound * sound };
        const float share = 1.f / (float) headroomCount;
        for (int j = 0; j < 3; ++j)
        {
            const float before = isNew ? 0.f : at[headroom::gains + j].load(std::memory_order_relaxed);
            at[headroom::gains + j].store(before + (powers[j] - before) * share, std::memory_order_relaxed);
        }
    }
    void foldCombined(const juce::AudioBuffer<float>& out, const float* const* scData, int scChannels, bool multiband, bool three);
    // A held recording belongs to the rate and offset it was made with: after a change, Auto Curve must not use it
    void checkHeldSidechain(int slot, double cycle, float offset)
    {
        if (std::fabs(cycle - scKeyCycle[slot]) > 0.005 * cycle || offset != scKeyOffset[slot])
            scFresh[(size_t) slot].store(0, std::memory_order_relaxed);
    }
    double scKeyCycle[4] = {};   // audio thread: the cycle length and offset the sidechain slices were recorded with
    float scKeyOffset[4] = {};
    int scSlices[4] = {};        // audio thread: slices recorded in a row (like scFresh, but counting on past one cycle)
    // Call before a slice is overwritten with the new cycle: its old peak moves into the history, if it is from this run
    void noteSidechainSlice(int slot, double cycle, float offset, size_t bin, float oldLow, float oldHigh)   // once per new slice
    {
        auto& fresh = scFresh[(size_t) slot];
        int count = fresh.load(std::memory_order_relaxed);
        if (std::fabs(cycle - scKeyCycle[slot]) > 0.005 * cycle || offset != scKeyOffset[slot])
        {
            scKeyCycle[slot] = cycle;
            scKeyOffset[slot] = offset;
            count = 0;
        }
        if (count == 0) scSlices[slot] = 0;
        if (scSlices[slot] < 1000000) ++scSlices[slot];
        const bool fromThisRun = scSlices[slot] > waveBins; // this slice has been round once already
        auto& history = olderSound[(size_t) slot];
        for (int k = olderCycles - 1; k > 0; --k)
            history[(size_t) k][bin].store(fromThisRun ? history[(size_t) k - 1][bin].load(std::memory_order_relaxed) : 0.f, std::memory_order_relaxed);
        history[0][bin].store(fromThisRun ? juce::jmax(std::abs(oldLow), std::abs(oldHigh)) : 0.f, std::memory_order_relaxed);
        if (slot == 0)
            for (int k = olderCycles; k > 0; --k)
                for (int j = 0; j < headroom::values; ++j)
                {
                    const size_t at = bin * headroom::values + (size_t) j;
                    headroomData[(size_t) k][at].store(fromThisRun ? headroomData[(size_t) k - 1][at].load(std::memory_order_relaxed) : 0.f,
                                                       std::memory_order_relaxed);
                }
        if (count < waveBins) ++count;
        fresh.store(count, std::memory_order_relaxed);
    }
    struct HostInfo { double bpm = 120.0, ppq = 0.0; bool havePpq = false, playing = false; };
    void processSingle(juce::AudioBuffer<float>& main, const HostInfo& host, const juce::MidiBuffer& midi, int midiOffset,
                       const float* const* scData, int scChannels);
    template <bool useDynamicEq> // two compiled copies, so the crossover path carries nothing of the other one
    void processMultiband(juce::AudioBuffer<float>& buf, const HostInfo& host, const float* const* scData, int scChannels, bool linear = false);

    // Structure = things that rebuild the signal path. Changing them while playing would click, so the output dips
    // to silence for a few ms around the switch (old path fades out, new path fades in).
    struct Structure
    {
        int engine = engineCrossover; bool multiband = false, three = true;
        int slopeLow = 2, slopeHigh = 2;
        int pre = 0;   // the trigger's pre-duck: how many samples the audio is delayed (0 = none; Linear phase has its own delay)
        bool operator==(const Structure& o) const { return multiband == o.multiband && three == o.three && slopeLow == o.slopeLow && slopeHigh == o.slopeHigh && engine == o.engine && pre == o.pre; }
        bool linear() const { return multiband && engine == engineLinearPhase; }
    };
    static constexpr double fadeMs = 4.0; // length of each half of the dip around a structural switch
    Structure applied;
    bool structureInit = false;
    int fadeOutLeft = 0, fadeInLeft = 0;

    // Anything that makes the LFO value jump (rate, mode, offset, depth, transport jump...) starts a short extra
    // smoothing, so changes never click even with Smooth at 0.
    struct LaneSig
    {
        float division = -1.f, depth = -1.f, offset = 0.f;
        bool dotted = false, triplet = false, sync = true, useHost = false, link = false, three = true, trig = false;
        bool operator==(const LaneSig& o) const
        {
            return division == o.division && depth == o.depth && offset == o.offset && dotted == o.dotted && triplet == o.triplet
                   && sync == o.sync && useHost == o.useHost && link == o.link && three == o.three && trig == o.trig;
        }
    };
    LaneSig singleSig, laneSig[3];
    bool singleSigValid = false, laneSigValid[3] = { false, false, false };
    int singleDeclick = 0, laneDeclick[3] = { 0, 0, 0 };
    // Pressing play: the gain jumps from wherever the free-running LFO was to the curve at the song position. The
    // sound starts with the transport, so the gain lands on the curve at once instead of gliding (a glide would let
    // the start of a kick through). Set when the transport has just started, used by the first piece processed.
    bool hostWasPlaying = false, playJustStarted = false;
    double expectedPpq = 0.0;     // where the transport should be if nobody moved it
    bool expectedPpqValid = false;
    float gate[3] = { 1.f, 1.f, 1.f }; // smoothed solo / band on-off gates
    double fcLowS = -1.0, fcHighS = -1.0; // crossover frequencies, gliding toward the knobs

    // One baked curve per slot. The UI edits on the message thread; the audio thread only
    // ever copies a finished table with a try-lock, so it never waits.
    struct EnvSlot
    {
        Envelope env;
        mutable juce::SpinLock lock;
        std::array<float, Envelope::tableSize + 1> shared {}, audio {};
        float sharedEndX = 1.f, audioEndX = 1.f;   // where the sidechain trigger's one-shot stops: the curve's second-to-last point
        std::atomic<int> version { 0 };
        int audioVersion = -1;
    };
    EnvSlot slots[numSlots];
    std::array<std::atomic<bool>, numSlots> slotHasKick {};

    struct BandCtl { std::atomic<float> *mode, *division, *hz, *depth, *smooth, *dotted, *triplet, *offset; };
    BandCtl band[3] {};
    void processActive(juce::AudioBuffer<float>&, juce::MidiBuffer&);   // the real processing (processBlock adds the bypass crossfade)
    juce::RangedAudioParameter* bypassParam = nullptr;
    std::atomic<float>* pBypass = nullptr;
    std::atomic<float>* pClip = nullptr;
    std::atomic<float>* pInGain = nullptr;
    std::atomic<float>* pPolarity = nullptr;
    float inputGain() const;
    std::atomic<float>* pOutGain = nullptr;
    juce::SmoothedValue<float> inGain { 1.f }, outGain { 1.f };   // the IN / OUT trims, glided so turning them never clicks
    std::atomic<float>* pBandGain[3] = { nullptr, nullptr, nullptr };
    juce::SmoothedValue<float> bandVolume[3] { 1.f, 1.f, 1.f };   // the Multiband volumes, glided the same way
    std::atomic<float>* pEngine = nullptr;
    float bypassMix = 0.f;                // 0 = processed, 1 = dry; ramps over 10 ms so bypass never clicks
    juce::AudioBuffer<float> dryScratch;  // the dry copy during a bypass crossfade (sized in prepareToPlay)
    std::atomic<float> *pMb = nullptr, *pBands = nullptr, *pXLow = nullptr, *pXHigh = nullptr,
                       *pLink = nullptr, *pLinkDepth = nullptr, *pLinkSmooth = nullptr, *pLinkOffset = nullptr, *pSlopeLow = nullptr, *pSlopeHigh = nullptr;

    std::deque<UndoState> undoStack, redoStack;
    bool restoringUndo = false;
    void applyUndoState(const UndoState&);

    std::atomic<float>* pSoloBand[3] = { nullptr, nullptr, nullptr };
    Crossover crossover;
    DynamicEq dynEq, scDynEq;   // the zero-latency alternative to the crossover (and its copy for the sidechain display)
    Crossover scCrossover;   // the same split for the sidechain signal (display only, runs while the editor is open)
    // The Linear phase type: the bands come out linCrossover.latency() samples late, so while it runs everything else
    // (the bypassed sound, the sidechain for the displays, the LFO's place in the song) is delayed by the same amount.
    LinearPhaseCrossover linCrossover;
    struct DelayLine
    {
        std::vector<float> data[2];
        int pos = 0;
        void prepare(int length) { for (auto& d : data) d.assign((size_t) juce::jmax(1, length), 0.f); pos = 0; }
        // writes every channel's sample i and returns, through out, what went in `delay` samples ago (default and
        // longest: the whole length; 0: the input itself). `out` may be `in`.
        void push(const float* const* in, int channels, int n, float* const* out, int delay = -1);
    };
    DelayLine dryDelay, scDelay;
    // Pre-duck (sidechain trigger): the audio is delayed so the curve can start before the kick is heard. In Linear phase the
    // audio is late anyway, so the sidechain the trigger listens to is delayed less instead.
    DelayLine preDelay, scTrigDelay;
    juce::AudioBuffer<float> scTrigDelayed;
    const float* trigSrc[2] = { nullptr, nullptr };   // what the trigger listens to in this piece of the block
    std::atomic<float>* pTrigPre = nullptr;
    int preSamples() const;   // the pre-duck as a delay in samples (0 when off); also the length of Linear phase's head start
    juce::AudioBuffer<float> scDelayed;   // this block's sidechain, delayed (sized in prepareToPlay)
    bool liveLinear() const;              // the parameters ask for the Linear phase type (audio or message thread)
    double bandFreePhase[3] = { 0, 0, 0 };
    float bandSmoothed[3] = { 1.f, 1.f, 1.f };
    int bandLastBin[3] = { -1, -1, -1 };

    std::atomic<float>* pMode = nullptr;
    std::atomic<float>* pDivision = nullptr;
    std::atomic<float>* pDotted = nullptr;
    std::atomic<float>* pTriplet = nullptr;
    std::atomic<float>* pHz = nullptr;
    std::atomic<float>* pDepth = nullptr;
    std::atomic<float>* pSmooth = nullptr;
    std::atomic<float>* pOffset = nullptr;
    std::atomic<float>* pRetrigger = nullptr;

    // Sidechain trigger: a kick in the sidechain starts the curve, which plays once and then waits (at full level) for the
    // next one. Off by default. No delay of its own: a hit is found the sample the kick crosses the threshold. In the
    // Linear phase type the sidechain arrives delayed with the audio, so the curve starts with the delayed kick.
    std::atomic<float> *pTrig = nullptr, *pTrigThresh = nullptr, *pTrigHold = nullptr;
    TriggerDetector trigDet;
    bool trigWasOn = false;
    double trigPos[4] = { 1.0, 1.0, 1.0, 1.0 };   // how far through its cycle each curve is since the last hit: 0..1, 1 = waiting
    int trigFast[4] = { 0, 0, 0, 0 };             // samples left of the quick start after a hit (the duck must not be slowed by declick)
    bool trigBegin(int scChannels);                 // once per piece: is the trigger working now? (also sets its parameters)
    bool trigSample(const float* const* sc, int scChannels, int i);
    void trigWatch(const float* const* sc, int scChannels, int n);   // trigger off, panel open: run the detector for its meter only


    double freePhase = 0.0;
    float smoothedGain = 1.f;
    int lastWaveBin = -1;
    // zero-crossing pitch tracker for the rainbow scope
    float endLo = 1e9f, endHi = -1e9f, lastOut = 0.f;                       // end-zone tracking (single tab)
    float bandEndLo[3] = { 1e9f, 1e9f, 1e9f }, bandEndHi[3] = { -1e9f, -1e9f, -1e9f }, bandLastOut[3] = {};
    float zcrSmooth = 0.f, zcrCoef = 0.f, zcEnv = 0.f;
    float lp150 = 0.f, lp1500 = 0.f, eLow = 0.f, eHigh = 0.f, c150 = 0.f, c1500 = 0.f, eCoef = 0.f;
    int zcState = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(FreeLfoProcessor)
};
