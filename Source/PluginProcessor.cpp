#include "PluginProcessor.h"
#include "SavedText.h"
#include "PluginEditor.h"

const std::array<const char*, FreeLfoProcessor::numDivisions> FreeLfoProcessor::divisionNames = {
    "8 bars", "4 bars", "2 bars", "1 bar", "1/2", "1/4", "1/8", "1/16", "1/32", "1/64"
};

const std::array<double, FreeLfoProcessor::numDivisions> FreeLfoProcessor::divisionBeats = {
    32.0, 16.0, 8.0, 4.0, 2.0, 1.0, 0.5, 0.25, 0.125, 0.0625
};

namespace
{
    // A band parameter that, while its control is linked, is the one every band follows. The DAW should then call it
    // "All Bands ..." (in automation clips and lists), not after the band it happens to live in.
    struct LinkedName
    {
        juce::String shared;                                          // empty: never linked
        const std::atomic<float>* link = nullptr;                     // the link switch that applies to this control
        const std::atomic<float>* threeBands = nullptr;
        bool middle = false;                                          // linked bands follow Mid (3 bands) or Low (2 bands)
        bool isShared() const
        {
            return link != nullptr && link->load() > 0.5f && (threeBands->load() > 0.5f) == middle;
        }
    };

    template <class Parameter>
    struct BandParameter : Parameter, LinkedName
    {
        using Parameter::Parameter;
        juce::String getName(int maximumLength) const override
        {
            return isShared() ? shared.substring(0, maximumLength) : Parameter::getName(maximumLength);
        }
    };
}

void FreeLfoProcessor::refreshParameterNames()
{
    auto on = [this](const char* id) { return apvts.getRawParameterValue(id)->load() > 0.5f ? 1 : 0; };
    const int links = on("mbLink") | on("linkDepth") << 1 | on("linkSmooth") << 2 | on("linkOffset") << 3;
    const int state = links == 0 ? 0 : links | on("mbBands") << 4; // with nothing linked, the band count changes no names
    if (state == namedState) return;
    namedState = state;
    updateHostDisplay(juce::AudioProcessorListener::ChangeDetails().withParameterInfoChanged(true));
}

juce::AudioProcessorValueTreeState::ParameterLayout FreeLfoProcessor::createLayout()
{
    using namespace juce;
    AudioProcessorValueTreeState::ParameterLayout l;
    l.add(std::make_unique<AudioParameterChoice>(ParameterID { "mode", 1 }, "Mode",
                                                 StringArray { "Sync", "Hz" }, 0));

    StringArray divs;
    for (auto* n : divisionNames) divs.add(n);
    l.add(std::make_unique<AudioParameterChoice>(ParameterID { "division", 1 }, "Rate", divs, 5)); // 1/4
    l.add(std::make_unique<AudioParameterBool>(ParameterID { "dotted", 1 }, "Dotted", false));
    l.add(std::make_unique<AudioParameterBool>(ParameterID { "triplet", 1 }, "Triplet", false));
    StringArray gridNames;
    for (int n : gridStops) gridNames.add(String(n));
    l.add(std::make_unique<AudioParameterChoice>(ParameterID { "gridDiv", 1 }, "Grid Lines", gridNames, defaultGridStop)); // curve editor grid + snap

    l.add(std::make_unique<AudioParameterFloat>(ParameterID { "hz", 1 }, "Frequency",
                                                NormalisableRange<float>(0.01f, 40.f, 0.001f, 0.35f), 2.f));
    l.add(std::make_unique<AudioParameterFloat>(ParameterID { "depth", 1 }, "Depth",
                                                NormalisableRange<float>(0.f, 1.f, 0.001f), 1.f));
    l.add(std::make_unique<AudioParameterFloat>(ParameterID { "smooth", 1 }, "Smooth (ms)",
                                                NormalisableRange<float>(0.f, 200.f, 0.01f, 0.4f), 0.f));
    l.add(std::make_unique<AudioParameterFloat>(ParameterID { "offset", 1 }, "Phase Offset",
                                                NormalisableRange<float>(0.f, 1.f, 0.001f), 0.f));
    l.add(std::make_unique<AudioParameterFloat>(ParameterID { "waveOpacity", 1 }, "Waveform Opacity",
                                                NormalisableRange<float>(0.f, 1.f, 0.01f), 1.f));
    l.add(std::make_unique<AudioParameterBool>(ParameterID { "bezier", 1 }, "Bezier Handles", true));
    l.add(std::make_unique<AudioParameterBool>(ParameterID { "retrigger", 1 }, "MIDI Retrigger (Hz mode)", false));
    // Sidechain trigger: a kick in the sidechain starts the curve (off by default)
    l.add(std::make_unique<AudioParameterBool>(ParameterID { "trigger", 1 }, "Sidechain Trigger", false));
    l.add(std::make_unique<AudioParameterFloat>(ParameterID { "trigThresh", 1 }, "Trigger Threshold",
                                                NormalisableRange<float>(-60.f, 0.f, 0.1f), -24.f,
                                                AudioParameterFloatAttributes().withLabel("dB")));
    l.add(std::make_unique<AudioParameterBool>(ParameterID { "trigFull", 1 }, "Trigger Full Band", false));
    l.add(std::make_unique<AudioParameterFloat>(ParameterID { "trigPre", 1 }, "Trigger Pre-duck",
                                                NormalisableRange<float>(0.f, 30.f, 0.1f), 3.f,
                                                AudioParameterFloatAttributes().withLabel("ms")));
    l.add(std::make_unique<AudioParameterFloat>(ParameterID { "trigHold", 1 }, "Trigger Hold-off",
                                                NormalisableRange<float>(5.f, 500.f, 1.f, 0.5f), 60.f,
                                                AudioParameterFloatAttributes().withLabel("ms")));

    // Align: hold the sound back against the kick (no latency reported), and ring-modulate it with the kick
    l.add(std::make_unique<AudioParameterFloat>(ParameterID { "alignMs", 1 }, "Align Delay",
                                                NormalisableRange<float>(0.f, 20.f, 0.01f), 0.f,
                                                AudioParameterFloatAttributes().withLabel("ms")));
    l.add(std::make_unique<AudioParameterFloat>(ParameterID { "ringAmt", 1 }, "Ring Mod Amount",
                                                NormalisableRange<float>(0.f, 1.f, 0.001f), 0.f));
    l.add(std::make_unique<AudioParameterFloat>(ParameterID { "ringSmooth", 1 }, "Ring Mod Smooth",
                                                NormalisableRange<float>(0.f, 1.f, 0.001f), 0.5f));
    // Length: how long after each kick Ring mod works; the top of the range (the default) is "for as long as the kick rings"
    l.add(std::make_unique<AudioParameterFloat>(ParameterID { "ringLen", 1 }, "Ring Mod Length",
                                                NormalisableRange<float>(30.f, 500.f, 1.f, 0.6f), 500.f,
                                                AudioParameterFloatAttributes().withLabel("ms")));
    // Sensitivity: how loud the kick has to be to duck fully; 50 % is as before
    l.add(std::make_unique<AudioParameterFloat>(ParameterID { "ringSens", 1 }, "Ring Mod Sensitivity",
                                                NormalisableRange<float>(0.f, 1.f, 0.001f), 0.5f));

    l.add(std::make_unique<AudioParameterBool>(ParameterID { "adaptive", 1 }, "Adaptive Align", false));
    l.add(std::make_unique<AudioParameterFloat>(ParameterID { "spectraAmt", 1 }, "Spectral Duck Amount",
                                                NormalisableRange<float>(0.f, 1.f, 0.001f), 0.f));
    l.add(std::make_unique<AudioParameterFloat>(ParameterID { "spectraLen", 1 }, "Spectral Duck Length",
                                                NormalisableRange<float>(30.f, 500.f, 1.f, 0.6f), 150.f,
                                                AudioParameterFloatAttributes().withLabel("ms")));

    // ---- Multiband tab ----
    l.add(std::make_unique<AudioParameterBool>(ParameterID { "mb", 1 }, "Multiband", false));
    l.add(std::make_unique<AudioParameterBool>(ParameterID { "bypass", 1 }, "Bypass", false));
    for (const char* id : { "inGain", "outGain" })
        l.add(std::make_unique<AudioParameterFloat>(ParameterID { id, 1 }, String(id) == "inGain" ? "Input Gain" : "Output Gain",
                                                    NormalisableRange<float>(-24.f, 24.f, 0.1f), 0.f,
                                                    AudioParameterFloatAttributes().withLabel("dB")));
    l.add(std::make_unique<AudioParameterChoice>(ParameterID { "clip", 1 }, "Output Clipper", StringArray { "Off", "Soft", "Hard" }, 0));
    l.add(std::make_unique<AudioParameterChoice>(ParameterID { "mbEngine", 1 }, "Multiband Type", StringArray { "Crossover", "Dynamic EQ", "Linear phase" }, 0));
    l.add(std::make_unique<AudioParameterChoice>(ParameterID { "mbBands", 1 }, "Bands", StringArray { "2 bands", "3 bands" }, 1));
    l.add(std::make_unique<AudioParameterFloat>(ParameterID { "xLow", 1 }, "Low Split",
                                                NormalisableRange<float>(40.f, 12000.f, 1.f, 0.3f), 200.f));
    l.add(std::make_unique<AudioParameterFloat>(ParameterID { "xHigh", 1 }, "High Split",
                                                NormalisableRange<float>(500.f, 12000.f, 1.f, 0.4f), 2500.f));
    for (const char* id : { "slopeLow", "slopeHigh" })
        l.add(std::make_unique<AudioParameterChoice>(ParameterID { id, 1 },
                                                     String(id) == "slopeLow" ? "Low Split Slope" : "High Split Slope",
                                                     StringArray { "6 dB/oct", "12 dB/oct", "24 dB/oct", "48 dB/oct", "72 dB/oct", "96 dB/oct" }, 2));
    // Solo is one switch per band, so any combination can be heard together (e.g. lows + mids)
    l.add(std::make_unique<AudioParameterBool>(ParameterID { "soloL", 1 }, "Solo Low", false));
    l.add(std::make_unique<AudioParameterBool>(ParameterID { "soloM", 1 }, "Solo Mid", false));
    l.add(std::make_unique<AudioParameterBool>(ParameterID { "soloH", 1 }, "Solo High", false));
    l.add(std::make_unique<AudioParameterBool>(ParameterID { "mbLink", 1 }, "Link Rates", true));

    const char* names[3] = { "Low", "Mid", "High" };
    for (int b = 0; b < 3; ++b)
    {
        const String sfx = bandSuffix(b), nm = names[b];
        l.add(std::make_unique<BandParameter<AudioParameterChoice>>(ParameterID { "mode" + sfx, 1 }, nm + " Mode", StringArray { "Sync", "Hz" }, 0));
        l.add(std::make_unique<BandParameter<AudioParameterChoice>>(ParameterID { "div" + sfx, 1 }, nm + " Rate", divs, 5));
        l.add(std::make_unique<BandParameter<AudioParameterBool>>(ParameterID { "dot" + sfx, 1 }, nm + " Dotted", false));
        l.add(std::make_unique<BandParameter<AudioParameterBool>>(ParameterID { "trip" + sfx, 1 }, nm + " Triplet", false));
        l.add(std::make_unique<BandParameter<AudioParameterFloat>>(ParameterID { "hz" + sfx, 1 }, nm + " Frequency",
                                                    NormalisableRange<float>(0.01f, 40.f, 0.001f, 0.35f), 2.f));
        l.add(std::make_unique<BandParameter<AudioParameterFloat>>(ParameterID { "depth" + sfx, 1 }, nm + " Depth",
                                                    NormalisableRange<float>(0.f, 1.f, 0.001f), 1.f));
        l.add(std::make_unique<BandParameter<AudioParameterFloat>>(ParameterID { "smooth" + sfx, 1 }, nm + " Smooth (ms)",
                                                    NormalisableRange<float>(0.f, 200.f, 0.01f, 0.4f), 0.f));
        l.add(std::make_unique<BandParameter<AudioParameterFloat>>(ParameterID { "offset" + sfx, 1 }, nm + " Phase Offset",
                                                    NormalisableRange<float>(0.f, 1.f, 0.001f), 0.f));
    }
    // Per-knob links: when on, every band follows one band's value for that control
    l.add(std::make_unique<AudioParameterBool>(ParameterID { "linkDepth", 1 }, "Link Depth", false));
    l.add(std::make_unique<AudioParameterBool>(ParameterID { "linkSmooth", 1 }, "Link Smooth", false));
    l.add(std::make_unique<AudioParameterBool>(ParameterID { "linkOffset", 1 }, "Link Offset", false));
    l.add(std::make_unique<AudioParameterBool>(ParameterID { "polarity", 1 }, "Reverse Input Polarity", false));
    // Each band's own level, after its ducking (never linked: these set the balance between the bands)
    for (int b = 0; b < 3; ++b)
        l.add(std::make_unique<AudioParameterFloat>(ParameterID { "gain" + String(bandSuffix(b)), 1 }, String(names[b]) + " Volume",
                                                    NormalisableRange<float>(minBandDb, maxBandDb, 0.1f), 0.f,
                                                    AudioParameterFloatAttributes().withLabel("dB")));
    // Appended, so the order other hosts see is unchanged
    l.add(std::make_unique<AudioParameterBool>(ParameterID { "midiTrig", 1 }, "MIDI Trigger", false));
    return l;
}

int FreeLfoProcessor::parseDivisionText(const juce::String& text)
{
    auto t = text.trim().toLowerCase().removeCharacters(" ");
    if (t.endsWithChar('d') || t.endsWithChar('t')) t = t.dropLastCharacters(1);
    if (t.containsOnly("0123456789"))            // "8" means 1/8; plain "1" means one bar
        t = t == "1" ? juce::String("1bar") : "1/" + t;
    for (int i = 0; i < numDivisions; ++i)
        if (juce::String(divisionNames[(size_t) i]).toLowerCase().removeCharacters(" ") == t) return i;
    if (t == "1bars") return 3;
    return -1;
}

FreeLfoProcessor::FreeLfoProcessor() : FreeLfoProcessor(juce::PluginHostType().isAbletonLive(), true) {}

FreeLfoProcessor::FreeLfoProcessor(bool inLive, bool talkToCompanion)
    : AudioProcessor(BusesProperties()
                         .withInput("Input", juce::AudioChannelSet::stereo(), true)
                         .withOutput("Output", juce::AudioChannelSet::stereo(), true)
                         .withInput("Sidechain", juce::AudioChannelSet::stereo(), false)),
      liveHost(inLive),
      apvts(*this, nullptr, "STATE", createLayout())
{
    pMode = apvts.getRawParameterValue("mode");
    pDivision = apvts.getRawParameterValue("division");
    pDotted = apvts.getRawParameterValue("dotted");
    pTriplet = apvts.getRawParameterValue("triplet");
    pHz = apvts.getRawParameterValue("hz");
    pDepth = apvts.getRawParameterValue("depth");
    pSmooth = apvts.getRawParameterValue("smooth");
    pOffset = apvts.getRawParameterValue("offset");
    pRetrigger = apvts.getRawParameterValue("retrigger");
    pTrig = apvts.getRawParameterValue("trigger");
    pMidiTrig = apvts.getRawParameterValue("midiTrig");
    pTrigThresh = apvts.getRawParameterValue("trigThresh");
    pTrigHold = apvts.getRawParameterValue("trigHold");
    pTrigPre = apvts.getRawParameterValue("trigPre");
    pTrigFull = apvts.getRawParameterValue("trigFull");
    pAlignMs = apvts.getRawParameterValue("alignMs");
    pRingAmt = apvts.getRawParameterValue("ringAmt");
    pRingSmooth = apvts.getRawParameterValue("ringSmooth");
    pRingLen = apvts.getRawParameterValue("ringLen");
    pRingSens = apvts.getRawParameterValue("ringSens");
    pAdaptive = apvts.getRawParameterValue("adaptive");
    pSpectraAmt = apvts.getRawParameterValue("spectraAmt");
    pSpectraLen = apvts.getRawParameterValue("spectraLen");

    pMb = apvts.getRawParameterValue("mb");
    pBypass = apvts.getRawParameterValue("bypass");
    pClip = apvts.getRawParameterValue("clip");
    pInGain = apvts.getRawParameterValue("inGain");
    pPolarity = apvts.getRawParameterValue("polarity");
    pOutGain = apvts.getRawParameterValue("outGain");
    pEngine = apvts.getRawParameterValue("mbEngine");
    bypassParam = dynamic_cast<juce::RangedAudioParameter*>(apvts.getParameter("bypass"));
    pBands = apvts.getRawParameterValue("mbBands");
    pXLow = apvts.getRawParameterValue("xLow");
    pXHigh = apvts.getRawParameterValue("xHigh");
    for (int b = 0; b < 3; ++b) pSoloBand[b] = apvts.getRawParameterValue(juce::String("solo") + bandSuffix(b));
    for (int b = 0; b < 3; ++b) pBandGain[b] = apvts.getRawParameterValue(juce::String("gain") + bandSuffix(b));
    pSlopeLow = apvts.getRawParameterValue("slopeLow");
    pSlopeHigh = apvts.getRawParameterValue("slopeHigh");
    pLink = apvts.getRawParameterValue("mbLink");
    pLinkDepth = apvts.getRawParameterValue("linkDepth");
    pLinkSmooth = apvts.getRawParameterValue("linkSmooth");
    pLinkOffset = apvts.getRawParameterValue("linkOffset");
    // which parameters turn into "All Bands ..." when their control is linked
    {
        struct Control { const char* id; const char* name; const char* linkId; };
        const Control controls[] = { { "mode", "Mode", "mbLink" }, { "div", "Rate", "mbLink" }, { "dot", "Dotted", "mbLink" },
                                     { "trip", "Triplet", "mbLink" }, { "hz", "Frequency", "mbLink" }, { "depth", "Depth", "linkDepth" },
                                     { "smooth", "Smooth (ms)", "linkSmooth" }, { "offset", "Phase Offset", "linkOffset" } };
        for (const auto& control : controls)
            for (int b = 0; b < 2; ++b) // only Low and Mid can be the one that is followed
                if (auto* linked = dynamic_cast<LinkedName*>(apvts.getParameter(juce::String(control.id) + bandSuffix(b))))
                {
                    linked->shared = juce::String("All Bands ") + control.name;
                    linked->link = apvts.getRawParameterValue(control.linkId);
                    linked->threeBands = pBands;
                    linked->middle = b == 1;
                }
    }
    startTimerHz(10); // tells the DAW when a link (or the band count) changes what a parameter is called
    if (liveHost && talkToCompanion)
    {
        linkHub = std::make_unique<juce::SharedResourcePointer<LiveLink::Hub>>();
        (*linkHub)->add(this);
    }

    for (int b = 0; b < 3; ++b)
    {
        const juce::String sfx = bandSuffix(b);
        band[b] = { apvts.getRawParameterValue("mode" + sfx), apvts.getRawParameterValue("div" + sfx),
                    apvts.getRawParameterValue("hz" + sfx), apvts.getRawParameterValue("depth" + sfx),
                    apvts.getRawParameterValue("smooth" + sfx),
                    apvts.getRawParameterValue("dot" + sfx), apvts.getRawParameterValue("trip" + sfx),
                    apvts.getRawParameterValue("offset" + sfx) };
        bandCycleSeconds[(size_t) b].store(0.5);
    }

    setEnvelope(Envelope()); // default pump shape
    // multiband defaults: the same pump in every band, recovering slowest in the lows and fastest in the highs
    for (int b = 0; b < 3; ++b)
    {
        Envelope e;
        e.resetToBandPump(b);
        setEnvelope(e, b + 1);
    }
}

bool FreeLfoProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    auto out = layouts.getMainOutputChannelSet();
    if (out != juce::AudioChannelSet::mono() && out != juce::AudioChannelSet::stereo()) return false;
    if (out != layouts.getMainInputChannelSet()) return false;

    auto sc = layouts.getChannelSet(true, 1); // optional sidechain
    return sc.isDisabled() || sc == juce::AudioChannelSet::mono() || sc == juce::AudioChannelSet::stereo();
}

// Every number the audio code takes from a setting goes through this. A NaN or infinity (typed text, damaged project
// data, a misbehaving host) would otherwise stick in the smoothers for good, or turn the LFO phase into a table index
// far outside the table and crash the whole DAW.
static inline float readParam(const std::atomic<float>* p, float fallback) noexcept
{
    const float v = p->load(std::memory_order_relaxed);
    return std::isfinite(v) ? v : fallback;
}

FreeLfoProcessor::~FreeLfoProcessor()
{
    stopTimer();
    if (linkHub) (*linkHub)->remove(this);
}

int FreeLfoProcessor::liveDelaySamples() const noexcept
{
    if (! liveHost) return 0;
    // Only the companion sets this, and only while it keeps renewing it.
    return juce::jlimit(0, maxLiveDelay, linkPdcSamples.load(std::memory_order_relaxed));
}

void FreeLfoProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    for (auto* g : { &inGain, &outGain }) g->reset(sampleRate, 0.020);
    inGain.setCurrentAndTargetValue(inputGain());
    outGain.setCurrentAndTargetValue(juce::Decibels::decibelsToGain(readParam(pOutGain, 0.f)));
    for (int b = 0; b < 3; ++b)
    {
        bandVolume[b].reset(sampleRate, 0.020);
        bandVolume[b].setCurrentAndTargetValue(volumeGain(readParam(pBandGain[b], 0.f)));
    }
    dryScratch.setSize(2, juce::jmax(samplesPerBlock, 8192));
    for (auto& list : mixBins) list.assign((size_t) juce::jmax(samplesPerBlock, 8192), 0);
    spectraTrace.assign(mixBins[0].size(), 0.f);
    ringTrace.assign(mixBins[0].size(), 1.f);
    clearEffectPictures();
    for (auto& v : mixLastBin) v = -1;
    dryOnly = false;
    bypassMix = pBypass != nullptr && pBypass->load() > 0.5f ? 1.f : 0.f;
    zcrCoef = 1.f - std::exp(-1.f / (0.025f * (float) sampleRate));
    zcrSmooth = zcEnv = 0.f; zcState = 0;
    c150 = 1.f - std::exp(-juce::MathConstants<float>::twoPi * 150.f / (float) sampleRate);
    c1500 = 1.f - std::exp(-juce::MathConstants<float>::twoPi * 1500.f / (float) sampleRate);
    eCoef = 1.f - std::exp(-1.f / (0.025f * (float) sampleRate));
    lp150 = lp1500 = eLow = eHigh = 0.f;
    for (auto& m : waveMix) m.store(0.f, std::memory_order_relaxed);
    for (auto& h : waveHue) h.store(-1.f, std::memory_order_relaxed);
    freePhase = 0.0;
    smoothedGain = 1.f;
    for (auto& sl : slots)
    {
        sl.audioVersion = -1;
        sl.pinned.points.reserve(Envelope::loadCap);
    }
    crossover.prepare(sampleRate);
    linCrossover.prepare(sampleRate);
    trigDet.prepare(sampleRate);
    trigWasOn = false;
    for (int i = 0; i < 4; ++i) { trigPos[i] = 1.0; trigFast[i] = 0; }
    delayCap = juce::jmax(linCrossover.latency(), (int) std::ceil((adaptLookahead + 0.03) * sampleRate) + 16);
    dryDelay.prepare(delayCap);
    scDelay.prepare(delayCap);
    preDelay.prepare(delayCap);
    scTrigDelay.prepare(delayCap);
    alignDelay.prepare((int) std::ceil(0.0205 * sampleRate));
    capSound.assign((size_t) std::ceil(alignSeconds * sampleRate), 0.f);
    capKick.assign(capSound.size(), 0.f);
    capState.store(alignIdle); capPos.store(0);
    ringEnv = 0.f; ringAmtPrev = 0.f;
    ringDet.prepare(sampleRate);
    ringDet.setThresholdDb(-36.0);
    ringDet.setHoldMs(60.0);
    ringDet.setFullBand(true);   // the window must open on the first rise of the kick, not after a low-pass has let it through
    ringAge = 1 << 30;
    spectra.prepare(sampleRate); spectraAmtPrev = 0.f;
    {
        adaptStep = juce::jmax(1, juce::roundToInt(sampleRate / 6000.0));
        adaptLowA = 1.0 - std::exp(-juce::MathConstants<double>::twoPi * 150.0 / sampleRate);
        for (auto& z : adaptLow) z = 0.0;
        adaptRingSound.assign((size_t) std::ceil(0.45 * sampleRate / adaptStep), 0.f);
        adaptRingKick.assign(adaptRingSound.size(), 0.f);
        const int window = (int) std::ceil(adaptWindow * sampleRate) / adaptStep + 8;
        adaptWs.reserve(window * 4, (int) std::ceil(0.021 * sampleRate / adaptStep) + 4);
        adaptDet.prepare(sampleRate);
        adaptWasOn = false; adaptHave = false; adaptQueueCount = 0; adaptPendingCount = 0;
        streamPos = 0; adaptReadMs.store(-1.f);
    }
    scTrigDelayed.setSize(2, juce::jmax(samplesPerBlock, 8192));
    scDelayed.setSize(2, juce::jmax(samplesPerBlock, 8192));
    setLatencySamples(reportedLatency());
    dynEq.reset();
    kickPos = 0; kickWritten.store(0); kickDone = {};
    for (int b = 0; b < 3; ++b)
        for (int i = 0; i < waveBins; ++i) { kickFrom[(size_t) b][(size_t) i].store(0); kickTo[(size_t) b][(size_t) i].store(0); }
    for (int b = 0; b < 3; ++b) { bandFreePhase[b] = 0.0; bandSmoothed[b] = 1.f; bandLastBin[b] = -1; laneSigValid[b] = false; laneDeclick[b] = 0; gate[b] = 1.f; }
    structureInit = false; fadeOutLeft = fadeInLeft = 0;
    singleSigValid = false; singleDeclick = 0;
    expectedPpqValid = false; fcLowS = fcHighS = -1.0; glideProgress = 0;
}

Envelope FreeLfoProcessor::getEnvelope(int slot) const
{
    const auto& sl = slots[juce::jlimit(0, numSlots - 1, slot)];
    const juce::SpinLock::ScopedLockType lock(sl.lock);
    auto copy = sl.env;
    if (const float x = kickPosition(juce::jlimit(0, numSlots - 1, slot)); x >= 0.f)
        if (auto it = std::find_if(copy.points.begin(), copy.points.end(), [](const EnvPoint& q) { return q.kick; }); it != copy.points.end() && it->x != x)
        {
            it->x = x;
            copy.normalize();
        }
    return copy;
}

void FreeLfoProcessor::setEnvelope(const Envelope& e, int slot)
{
    auto& sl = slots[juce::jlimit(0, numSlots - 1, slot)];
    Envelope copy = e;
    copy.normalize();
    const juce::SpinLock::ScopedLockType lock(sl.lock);
    sl.env = copy;
    sl.lastPin.store(-1.f, std::memory_order_relaxed);
    sl.env.bake(sl.shared.data());
    slotHasKick[(size_t) juce::jlimit(0, numSlots - 1, slot)].store(std::any_of(sl.env.points.begin(), sl.env.points.end(), [](const EnvPoint& q) { return q.kick; }),
                                                                  std::memory_order_relaxed);
    // A curve ends at the height it starts at (so a loop has no seam). When its last stretch is a drop (the default pump
    // falls back to 0 for the next kick), that closing drop belongs to looping: the trigger's one-shot plays up to the
    // point before it and waits there (full level, for the default pump). A last stretch that rises or stays level plays.
    const auto& pts = sl.env.points;
    sl.sharedEndX = pts.size() >= 2 && pts[pts.size() - 2].y > pts.back().y + 1e-4f ? pts[pts.size() - 2].x : 1.f;
    sl.version.fetch_add(1, std::memory_order_release);
}

FreeLfoProcessor::UndoState FreeLfoProcessor::captureUndoState() const
{
    UndoState s;
    for (int i = 0; i < numSlots; ++i) s.env[(size_t) i] = getEnvelope(i);
    s.bezier = apvts.getRawParameterValue("bezier")->load() > 0.5f;
    s.preMs = apvts.getRawParameterValue("trigPre")->load();
    return s;
}

void FreeLfoProcessor::pushUndo(UndoState before)
{
    undoStack.push_back(std::move(before));
    while (undoStack.size() > maxUndo) undoStack.pop_front();
    redoStack.clear();
}

static void setSwitch(juce::AudioProcessorValueTreeState& apvts, const char* id, bool on)
{
    if (auto* prm = apvts.getParameter(id))
        if ((prm->getValue() > 0.5f) != on)
        {
            prm->beginChangeGesture();
            prm->setValueNotifyingHost(on ? 1.f : 0.f);
            prm->endChangeGesture();
        }
}

void FreeLfoProcessor::applyUndoState(const UndoState& s)
{
    if (s.bands >= 0) setSwitch(apvts, "mbBands", s.bands == 1);
    restoringUndo = true; // setting the Bezier switch must not convert the curves a second time
    if (auto* prm = apvts.getParameter("bezier"))
        if ((prm->getValue() > 0.5f) != s.bezier)
        {
            prm->beginChangeGesture();
            prm->setValueNotifyingHost(s.bezier ? 1.f : 0.f);
            prm->endChangeGesture();
        }
    for (int i = 0; i < numSlots; ++i) setEnvelope(s.env[(size_t) i], i);
    restoringUndo = false;
    if (s.preMs >= 0.f)
        if (auto* prm = apvts.getParameter("trigPre"))
        {
            prm->beginChangeGesture();
            prm->setValueNotifyingHost(prm->convertTo0to1(s.preMs));
            prm->endChangeGesture();
        }
}

void FreeLfoProcessor::applyCurve(Envelope e, int slot)
{
    if (apvts.getRawParameterValue("bezier")->load() > 0.5f) e.convertToBezier(); else e = e.simplifiedCopy();
    pushUndo(captureUndoState());
    setEnvelope(e, slot);
}

void FreeLfoProcessor::applyBandCurves(const std::array<Envelope, 3>& curves, bool threeBands)
{
    auto before = captureUndoState();
    before.bands = apvts.getRawParameterValue("mbBands")->load() > 0.5f ? 1 : 0;
    pushUndo(std::move(before));
    const bool bezier = apvts.getRawParameterValue("bezier")->load() > 0.5f;
    for (int b = 0; b < 3; ++b)
    {
        if (b == 1 && !threeBands) continue;
        Envelope e = curves[(size_t) b];
        if (bezier) e.convertToBezier(); else e = e.simplifiedCopy();
        setEnvelope(e, b + 1);
    }
    setSwitch(apvts, "mbBands", threeBands);
}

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
    if (onlyBand == 1 && apvts.getRawParameterValue("mbBands")->load() <= 0.5f) return;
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

kickfit::Result FreeLfoProcessor::fitCurveToKick(int slot, kickfit::Style style)
{
    slot = juce::jlimit(0, numSlots - 1, slot);
    kickfit::Result result;
    if (! sidechainActive.load()) { result.status = kickfit::Status::noSidechain; return result; }
    if (scFresh[(size_t) slot].load() < waveBins - 8) { result.status = kickfit::Status::notReady; return result; }
    if (slot > 0) refreshBandKick();

    // the loudest |sample| of each slice, for one slot
    using Bins = std::array<std::atomic<float>, waveBins>;
    auto loudestPerSlice = [](const Bins& mn, const Bins& mx) {
        std::vector<float> peaks((size_t) waveBins);
        for (size_t i = 0; i < peaks.size(); ++i)
            peaks[i] = juce::jmax(std::abs(mn[i].load(std::memory_order_relaxed)), std::abs(mx[i].load(std::memory_order_relaxed)));
        return peaks;
    };
    auto peaksOf = [&](int which) {
        return loudestPerSlice(which > 0 ? bandScMin[(size_t) which - 1] : scMin, which > 0 ? bandScMax[(size_t) which - 1] : scMax);
    };
    const auto peaks = peaksOf(slot);
    // the sound being ducked, as it came in, over the same cycle (the band's own part of it in Multiband)
    auto sound = loudestPerSlice(slot > 0 ? bwMin[(size_t) slot - 1] : waveMin, slot > 0 ? bwMax[(size_t) slot - 1] : waveMax);
    for (const auto& cycleBefore : olderSound[(size_t) slot]) // ... and the loudest it was in the cycles before that one
        for (size_t i = 0; i < sound.size(); ++i) sound[i] = juce::jmax(sound[i], cycleBefore[i].load(std::memory_order_relaxed));

    if (slot > 0) // the outline is scaled to its own peak, so a band with only a faint trace of the kick must be caught here
    {
        auto loudest = [](const std::vector<float>& v) { return *std::max_element(v.begin(), v.end()); };
        const bool three = apvts.getRawParameterValue("mbBands")->load() > 0.5f;
        float overall = 0.f;
        for (int other = 1; other <= 3; ++other)
            if (three || other != 2) overall = juce::jmax(overall, loudest(peaksOf(other)));
        if (overall >= kickfit::silence && loudest(peaks) < 0.1f * overall) // more than 20 dB under the strongest band
        {
            result.status = kickfit::Status::bandQuiet;
            return result;
        }
    }

    const double cycle = slot > 0 ? bandCycleSeconds[(size_t) slot - 1].load() : cycleSeconds.load();
    // "Maximize" works from how the two really add up (Headroom.h)
    std::vector<float> opening, reversedOpening, soundPower;
    const float depth = readParam(pDepth, 1.f);
    if (slot == 0 && style == kickfit::Style::maximize)
    {
        std::vector<std::vector<float>> cycles;
        for (const auto& data : headroomData)
        {
            std::vector<float> copy(data.size());
            for (size_t i = 0; i < data.size(); ++i) copy[i] = data[i].load(std::memory_order_relaxed);
            cycles.push_back(std::move(copy));
        }
        soundPower.resize(waveBins);
        float kickPeak = 0.f, soundPeak = 0.f;
        for (const auto& one : cycles)
            for (int i = 0; i < waveBins; ++i)
            {
                kickPeak = juce::jmax(kickPeak, one[(size_t) (i * headroom::values)]);
                const float power = one[(size_t) (i * headroom::values + headroom::gains + 2)];
                soundPower[(size_t) i] += power;
                soundPeak = juce::jmax(soundPeak, std::sqrt(power));
            }
        for (float v : sound) soundPeak = juce::jmax(soundPeak, v * std::abs(juce::Decibels::decibelsToGain(readParam(pOutGain, 0.f))));
        const int radius = juce::jlimit(1, waveBins / 16, (int) std::lround(0.013 / (cycle / waveBins)));
        const float ceiling = juce::jmax(kickPeak, soundPeak);
        opening = headroom::allowed(cycles, waveBins, ceiling, kickPeak, radius);
        reversedOpening = headroom::allowed(cycles, waveBins, ceiling, kickPeak, radius, true);
        // the plugin's gain is 1 - depth x (1 - curve): find the curve that gives the allowed gain
        if (depth > 0.001f)
            for (auto* list : { &opening, &reversedOpening })
                for (auto& g : *list) g = juce::jlimit(0.f, 1.f, 1.f - (1.f - g) / depth);
    }

    result = kickfit::analyse(peaks, cycle, style, sound, opening);
    if (! reversedOpening.empty() && result.status == kickfit::Status::ok && ! result.wholeCycle)
    {
        const auto other = kickfit::analyse(peaks, cycle, style, sound, reversedOpening);
        if (other.status == kickfit::Status::ok && ! other.wholeCycle)
        {
            // An opening during a rest adds area to the graph but keeps no sound.
            // Compare the energy each curve would pass at the current Depth.
            auto retained = [&](const Envelope& e) {
                double sum = 0.0;
                for (int i = 0; i < waveBins; ++i)
                {
                    const float gain = 1.f - depth * (1.f - e.evaluate(((float) i + 0.5f) / waveBins));
                    sum += soundPower[(size_t) i] * gain * gain;
                }
                return sum;
            };
            result.flipHelps = retained(other.curve) > retained(result.curve) * (1.0 + kickfit::flipWorthIt);
        }
    }
    if (result.status == kickfit::Status::ok)
    {
        // with the sidechain trigger the curve is played once per kick: up at both ends, down on the kick line
        if ((pTrig != nullptr && pTrig->load() > 0.5f || midiTriggerOn()) && cycle > 1e-4)
            kickfit::forTrigger(result.curve, (float) (readParam(pTrigPre, 0.f) * 0.001 / cycle));
        applyCurve(result.curve, slot);
    }
    return result;
}

bool FreeLfoProcessor::undo()
{
    if (undoStack.empty()) return false;
    const auto s = std::move(undoStack.back());
    undoStack.pop_back();
    auto current = captureUndoState();
    if (s.bands >= 0) current.bands = apvts.getRawParameterValue("mbBands")->load() > 0.5f ? 1 : 0;
    redoStack.push_back(std::move(current));
    applyUndoState(s);
    return true;
}

bool FreeLfoProcessor::redo()
{
    if (redoStack.empty()) return false;
    const auto s = std::move(redoStack.back());
    redoStack.pop_back();
    auto current = captureUndoState();
    if (s.bands >= 0) current.bands = apvts.getRawParameterValue("mbBands")->load() > 0.5f ? 1 : 0;
    undoStack.push_back(std::move(current));
    applyUndoState(s);
    return true;
}

void FreeLfoProcessor::convertCurveMode(bool toBezier)
{
    if (restoringUndo) return;
    { auto before = captureUndoState(); before.bezier = !toBezier; pushUndo(std::move(before)); }
    for (int slot = 0; slot < numSlots; ++slot)
    {
        Envelope e = getEnvelope(slot);
        if (toBezier) e.convertToBezier(); else e.convertToSimple();
        setEnvelope(e, slot);
    }
}

// Audio thread: pull in a newly baked table if one is available. Never blocks.
void FreeLfoProcessor::syncTable(int slot)
{
    auto& sl = slots[slot];
    const int v = sl.version.load(std::memory_order_acquire);
    if (v == sl.audioVersion) return;
    const juce::SpinLock::ScopedTryLockType lock(sl.lock);
    if (lock.isLocked())
    {
        sl.audio = sl.shared;
        sl.audioEndX = sl.sharedEndX;
        sl.pin = -1;
        if (hasKickPoint(slot) && sl.env.points.size() <= sl.pinned.points.capacity())
        {
            sl.pinned.points.assign(sl.env.points.begin(), sl.env.points.end());
            auto& pts = sl.pinned.points;
            for (size_t i = 1; i + 1 < pts.size(); ++i)
                if (pts[i].kick) { sl.pin = (int) i; break; }
            sl.valid.set();
        }
        sl.audioVersion = v;
    }
}

// One-pole smoothing step that always arrives exactly: a plain one-pole stalls a few ulps short of its target
// (the increment rounds to nothing), which would leave a "100%" gain at 0.999993 and break the perfect null
static inline float smoothStep(float y, float target, float c)
{
    const float next = c * y + (1.f - c) * target;
    return (next == y || std::fabs(next - target) < 1e-7f) ? target : next;
}

// Bypass uses a 10 ms crossfade. Delay paths must keep receiving current input
// while dry, otherwise un-bypassing plays the contents of an old delay line.
void FreeLfoProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;   // also covers the crossfade arithmetic below
    const float target = pBypass->load() > 0.5f ? 1.f : 0.f;
    const int n = buffer.getNumSamples();
    auto mainBuf = getBusBuffer(buffer, false, 0);
    const int nch = mainBuf.getNumChannels();

    // The dry sound runs through the same delay as the Linear phase bands, so bypass never moves the sound in time.
    // The line is fed all the time (cheap), so switching to that type never plays stale audio.
    const int latencyNow = wantedLatency();
    const bool delayDry = latencyNow > 0 && nch <= 2 && n <= dryScratch.getNumSamples();
    if (nch <= 2 && n <= dryScratch.getNumSamples())
    {
        const float* in[2] = { mainBuf.getReadPointer(0), nch > 1 ? mainBuf.getReadPointer(1) : mainBuf.getReadPointer(0) };
        float* out[2] = { dryScratch.getWritePointer(0), dryScratch.getWritePointer(1) };
        if (nch > 0) dryDelay.push(in, nch, n, out, latencyNow);
    }

    if (bypassMix >= 1.f && target >= 1.f)
    {
        if (! dryOnly)
        {
            dryOnly = true;
            crossover.reset();
            dynEq.reset();
            spectra.reset();
            ringDet.reset();
            ringAge = 1 << 30;
            ringEnv = 0.f;
            trigWasOn = false;
            std::fill_n(trigHist, trigHistSize, 0.f);
            for (auto& fresh : scFresh) fresh.store(0, std::memory_order_relaxed);
        }
        const bool keepHistory = delayDry || applied.pre > 0 || applied.linear()
                                 || ! alignDelay.idle(readParam(pAlignMs, 0.f));
        if (keepHistory && n <= dryScratch.getNumSamples())
        {
            // Advance delay lines and Linear phase partitions only. The oscillator stays paused.
            processActive(buffer, midi);
            for (int ch = 0; ch < nch; ++ch) mainBuf.copyFrom(ch, 0, dryScratch, ch, 0, n);
        }
        else
        {
            preDelay.valid = scDelay.valid = scTrigDelay.valid = 0;
            streamPos += n;
        }
        if (editorOpen.load(std::memory_order_relaxed) && nch > 0 && n > 0)   // keep the IN / OUT meters honest
        {
            float pk = 0.f;
            for (int ch = 0; ch < nch; ++ch) pk = juce::jmax(pk, mainBuf.getMagnitude(ch, 0, n));
            const float fall = std::pow(10.f, -80.f * ((float) n / (float) getSampleRate()) / 20.f);
            for (auto* m : { &meterIn, &meterOut }) m->store(juce::jmax(m->load(std::memory_order_relaxed) * fall, pk), std::memory_order_relaxed);
        }
        return;
    }
    dryOnly = false;
    if (bypassMix <= 0.f && target <= 0.f) { processActive(buffer, midi); return; }

    if (n > dryScratch.getNumSamples() || nch > dryScratch.getNumChannels())   // a host block larger than promised: switch at once
    {
        bypassMix = target;
        if (target < 1.f) processActive(buffer, midi);
        return;
    }
    if (! delayDry) for (int ch = 0; ch < nch; ++ch) dryScratch.copyFrom(ch, 0, mainBuf, ch, 0, n);
    processActive(buffer, midi);
    const float step = 1.f / juce::jmax(1.f, 0.010f * (float) getSampleRate());
    float m = bypassMix;
    for (int i = 0; i < n; ++i)
    {
        m = m < target ? juce::jmin(target, m + step) : juce::jmax(target, m - step);
        for (int ch = 0; ch < nch; ++ch)
        {
            auto* wet = mainBuf.getWritePointer(ch);
            wet[i] = wet[i] * (1.f - m) + dryScratch.getReadPointer(ch)[i] * m;
        }
    }
    bypassMix = m;
}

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
    auto set = [this](const char* id, float plain) {
        if (auto* prm = apvts.getParameter(id))
        {
            prm->beginChangeGesture();
            prm->setValueNotifyingHost(prm->convertTo0to1(plain));
            prm->endChangeGesture();
        }
    };
    set("alignMs", r.delayMs);
    const bool nowReversed = pPolarity != nullptr && pPolarity->load() > 0.5f;   // the recording already had it applied
    set("polarity", (nowReversed != r.invert) ? 1.f : 0.f);
    return r;
}

void FreeLfoProcessor::matchRateForModeSwitch(const juce::String& suffix, bool toHz)
{
    const bool band = suffix.isNotEmpty();
    const juce::String divId = band ? "div" + suffix : "division", dotId = band ? "dot" + suffix : "dotted",
                       tripId = band ? "trip" + suffix : "triplet", hzId = "hz" + suffix;
    const double bpm = hostBpm.load(std::memory_order_relaxed);
    auto value = [this](const juce::String& id) { return apvts.getRawParameterValue(id)->load(); };
    auto set = [this](const juce::String& id, float plain) {
        if (auto* p = apvts.getParameter(id))
        {
            p->beginChangeGesture();
            p->setValueNotifyingHost(p->convertTo0to1(plain));
            p->endChangeGesture();
        }
    };
    if (toHz)
        set(hzId, (float) juce::jlimit(0.01, 40.0, syncRateHz(juce::roundToInt(value(divId)), value(dotId) > 0.5f, value(tripId) > 0.5f, bpm)));
    else
    {
        const auto c = nearestSync(value(hzId), bpm);
        set(divId, (float) c.division);
        set(dotId, c.dotted ? 1.f : 0.f);
        set(tripId, c.triplet ? 1.f : 0.f);
    }
}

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

bool FreeLfoProcessor::liveLinear() const
{
    return pMb != nullptr && pEngine != nullptr && pMb->load() > 0.5f && juce::roundToInt(pEngine->load()) == engineLinearPhase;
}

// The pre-duck as samples: only while the trigger is on. Never more than the delay lines hold (Linear phase's latency, about 48 ms).
int FreeLfoProcessor::preSamples() const
{
    if (pTrig == nullptr || pTrigPre == nullptr || ! preAvailable()) return 0;
    const float ms = readParam(pTrigPre, 0.f);
    return juce::jlimit(0, delayCap, juce::roundToInt(ms * 0.001 * getSampleRate()));
}

int FreeLfoProcessor::adaptSamples() const
{
    return pAdaptive != nullptr && pAdaptive->load() > 0.5f && ! liveLinear() ? juce::roundToInt(adaptLookahead * getSampleRate()) : 0;
}

// Linear phase already delays everything, so a pre-duck costs nothing there; otherwise the pre-duck and Adaptive's look-ahead are the latency.
int FreeLfoProcessor::wantedLatency() const
{
    if (liveLinear()) return linCrossover.latency();
    const int adapt = adaptSamples();
    return adapt > 0 ? adapt : preSamples();   // with Adaptive on the pre-duck is free: the look-ahead covers it
}

// The input stage's gain: the IN knob, negative when the polarity is reversed
float FreeLfoProcessor::inputGain() const
{
    const float gain = juce::Decibels::decibelsToGain(readParam(pInGain, 0.f));
    return pPolarity != nullptr && pPolarity->load() > 0.5f ? -gain : gain;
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

void FreeLfoProcessor::switchStructure(const Structure& live)
{
    if (live.multiband && (!applied.multiband || applied.engine != live.engine || applied.slopeLow != live.slopeLow || applied.slopeHigh != live.slopeHigh
                           || applied.three != live.three))
    {
        crossover.reset();   // a different filter structure can't inherit the old state; nobody can hear it
        linCrossover.reset();
        dynEq.reset();
        fcLowS = fcHighS = -1.0; glideProgress = 0;
    }
    if (applied.multiband != live.multiband || applied.engine != live.engine || applied.three != live.three)
        spectra.reset();
    applied = live;
    singleSigValid = false;
    for (auto& v : laneSigValid) v = false;
    expectedPpqValid = false;
}

void FreeLfoProcessor::processActive(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;
    for (int sl = 0; sl < numSlots; ++sl) syncTable(sl);

    const int numSamples = buffer.getNumSamples();
    // The host buffer holds main + sidechain channels; only touch the main bus.
    auto mainBuf = getBusBuffer(buffer, false, 0);
    const int numChannels = mainBuf.getNumChannels();
    const double sr = getSampleRate();
    const int clipMode = pClip != nullptr ? juce::roundToInt(readParam(pClip, 0.f)) : 0;

    // IN trim (and polarity: simply a negative gain, so switching it glides through zero instead of clicking) first, so
    // the meters, the displays and the processing all see the trimmed signal. No delay and no memory either way.
    // At 0 dB (and settled) the audio is not touched at all, which keeps the null bit-exact.
    inGain.setTargetValue(inputGain());
    outGain.setTargetValue(juce::Decibels::decibelsToGain(readParam(pOutGain, 0.f)));
    if (inGain.isSmoothing() || inGain.getTargetValue() != 1.f) inGain.applyGain(mainBuf, numSamples);

    const float* scData[2] = { nullptr, nullptr };
    int scChannels = 0;
    if (getBusCount(true) > 1 && getBus(true, 1)->isEnabled())
    {
        auto sc = getBusBuffer(buffer, true, 1);
        scChannels = juce::jmin(2, sc.getNumChannels());
        for (int c = 0; c < scChannels; ++c) scData[c] = sc.getReadPointer(c);
    }
    sidechainActive.store(scChannels > 0, std::memory_order_relaxed);
    // Auto align is listening: keep the sound (after the IN trim, before any delay) and the kick side by side
    if (scChannels > 0 && numChannels > 0 && capState.load(std::memory_order_acquire) == alignListening)
    {
        int at = capPos.load(std::memory_order_relaxed);
        const int len = (int) capSound.size();
        for (int i = 0; i < numSamples && at < len; ++i, ++at)
        {
            float x = 0.f, k = 0.f;
            for (int ch = 0; ch < numChannels; ++ch) x += mainBuf.getReadPointer(ch)[i];
            for (int c = 0; c < scChannels; ++c) k += scData[c][i];
            capSound[(size_t) at] = x / (float) numChannels;
            capKick[(size_t) at] = k / (float) scChannels;
        }
        capPos.store(at, std::memory_order_relaxed);
        if (at >= len) capState.store(alignReady, std::memory_order_release);
    }
    // Adaptive looks at the input as it arrives
    {
        const bool adaptNow = pAdaptive != nullptr && pAdaptive->load() > 0.5f && ! liveLinear();
        if (adaptNow)
        {
            if (! adaptWasOn) { adaptDet.reset(); for (auto& z : adaptLow) z = 0.0; adaptQueueCount = 0; adaptPendingCount = 0; adaptHave = false; }
            adaptFeed(mainBuf, scData, scChannels, numSamples);
        }
        adaptWasOn = adaptNow;
    }
    // the sidechain delayed by the Linear phase latency (or by the pre-duck), fed all the time so it is ready the moment
    // that starts. The displays pair it with the audio, so it is delayed exactly as much as the audio is.
    const int preReq = preSamples();   // the pre-duck asked for, in samples
    const int adaptReq = adaptSamples();
    Structure live;
    live.multiband = pMb->load() > 0.5f;
    live.engine = juce::jlimit(0, 2, juce::roundToInt(pEngine->load()));
    live.three = pBands->load() > 0.5f;
    live.slopeLow = juce::jlimit(0, numSlopes - 1, (int) readParam(pSlopeLow, 2.f));
    live.slopeHigh = juce::jlimit(0, numSlopes - 1, (int) readParam(pSlopeHigh, 2.f));
    live.pre = live.linear() ? 0 : adaptReq > 0 ? adaptReq : preReq;
    live.adapt = live.linear() ? 0 : adaptReq;
    // MIDI trigger: notes start the curve when the trigger would hear the same moment in the sidechain
    collectNoteOns(midi, numSamples, applied.linear() ? linCrossover.latency() - preReq : applied.adapt > 0 ? applied.adapt - preReq : 0);
    if (!structureInit) { applied = live; structureInit = true; }

    // While fully dry the path is inaudible, so switches can happen at once.
    if (dryOnly)
    {
        if (! (applied == live)) switchStructure(live);
        fadeOutLeft = fadeInLeft = 0;
    }
    bool scDelayValid = false, scTrigValid = false;
    if (scChannels > 0 && numSamples <= scDelayed.getNumSamples())
    {
        float* o[2] = { scDelayed.getWritePointer(0), scDelayed.getWritePointer(1) };
        scDelay.push(scData, scChannels, numSamples, o, applied.linear() ? linCrossover.latency() : applied.pre);
        scDelayValid = true;
    }
    // Linear phase with a pre-duck: the trigger listens to the sidechain earlier than the audio by the pre-duck
    if (scChannels > 0 && preReq > 0 && liveLinear() && numSamples <= scTrigDelayed.getNumSamples())
    {
        float* o[2] = { scTrigDelayed.getWritePointer(0), scTrigDelayed.getWritePointer(1) };
        scTrigDelay.push(scData, scChannels, numSamples, o, linCrossover.latency() - preReq);
        scTrigValid = true;
    }
    // Adaptive without Linear phase: the trigger listens to the sidechain as late as the audio is, less the pre-duck (the curve still starts early)
    if (scChannels > 0 && adaptReq > 0 && ! liveLinear() && numSamples <= scTrigDelayed.getNumSamples())
    {
        float* o[2] = { scTrigDelayed.getWritePointer(0), scTrigDelayed.getWritePointer(1) };
        scTrigDelay.push(scData, scChannels, numSamples, o, adaptReq - preReq);   // earlier than the audio by the pre-duck
        scTrigValid = true;
    }
    if (! scDelayValid) scDelay.valid = 0;
    if (! scTrigValid) scTrigDelay.valid = 0;
    if (scChannels > 0 && trigMonitor.load(std::memory_order_relaxed) && pTrig->load() < 0.5f) trigWatch(scData, scChannels, numSamples);
    // slices that are not being recorded right now go stale
    for (int sl = 0; sl < numSlots; ++sl)
        if (scChannels == 0 || ! editorOpen.load(std::memory_order_relaxed) || (sl > 0) != (pMb->load() > 0.5f))
            scFresh[(size_t) sl].store(0, std::memory_order_relaxed);

    // peak meters and the live spectrum only run while the editor is open
    const bool watching = ! dryOnly && editorOpen.load(std::memory_order_relaxed) && numChannels > 0;
    auto meterUpdate = [&](std::atomic<float>& m, float peak) {
        const float fall = std::pow(10.f, -80.f * ((float) numSamples / (float) sr) / 20.f);   // 80 dB per second: follows loud, pumping material
        m.store(juce::jmax(m.load(std::memory_order_relaxed) * fall, peak), std::memory_order_relaxed);
    };
    if (watching)
    {
        float pk = 0.f;
        for (int ch = 0; ch < numChannels; ++ch) pk = juce::jmax(pk, mainBuf.getMagnitude(ch, 0, numSamples));
        meterUpdate(meterIn, pk);
        if (pk > overLevel) oversIn.fetch_add(1, std::memory_order_relaxed);
    }

    // live spectrum (multiband strip): keep the newest input samples, before any processing
    int specStart = -1;
    if (watching && pMb->load() > 0.5f)
    {
        int w = specPos.load(std::memory_order_relaxed);
        specStart = w;
        for (int i = 0; i < numSamples; ++i)
        {
            float m = 0.f;
            for (int ch = 0; ch < numChannels; ++ch) m += mainBuf.getReadPointer(ch)[i];
            specFifo[(size_t) w].store(m / (float) numChannels, std::memory_order_relaxed);
            w = (w + 1) % specSize;
        }
        specPos.store(w, std::memory_order_release);
    }

    HostInfo host;
    if (auto* ph = getPlayHead())
        if (auto pos = ph->getPosition())
        {
            if (auto b = pos->getBpm()) host.bpm = *b;
            if (auto p = pos->getPpqPosition()) { host.ppq = *p; host.havePpq = true; }
            host.playing = pos->getIsPlaying();
        }
    // the host's numbers get the same distrust as the settings
    if (! (std::isfinite(host.bpm) && host.bpm >= 1.0 && host.bpm <= 10000.0)) host.bpm = HostInfo{}.bpm;
    if (! (std::isfinite(host.ppq) && std::fabs(host.ppq) < 1e12)) { host.ppq = 0.0; host.havePpq = false; }
    hostBpm.store(host.bpm, std::memory_order_relaxed);
    playJustStarted = host.playing && host.havePpq && !hostWasPlaying;
    hostWasPlaying = host.playing;

    if (host.playing) scopeRun = editorOpen.load(std::memory_order_relaxed) ? (live.multiband ? 1 : 0) : -1;

    const double ppqPerSample = host.bpm / 60.0 / sr;
    // Live's beat clock leads audio delayed by earlier devices. Only Sync uses this position.
    if (liveHost && host.havePpq && host.playing)
        host.ppq -= liveDelaySamples() * ppqPerSample;
    const int fadeN = juce::jmax(8, (int) (fadeMs * 0.001 * sr));
    const float* scAt[2] = { nullptr, nullptr };

    // Chop the block into pieces wherever the signal path has to change, so a structural switch is a quick
    // dip (old path out, new path in) instead of a click. Normally this is a single piece.
    int pos = 0;
    while (pos < numSamples)
    {
        if (fadeOutLeft == 0 && fadeInLeft == 0 && !(applied == live)) fadeOutLeft = fadeN;

        int seg = numSamples - pos;
        float g0 = 1.f, g1 = 1.f;
        if (fadeOutLeft > 0)
        {
            seg = juce::jmin(seg, fadeOutLeft);
            g0 = (float) fadeOutLeft / (float) fadeN;
            g1 = (float) (fadeOutLeft - seg) / (float) fadeN;
        }
        else if (fadeInLeft > 0)
        {
            seg = juce::jmin(seg, fadeInLeft);
            g0 = 1.f - (float) fadeInLeft / (float) fadeN;
            g1 = 1.f - (float) (fadeInLeft - seg) / (float) fadeN;
        }

        juce::AudioBuffer<float> view(mainBuf.getArrayOfWritePointers(), numChannels, pos, seg);
        HostInfo h = host;
        h.ppq = host.ppq + (double) pos * ppqPerSample;
        // Adaptive: the audio comes out late, so a curve locked to the song runs late with it, then (the look-ahead being there anyway)
        // a pre-duck moves it ahead again: the kick lands at the Pre-duck handle, as it does with the trigger
        if (applied.adapt > 0) h.ppq -= (double) (applied.adapt - preSamples()) * ppqPerSample;
        // the Linear phase bands are late: the sidechain (the kick on the displays) is delayed to match
        for (int c = 0; c < scChannels; ++c)
        {
            scAt[c] = ((applied.linear() || applied.pre > 0) && scDelayValid ? scDelayed.getReadPointer(c) : scData[c]) + pos;
            // what the trigger hears: the sidechain as it is (the audio is delayed by the pre-duck), or in Linear phase delayed a bit less than the audio
            trigSrc[c] = (applied.linear() ? (scTrigValid ? scTrigDelayed.getReadPointer(c) : scAt[c] - pos)
                                           : (applied.adapt > 0 && scTrigValid ? scTrigDelayed.getReadPointer(c) : scData[c])) + pos;
        }
        // the pre-duck: the audio goes through the delay (fed whenever it is on or about to be, so it is full when it starts)
        if (live.pre > 0 || applied.pre > 0)
        {
            float* ptr[2] = { view.getWritePointer(0), numChannels > 1 ? view.getWritePointer(1) : view.getWritePointer(0) };
            preDelay.push(ptr, juce::jmin(2, numChannels), seg, ptr, applied.pre);
        }
        else preDelay.valid = 0;

        // Align: the sound is held back against the kick (the curve and the sidechain keep their timing). With Adaptive on, each
        // kick's own measurement takes over (crossfaded in as the kick comes out), and the line is fed all the time.
        {
            const bool adaptOn = applied.adapt > 0;
            const float manual = (float) juce::roundToInt(readParam(pAlignMs, 0.f) * 0.001 * sr);
            const int fadeLen = juce::jmax(16, (int) (0.010 * sr));
            const long long start = streamPos + pos;
            float* ptr[2] = { view.getWritePointer(0), numChannels > 1 ? view.getWritePointer(1) : view.getWritePointer(0) };
            const int ch = juce::jmin(2, numChannels);
            if (! adaptOn && adaptHave) { adaptHave = false; adaptPendingCount = 0; adaptReadMs.store(-1.f, std::memory_order_relaxed); alignDelay.startFade(alignDelay.cur, 1.f, fadeLen); }
            int done = 0;
            auto runTo = [&](int upTo) {
                const float target = adaptHave ? adaptDelaySamples : manual;
                if (upTo > done && (adaptOn || ! alignDelay.idle(target)))
                {
                    float* part[2] = { ptr[0] + done, ptr[1] + done };
                    alignDelay.process(part, ch, upTo - done, target);
                }
                done = upTo;
            };
            while (adaptOn && adaptPendingCount > 0 && adaptPending[0].at < start + seg)
            {
                runTo((int) juce::jmax<long long>(0, adaptPending[0].at - start));
                adaptHave = true;
                adaptDelaySamples = adaptPending[0].delay;
                alignDelay.startFade(adaptDelaySamples, adaptPending[0].invert ? -1.f : 1.f, fadeLen);
                adaptReadMs.store((float) (adaptDelaySamples * 1000.0 / sr), std::memory_order_relaxed);
                adaptReadInvert.store(adaptPending[0].invert, std::memory_order_relaxed);
                for (int j = 1; j < adaptPendingCount; ++j) adaptPending[j - 1] = adaptPending[j];
                --adaptPendingCount;
            }
            runTo(seg);
        }

        scopeHold = ! host.playing && scopeRun == (applied.multiband ? 1 : 0);
        recordMix = ! dryOnly && ! scopeHold && scChannels > 0 && editorOpen.load(std::memory_order_relaxed) && seg <= (int) mixBins[0].size();
        if (! recordMix)
            for (auto& v : mixLastBin) v = -1;

        if (dryOnly)
        {
            if (applied.linear())
            {
                // Advance the same partitioned filters even if playback started in bypass.
                const float low = readParam(pXLow, 200.f);
                linCrossover.setTarget(applied.three ? juce::jmin(low, 1000.f) : low, readParam(pXHigh, 2500.f),
                                       (Slope) applied.slopeLow, (Slope) applied.slopeHigh, applied.three);
                for (int i = 0; i < seg; ++i)
                {
                    double xs[LinearPhaseCrossover::channels] {}, bands[LinearPhaseCrossover::channels][3];
                    for (int ch = 0; ch < numChannels; ++ch)
                    {
                        const float x = view.getReadPointer(ch)[i];
                        if (std::fabs(x) < 1e9f) xs[ch] = x;
                    }
                    linCrossover.process(xs, bands);
                }
            }
            pos += seg;
            continue;
        }

        // A stateful filter after a closed envelope can return old bass under
        // the kick. Run the cut inside the gain paths, even for Linear phase.
        const float amount = scChannels > 0 ? juce::jlimit(0.f, 1.f, readParam(pSpectraAmt, 0.f)) : 0.f;
        spectralOn = scChannels > 0 && (amount > 0.0005f || spectraAmtPrev > 0.0005f);
        drawSpectral = spectralOn && recordMix && effectPanelOpen.load(std::memory_order_relaxed);
        if (spectralOn)
        {
            spectraStep = (amount - spectraAmtPrev) / (float) seg;
            spectraLength = juce::roundToInt(readParam(pSpectraLen, 150.f) * 0.001 * sr);
        }

        if (applied.multiband && applied.engine == engineDynamicEq) processMultiband<true>(view, h, scAt, scChannels, pos);
        else if (applied.multiband) processMultiband<false>(view, h, scAt, scChannels, pos, applied.linear());
        else processSingle(view, h, midi, pos, scAt, scChannels);

        if (drawSpectral) foldTrace(spectraTrace, seg, spectraShown, nullptr, spectraLastBin, applied.multiband, applied.three);
        if (amount <= 0.0005f && (spectralOn || spectraAmtPrev > 0.f)) spectra.reset();
        spectraAmtPrev = amount;

        if (g0 != 1.f || g1 != 1.f)
            for (int ch = 0; ch < numChannels; ++ch) view.applyGainRamp(ch, 0, seg, g0, g1);

        // Ring mod: the sound is multiplied by (1 - amount x the kick), sample by sample. Off (0) it costs nothing.
        {
            const float ringAmt = juce::jlimit(0.f, 1.f, readParam(pRingAmt, 0.f));
            if (scChannels > 0 && (ringAmt > 0.0005f || ringAmtPrev > 0.0005f))
            {
                const float smooth = juce::jlimit(0.f, 1.f, readParam(pRingSmooth, 0.5f));
                const float coefUp = smooth <= 0.001f ? 1.f : 1.f - std::exp(-1.f / (smooth * 0.002f * (float) sr));
                const float coefDown = smooth <= 0.001f ? 1.f : 1.f - std::exp(-1.f / (smooth * 0.04f * (float) sr));
                const float step = (ringAmt - ringAmtPrev) / (float) seg;
                float a = ringAmtPrev;
                // Sensitivity scales the kick before it is compared with full scale (50 %: as it is, 0 / 100 %: an eighth / eight times)
                const float sens = std::pow(2.f, (juce::jlimit(0.f, 1.f, readParam(pRingSens, 0.5f)) - 0.5f) * 6.f);
                // Length: full for the first half, a raised-cosine fade over the second, nothing after (the top of the range: no limit)
                const float lengthMs = readParam(pRingLen, 500.f);
                const bool limited = lengthMs < 499.5f;
                const int length = juce::roundToInt(lengthMs * 0.001f * (float) sr), half = juce::jmax(1, length / 2);
                const bool show = recordMix && effectPanelOpen.load(std::memory_order_relaxed);
                for (int i = 0; i < seg; ++i)
                {
                    a += step;
                    float k = 0.f;
                    for (int c = 0; c < scChannels; ++c) k += scAt[c][i];
                    const float level = juce::jmin(1.f, std::fabs(k / (float) scChannels) * (1.f + 3.f * a) * sens);   // at 100 % amount and 50 % sensitivity, a quarter of full scale cancels the sound
                    if (ringDet.process((double) (k / (float) scChannels))) ringAge = 0;
                    else if (ringAge < (1 << 30)) ++ringAge;
                    const float window = ! limited || ringAge < half ? 1.f : ringAge >= length ? 0.f
                                       : 0.5f * (1.f + std::cos(juce::MathConstants<float>::pi * (float) (ringAge - half) / (float) half));
                    ringEnv += (level > ringEnv ? coefUp : coefDown) * (level - ringEnv);
                    const float g = 1.f - a * ringEnv * window;
                    for (int ch = 0; ch < numChannels; ++ch) view.getWritePointer(ch)[i] *= g;
                    if (show) ringTrace[(size_t) i] = g;
                }
                if (show) foldTrace(ringTrace, seg, ringLow, &ringHigh, ringLastBin, applied.multiband, applied.three);
                ringAmtPrev = ringAmt;
            }
            else { ringEnv = 0.f; ringDet.reset(); ringAge = 1 << 30; ringAmtPrev = scChannels > 0 ? ringAmt : 0.f; }
        }

        // OUT trim, ahead of the clipper so the clipper's 0 dB ceiling still holds
        if (outGain.isSmoothing() || outGain.getTargetValue() != 1.f) outGain.applyGain(view, seg);

        // Optional output clipper (multiband only: re-summing the bands can push the peaks past the input's)
        if (clipMode != 0 && applied.multiband)
            for (int ch = 0; ch < numChannels; ++ch)
            {
                float* d = view.getWritePointer(ch);
                if (clipMode == 2)
                    for (int i = 0; i < seg; ++i) d[i] = juce::jlimit(-1.f, 1.f, d[i]);
                else   // soft: linear up to 0.8, then a tanh shoulder that approaches 1.0 smoothly
                    for (int i = 0; i < seg; ++i)
                    {
                        const float a = std::abs(d[i]);
                        if (a > 0.8f) d[i] = std::copysign(0.8f + 0.2f * std::tanh((a - 0.8f) * 5.f), d[i]);
                    }
            }

        if (recordMix) foldCombined(view, scAt, scChannels, applied.multiband, applied.three);

        if (fadeOutLeft > 0)
        {
            fadeOutLeft -= seg;
            if (fadeOutLeft == 0) // silent now: switch paths
            {
                switchStructure(live);
                fadeInLeft = fadeN;
            }
        }
        else if (fadeInLeft > 0)
            fadeInLeft -= seg;

        pos += seg;
    }

    if (watching)
    {
        float pk = 0.f;
        for (int ch = 0; ch < numChannels; ++ch) pk = juce::jmax(pk, mainBuf.getMagnitude(ch, 0, numSamples));
        meterUpdate(meterOut, pk);
        if (pk > overLevel) oversOut.fetch_add(1, std::memory_order_relaxed);
        if (specStart >= 0) // the same stretch of samples, after the plugin (for the before / after spectrum)
            for (int i = 0; i < numSamples; ++i)
            {
                float m = 0.f;
                for (int ch = 0; ch < numChannels; ++ch) m += mainBuf.getReadPointer(ch)[i];
                specFifoOut[(size_t) ((specStart + i) % specSize)].store(m / (float) numChannels, std::memory_order_relaxed);
            }
    }

    streamPos += numSamples;
    if (dryOnly) return;
    uiPhaseTimeMs.store(juce::Time::getMillisecondCounterHiRes(), std::memory_order_relaxed);
    scopeFrozen.store(scopeHold, std::memory_order_release);
    blockCounter.fetch_add(1, std::memory_order_relaxed);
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
            if (isNew) { low.store(both, std::memory_order_relaxed); high.store(both, std::memory_order_relaxed); continue; }
            if (both < low.load(std::memory_order_relaxed)) low.store(both, std::memory_order_relaxed);
            if (both > high.load(std::memory_order_relaxed)) high.store(both, std::memory_order_relaxed);
        }
        mixLastBin[slot] = last;
        mixCount[slot] = count;
    }
}

// ---------------------------------------------------------------------------------------------
// Single band: one curve, one LFO, volume only.
// ---------------------------------------------------------------------------------------------
void FreeLfoProcessor::processSingle(juce::AudioBuffer<float>& mainBuf, const HostInfo& h, const juce::MidiBuffer& midi, int midiOffset,
                                     const float* const* scData, int scChannels)
{
    const int numSamples = mainBuf.getNumSamples();
    const int numChannels = mainBuf.getNumChannels();
    if (numSamples == 0) return;
    const double sr = getSampleRate();
    const double bpm = h.bpm, ppq = h.ppq;

    const bool syncMode = pMode->load() < 0.5f;
    const double beats = divisionBeats[(size_t) juce::jlimit(0, numDivisions - 1, (int) readParam(pDivision, 5.f))]
                         * rateModifier(pDotted->load() > 0.5f, pTriplet->load() > 0.5f);
    const double offset = readParam(pOffset, 0.f);
    const float depth = readParam(pDepth, 1.f);
    const double hz = readParam(pHz, 2.f);

    const float smoothMs = readParam(pSmooth, 0.f);
    const float coef = smoothMs < 0.01f ? 0.f : std::exp(-1.f / (smoothMs * 0.001f * (float) sr));

    // Hz-mode retrigger: every note-on restarts the cycle at its own sample, however many fall in one block (so the
    // result doesn't depend on the block size). retrigAt is the next one in this piece of the block, -1 = no more.
    // The raw bytes are read because getMessage() would allocate for long messages (SysEx) on the audio thread.
    auto nextEvent = midi.findNextSamplePosition(midiOffset);
    auto nextNoteOn = [&](int after) {
        for (; nextEvent != midi.cend(); ++nextEvent)
        {
            const auto m = *nextEvent;
            const int rel = m.samplePosition - midiOffset;
            if (rel >= numSamples) break;
            if (rel > after && m.numBytes >= 3 && (m.data[0] & 0xf0) == 0x90 && m.data[2] > 0) return rel; // velocity 0 = note off
        }
        return -1;
    };
    const bool trigOn = trigBegin(scChannels);   // a kick in the sidechain or a MIDI note starts the curve (then MIDI retrigger stands aside)
    int noteCursor = 0;
    int noteHitAt = trigOn ? noteOnFrom(noteCursor, midiOffset, midiOffset + numSamples) : -1;   // absolute position in the block
    int retrigAt = (pRetrigger->load() > 0.5f && !syncMode && !trigOn) ? nextNoteOn(-1) : -1;
    int lastRetrig = -1;

    cycleSeconds.store(syncMode ? beats * 60.0 / juce::jmax(1.0, bpm) : 1.0 / juce::jmax(0.001, hz), std::memory_order_relaxed);
    if (slots[0].pin >= 0) slots[0].follow(kickPosition(0));
    const double trigEnd = slots[0].audioEndX;
    const double freeInc = (syncMode ? (bpm / 60.0) / beats : hz) / sr;
    const bool useHost = syncMode && h.playing && h.havePpq && !trigOn;
    const double ppqPerSample = bpm / 60.0 / sr;
    const int trigFastLen = (int) (0.005 * sr);                       // after a hit the duck is quick (0.3 ms, for 5 ms: 140 dB), whatever Smooth says
    const float trigFastCoef = std::exp(-1.f / (0.0003f * (float) sr));

    // Declick: something that makes the LFO value jump (new rate, mode, offset, depth, the transport moving, a
    // retrigger) smooths the gain for a few ms, even with Smooth at 0
    const float declickCoef = std::exp(-1.f / (0.003f * (float) sr));
    const int declickLen = (int) (0.016 * sr);
    LaneSig cur;
    cur.division = readParam(pDivision, 5.f); cur.depth = depth; cur.offset = (float) offset;
    cur.dotted = pDotted->load() > 0.5f; cur.triplet = pTriplet->load() > 0.5f; cur.sync = syncMode; cur.useHost = useHost; cur.trig = trigOn;
    const bool snapToCurve = useHost && playJustStarted;
    if (useHost) playJustStarted = false;
    const bool relocated = useHost && expectedPpqValid && std::fabs(ppq - expectedPpq) > 5e-4;
    if (!singleSigValid) singleSigValid = true;
    else if (!(cur == singleSig) || relocated) singleDeclick = declickLen;
    singleSig = cur;
    int declickLeft = singleDeclick;

    // Phase is carried as one running value and wrapped by subtraction, instead of being
    // rebuilt (division + floor) for every sample.
    auto fract = [](double v) { return v - std::floor(v); };
    double p = useHost ? fract(ppq / beats + offset) : fract(freePhase + offset);
    const double inc = useHost ? ppqPerSample / beats : freeInc;
    const bool analyse = ! scopeHold && editorOpen.load(std::memory_order_relaxed); // waveform display only matters while the UI is open
    if (scopeHold)
    {
        checkHeldSidechain(0, cycleSeconds.load(std::memory_order_relaxed), (float) offset);
        lastWaveBin = -1; endLo = 1e9f; endHi = -1e9f; // playback picks up elsewhere: that jump isn't the end of a cycle
    }

    constexpr int chunk = 1024; // stack scratch, so no allocation on the audio thread
    float gain[chunk];
    int bins[chunk];

    for (int start = 0; start < numSamples; start += chunk)
    {
        const int n = juce::jmin(chunk, numSamples - start);

        // pass 1: the gain curve for this chunk
        for (int i = 0; i < n; ++i)
        {
            if (start + i == retrigAt) // a MIDI restart glides in from its own sample
            {
                p = fract(offset); declickLeft = declickLen;
                lastRetrig = retrigAt; retrigAt = nextNoteOn(retrigAt);
            }

            // Sidechain trigger: the curve runs once from the kick, then rests at full level until the next one
            bool resting = false;
            if (trigOn)
            {
                bool hit = trigUsesSc && trigSample(trigSrc, scChannels, start + i);
                if (noteHitAt >= 0 && noteHitAt - midiOffset == start + i)
                {
                    if (! hit) trigBackdate = (int) (0.0003 * sr);   // a note has no attack to date: just the quick duck's lag
                    hit = true;
                    trigHits.fetch_add(1, std::memory_order_relaxed);
                    ++noteCursor;
                    noteHitAt = noteOnFrom(noteCursor, midiOffset, midiOffset + numSamples);
                }
                if (hit) { trigPos[0] = juce::jmin(trigEnd, (double) trigBackdate * inc); trigFast[0] = trigFastLen; }
                resting = trigPos[0] >= trigEnd;
                p = fract(offset + std::min(trigPos[0], trigEnd));
            }

            const float v = slots[0].lookup(p);
            const float target = 1.f - depth * (1.f - v);
            if (snapToCurve && start + i == 0) { smoothedGain = target; declickLeft = 0; }
            // the extra smoothing eases out over the declick period, so it never ends with a step
            float c = coef;
            if (declickLeft > 0) { c = coef + (declickCoef - coef) * ((float) declickLeft / (float) declickLen); --declickLeft; }
            if (trigFast[0] > 0) { c = juce::jmin(c, trigFastCoef); --trigFast[0]; }
            smoothedGain = smoothStep(smoothedGain, target, c); // lands exactly: gain 1 stays a perfect null
            gain[i] = smoothedGain;
            bins[i] = juce::jmin(waveBins - 1, (int) (p * waveBins));
            if (recordMix) mixBins[0][(size_t) (start + i)] = (juce::uint16) bins[i];

            if (trigOn)
            {
                if (! resting) trigPos[0] += inc;
            }
            else
            {
                p += inc;
                if (p >= 1.0) p -= std::floor(p);
            }
        }

        // pass 2 (editor open only): fold the pre-gain input onto the LFO cycle for display
        if (analyse)
        {
            for (int i = 0; i < n; ++i)
            {
                float mono = 0.f;
                for (int ch = 0; ch < numChannels; ++ch) mono += mainBuf.getReadPointer(ch)[start + i];
                if (numChannels > 0) mono /= (float) numChannels;

                float scMono = 0.f;
                for (int c = 0; c < scChannels; ++c) scMono += scData[c][start + i];
                if (scChannels > 0) scMono /= (float) scChannels;

                const int bin = bins[i];
                const bool isNew = bin != lastWaveBin;
                auto track = [bin, isNew](auto& mn, auto& mx, float v) {
                    auto& lo = mn[(size_t) bin];
                    auto& hi = mx[(size_t) bin];
                    if (isNew) { lo.store(v, std::memory_order_relaxed); hi.store(v, std::memory_order_relaxed); return; }
                    if (v < lo.load(std::memory_order_relaxed)) lo.store(v, std::memory_order_relaxed);
                    if (v > hi.load(std::memory_order_relaxed)) hi.store(v, std::memory_order_relaxed);
                };
                // output = input x gain. At the wrap: the level at the last point of the cycle, and the range over the end zone
                const float outNow = mono * gain[i];
                if (isNew && lastWaveBin >= 0 && bin < lastWaveBin)
                {
                    pushWrap(0, lastOut, endLo > endHi ? lastOut : endLo, endLo > endHi ? lastOut : endHi);
                    endLo = 1e9f; endHi = -1e9f;
                }
                if (bin >= (int) ((1.f - wrapWindow) * waveBins)) { endLo = juce::jmin(endLo, outNow); endHi = juce::jmax(endHi, outNow); }
                lastOut = outNow;
                if (scChannels > 0 && isNew)
                    noteSidechainSlice(0, cycleSeconds.load(std::memory_order_relaxed), (float) offset, (size_t) bin,
                                       waveMin[(size_t) bin].load(std::memory_order_relaxed), waveMax[(size_t) bin].load(std::memory_order_relaxed));
                track(waveMin, waveMax, mono);
                if (scChannels > 0) noteHeadroom((size_t) bin, isNew, mono * outGain.getTargetValue(), scMono);
                if (scChannels > 0) track(scMin, scMax, scMono);

                // Rough pitch for the rainbow: zero crossings per sample (with hysteresis against noise), averaged over ~25 ms.
                // A sine of f Hz crosses zero 2f/sr times per sample.
                {
                    const int st = mono > 0.004f ? 1 : mono < -0.004f ? -1 : zcState;
                    const float crossed = (st != zcState && zcState != 0) ? 1.f : 0.f;
                    zcState = st;
                    zcrSmooth += zcrCoef * (crossed - zcrSmooth);
                    zcEnv = juce::jmax(std::abs(mono), zcEnv * 0.9995f);
                    // bass and highs at once (energy under 150 Hz vs. above 1.5 kHz): the scope blends that toward pink / purple
                    lp150 += c150 * (mono - lp150);
                    lp1500 += c1500 * (mono - lp1500);
                    eLow += eCoef * (std::abs(lp150) - eLow);
                    eHigh += eCoef * (std::abs(mono - lp1500) - eHigh);
                    if (isNew && zcEnv > 0.01f)   // the colour only needs updating when the position enters a new bin
                    {
                        const float mixNow = juce::jlimit(0.f, 1.f, 2.f * juce::jmin(eLow, eHigh) / (eLow + eHigh + 1e-6f));
                        auto& mixA = waveMix[(size_t) bin];
                        mixA.store(mixA.load(std::memory_order_relaxed) * 0.5f + mixNow * 0.5f, std::memory_order_relaxed);
                        const float hz = juce::jlimit(40.f, 16000.f, zcrSmooth * 0.5f * (float) sr);
                        const float t = std::log(hz * (1.f / 40.f)) * (1.f / 5.9914645f);   // ln(16000 / 40)
                        auto& hue = waveHue[(size_t) bin];
                        const float old = hue.load(std::memory_order_relaxed);
                        hue.store(old < 0.f ? t : old + (t - old) * 0.5f, std::memory_order_relaxed);
                    }
                }
                lastWaveBin = bin;
            }
        }

        if (spectralOn)
            for (int i = start; i < start + n; ++i)
            {
                spectralSample(scData, scChannels, i);
                for (int ch = 0; ch < numChannels; ++ch)
                {
                    float& x = mainBuf.getWritePointer(ch)[i];
                    x = (float) spectra.process(ch, x);
                }
            }

        // pass 3: apply the gain, vectorised, per channel
        for (int ch = 0; ch < numChannels; ++ch)
            juce::FloatVectorOperations::multiply(mainBuf.getWritePointer(ch) + start, gain, n);
    }
    singleDeclick = declickLeft;
    if (trigUsesSc) trigLevel.store((float) trigDet.level(), std::memory_order_relaxed);
    uiResting[0].store(trigOn && trigPos[0] >= trigEnd, std::memory_order_relaxed);

    // free-running phase (fallback when the host isn't playing, and the Hz-mode oscillator)
    {
        const int from = lastRetrig >= 0 ? lastRetrig : 0;
        double fp = lastRetrig >= 0 ? 0.0 : freePhase;
        fp += (numSamples - from) * freeInc;
        freePhase = fract(fp);
    }
    expectedPpqValid = useHost;
    expectedPpq = ppq + numSamples * ppqPerSample;

    if (! scopeHold) uiPhase.store((float) p, std::memory_order_relaxed);
}

// ---------------------------------------------------------------------------------------------
// Multiband: split the signal into low / mid / high (or low / high), give every band its own
// curve and its own LFO rate, then add the bands back together.
// ---------------------------------------------------------------------------------------------
template <bool useDynamicEq>
void FreeLfoProcessor::processMultiband(juce::AudioBuffer<float>& buf, const HostInfo& h, const float* const* scData, int scChannels, int midiOffset, bool linear)
{
    const int n = buf.getNumSamples();
    if (n == 0) return;
    const int numCh = juce::jmin(2, buf.getNumChannels());
    const double sr = getSampleRate();
    const bool three = applied.three;
    const bool link = pLink->load() > 0.5f;
    const int rateSource = three ? 1 : 0; // when linked, every band follows this band's rate settings
    const bool linkDepth = pLinkDepth->load() > 0.5f, linkSmooth = pLinkSmooth->load() > 0.5f, linkOffset = pLinkOffset->load() > 0.5f;
    const bool soloOn[3] = { pSoloBand[0]->load() > 0.5f, three && pSoloBand[1]->load() > 0.5f, pSoloBand[2]->load() > 0.5f };
    const bool anySolo = soloOn[0] || soloOn[1] || soloOn[2]; // soloed bands play, the others are muted
    const bool analyse = ! scopeHold && editorOpen.load(std::memory_order_relaxed);
    // Linear phase: what leaves the plugin now went in latency() samples ago, and the DAW lines it up with the song
    // that much later. So the LFO reads the curve where that sound sits in the song: latency() samples earlier.
    const double bpm = h.bpm, ppq = h.ppq - (linear ? (double) linCrossover.latency() * bpm / 60.0 / sr : 0.0);

    // Crossover: the structure is fixed (see processBlock); the split frequencies glide toward the knobs
    // (about 20 ms, in the log domain) so a jump of a knob never turns into a burst
    const bool scOn = analyse && scChannels > 0;   // the kick (sidechain) is split like the audio, for the overlap display
    if constexpr (! useDynamicEq)
    {
        crossover.setSlopes((Slope) applied.slopeLow, (Slope) applied.slopeHigh);
    }
    const double targetLow = three ? juce::jmin(1000.0, (double) readParam(pXLow, 200.f)) : (double) readParam(pXLow, 200.f), // 3 bands: low split tops out at 1 kHz
                 targetHigh = readParam(pXHigh, 2500.f);
    if (fcLowS < 0.0) { fcLowS = targetLow; fcHighS = targetHigh; }
    auto tune = [&]() {
        if constexpr (useDynamicEq)
        {
            dynEq.setFrequencies(fcLowS, fcHighS, sr);
        }
        else
        {
            if (linear) linCrossover.setTarget(fcLowS, fcHighS, (Slope) applied.slopeLow, (Slope) applied.slopeHigh, three);
            else crossover.setFrequencies(fcLowS, fcHighS);
        }
    };
    tune();
    constexpr int glideStep = 32; // while a knob is moving, the filters are retuned every 32 samples
    const double glideA = 1.0 - std::exp(-(double) glideStep / (0.030 * sr));
    auto glide = [&]() {
        if (fcLowS == targetLow && fcHighS == targetHigh) return;
        fcLowS = std::exp(std::log(fcLowS) + (std::log(targetLow) - std::log(fcLowS)) * glideA);
        fcHighS = std::exp(std::log(fcHighS) + (std::log(targetHigh) - std::log(fcHighS)) * glideA);
        if (std::fabs(fcLowS / targetLow - 1.0) < 1e-4) fcLowS = targetLow;
        if (std::fabs(fcHighS / targetHigh - 1.0) < 1e-4) fcHighS = targetHigh;
        tune();
    };

    auto fract = [](double v) { return v - std::floor(v); };
    const double ppqPerSample = bpm / 60.0 / sr;
    const float declickCoef = std::exp(-1.f / (0.003f * (float) sr));
    const int declickLen = (int) (0.016 * sr);
    const bool anyHost = h.playing && h.havePpq;
    const bool trigOn = trigBegin(scChannels);   // a kick in the sidechain or a MIDI note starts every band's curve (see processSingle)
    int noteCursor = 0;
    int noteHitAt = trigOn ? noteOnFrom(noteCursor, midiOffset, midiOffset + n) : -1;
    const int trigFastLen = (int) (0.005 * sr);
    const float trigFastCoef = std::exp(-1.f / (0.0003f * (float) sr));
    double trigEnd[3];
    const bool relocated = anyHost && expectedPpqValid && std::fabs(ppq - expectedPpq) > 5e-4;
    const bool snapToCurve = anyHost && playJustStarted;
    if (anyHost) playJustStarted = false;

    struct Lane { double p, inc, freeInc, off; float depth, coef; bool active; int declick; bool snap; };
    Lane lane[3];
    for (int b = 0; b < 3; ++b)
    {
        const auto& rate = band[link ? rateSource : b];
        const bool syncMode = rate.mode->load() < 0.5f;
        const double beats = divisionBeats[(size_t) juce::jlimit(0, numDivisions - 1, (int) readParam(rate.division, 5.f))]
                             * rateModifier(rate.dotted->load() > 0.5f, rate.triplet->load() > 0.5f);
        const double hz = readParam(rate.hz, 2.f);
        const bool useHost = syncMode && anyHost && ! trigOn;

        auto& L = lane[b];
        L.freeInc = (syncMode ? (bpm / 60.0) / beats : hz) / sr;
        L.inc = useHost ? ppqPerSample / beats : L.freeInc;
        const double off = readParam(band[linkOffset ? rateSource : b].offset, 0.f);   // each band has its own phase offset (unless linked)
        L.off = off;
        L.p = fract((useHost ? ppq / beats : bandFreePhase[b]) + off);
        L.depth = readParam(band[linkDepth ? rateSource : b].depth, 1.f);
        const float ms = readParam(band[linkSmooth ? rateSource : b].smooth, 0.f);
        L.coef = ms < 0.01f ? 0.f : std::exp(-1.f / (ms * 0.001f * (float) sr));
        L.active = three || b != 1;
        L.declick = laneDeclick[b];
        L.snap = snapToCurve && syncMode && ! trigOn;
        bandCycleSeconds[(size_t) b].store(syncMode ? beats * 60.0 / juce::jmax(1.0, bpm) : 1.0 / juce::jmax(0.001, hz),
                                           std::memory_order_relaxed);

        if (slots[b + 1].pin >= 0) slots[b + 1].follow(kickPosition(b + 1));
        trigEnd[b] = slots[b + 1].audioEndX;
        LaneSig cur;
        cur.division = readParam(rate.division, 5.f); cur.depth = L.depth; cur.offset = (float) off;
        cur.dotted = rate.dotted->load() > 0.5f; cur.triplet = rate.triplet->load() > 0.5f;
        cur.sync = syncMode; cur.useHost = useHost; cur.link = link; cur.three = three; cur.trig = trigOn;
        if (!laneSigValid[b]) laneSigValid[b] = true;
        else if (!(cur == laneSig[b]) || (useHost && relocated)) L.declick = declickLen;
        laneSig[b] = cur;
        if (scopeHold)
        {
            checkHeldSidechain(b + 1, bandCycleSeconds[(size_t) b].load(std::memory_order_relaxed), cur.offset);
            bandLastBin[b] = -1; bandEndLo[b] = 1e9f; bandEndHi[b] = -1e9f;
        }
    }

    float gateTarget[3];
    for (int b = 0; b < 3; ++b) gateTarget[b] = (!anySolo || soloOn[b]) ? 1.f : 0.f;
    for (int b = 0; b < 3; ++b) bandVolume[b].setTargetValue(volumeGain(readParam(pBandGain[b], 0.f)));

    float* data[2] = { buf.getWritePointer(0), numCh > 1 ? buf.getWritePointer(1) : nullptr };
    bool bad = false;

    for (int s = 0; s < n; ++s)
    {
        if (++glideProgress == glideStep) { glideProgress = 0; glide(); }
        bool hit = trigOn && trigUsesSc && trigSample(trigSrc, scChannels, s);
        if (noteHitAt >= 0 && noteHitAt - midiOffset == s)
        {
            if (! hit) trigBackdate = (int) (0.0003 * sr);
            hit = true;
            trigHits.fetch_add(1, std::memory_order_relaxed);
            ++noteCursor;
            noteHitAt = noteOnFrom(noteCursor, midiOffset, midiOffset + n);
        }
        float g[3] = { 0.f, 0.f, 0.f };
        int bin[3] = { 0, 0, 0 };
        for (int b = 0; b < 3; ++b)
        {
            auto& L = lane[b];
            if (!L.active) continue;

            bool resting = false;
            if (trigOn)
            {
                if (hit) { trigPos[b + 1] = juce::jmin(trigEnd[b], (double) trigBackdate * L.freeInc); trigFast[b + 1] = trigFastLen; }
                resting = trigPos[b + 1] >= trigEnd[b];
                L.p = fract(L.off + std::min(trigPos[b + 1], trigEnd[b]));
            }

            const float v = slots[b + 1].lookup(L.p);
            const float target = 1.f - L.depth * (1.f - v);
            if (L.snap) { bandSmoothed[b] = target; L.declick = 0; L.snap = false; }
            float c = L.coef;
            if (L.declick > 0) { c = L.coef + (declickCoef - L.coef) * ((float) L.declick / (float) declickLen); --L.declick; }
            if (trigFast[b + 1] > 0) { c = juce::jmin(c, trigFastCoef); --trigFast[b + 1]; }
            bandSmoothed[b] = smoothStep(bandSmoothed[b], target, c);

            // solo / mute changes fade over a few ms instead of cutting
            gate[b] = smoothStep(gate[b], gateTarget[b], declickCoef);
            g[b] = bandSmoothed[b] * gate[b] * bandVolume[b].getNextValue();
            bin[b] = juce::jmin(waveBins - 1, (int) (L.p * waveBins));
            if (recordMix) mixBins[(size_t) b][(size_t) s] = (juce::uint16) bin[b];

            if (trigOn)
            {
                if (! resting) trigPos[b + 1] += L.freeInc;
            }
            else
            {
                L.p += L.inc;
                if (L.p >= 1.0) L.p -= std::floor(L.p);
            }
        }

        double avg[3] = { 0.0, 0.0, 0.0 };
        [[maybe_unused]] double linBands[LinearPhaseCrossover::channels][3];
        if constexpr (! useDynamicEq)
            if (linear)
            {   // the linear-phase split takes every channel at once (mono: the second channel is silent)
                double xs[LinearPhaseCrossover::channels] = { 0.0, 0.0 };
                for (int ch = 0; ch < numCh; ++ch) { xs[ch] = data[ch][s]; if (!(std::fabs(xs[ch]) < 1e9)) xs[ch] = 0.0; }
                linCrossover.process(xs, linBands);
            }
        if (spectralOn) spectralSample(scData, scChannels, s);
        [[maybe_unused]] DynamicEq::Mix eqMix {};
        if constexpr (useDynamicEq) eqMix = DynamicEq::mix(three, g[0], g[1], g[2]);
        for (int ch = 0; ch < numCh; ++ch)
        {
            double x = data[ch][s];
            if (!(std::fabs(x) < 1e9)) x = 0.0; // NaN / Inf / absurd input must never get into the filters
            double bands[3];
            float o;
            if constexpr (useDynamicEq)
                o = (float) dynEq.process(ch, spectralOn ? spectra.process(ch, x) : x, three, eqMix, analyse ? bands : nullptr);
            else
            {
                if (linear) std::copy(linBands[ch], linBands[ch] + 3, bands);
                else if (three) crossover.process3(ch, x, bands);
                else crossover.process2(ch, x, bands);
                if (spectralOn)
                    for (int b = 0; b < 3; ++b)
                        if (lane[b].active) bands[b] = spectra.process(2 * b + ch, bands[b]);
                o = (float) (bands[0] * g[0] + bands[1] * g[1] + bands[2] * g[2]);
            }
            if (!(std::fabs(o) < 1e6f)) { o = 0.f; bad = true; } // the filters have gone unstable: start them afresh
            data[ch][s] = o;
            if (analyse) { avg[0] += bands[0]; avg[1] += bands[1]; avg[2] += bands[2]; }
        }

        float wholeKick = 0.f;
        if (scOn)
        {
            double x = 0.0;
            for (int c = 0; c < scChannels; ++c) x += scData[c][s];
            x /= (double) scChannels;
            if (!(std::fabs(x) < 1e9)) x = 0.0;
            wholeKick = (float) x;
            kickRing[(size_t) (kickPos & (kickRingSize - 1))].store(wholeKick, std::memory_order_relaxed);
            ++kickPos;
        }

        if (analyse)
            for (int b = 0; b < 3; ++b)
            {
                if (!lane[b].active) continue;
                const float v = (float) (avg[b] / numCh);
                const bool isNew = bin[b] != bandLastBin[b];
                const float outNow = v * g[b];
                if (isNew && bandLastBin[b] >= 0 && bin[b] < bandLastBin[b])
                {
                    pushWrap(b + 1, bandLastOut[b], bandEndLo[b] > bandEndHi[b] ? bandLastOut[b] : bandEndLo[b],
                             bandEndLo[b] > bandEndHi[b] ? bandLastOut[b] : bandEndHi[b]);
                    bandEndLo[b] = 1e9f; bandEndHi[b] = -1e9f;
                }
                if (bin[b] >= (int) ((1.f - wrapWindow) * waveBins)) { bandEndLo[b] = juce::jmin(bandEndLo[b], outNow); bandEndHi[b] = juce::jmax(bandEndHi[b], outNow); }
                bandLastOut[b] = outNow;
                if (scOn)
                {
                    if (isNew) noteSidechainSlice(b + 1, bandCycleSeconds[(size_t) b].load(std::memory_order_relaxed), laneSig[b].offset, (size_t) bin[b],
                                                  bwMin[(size_t) b][(size_t) bin[b]].load(std::memory_order_relaxed), bwMax[(size_t) b][(size_t) bin[b]].load(std::memory_order_relaxed));
                    auto record = [isNew, at = (size_t) bin[b]](auto& mn, auto& mx, float value) {
                        auto& low = mn[at];
                        auto& high = mx[at];
                        if (isNew) { low.store(value, std::memory_order_relaxed); high.store(value, std::memory_order_relaxed); return; }
                        if (value < low.load(std::memory_order_relaxed)) low.store(value, std::memory_order_relaxed);
                        if (value > high.load(std::memory_order_relaxed)) high.store(value, std::memory_order_relaxed);
                    };
                    if (isNew) kickFrom[(size_t) b][(size_t) bin[b]].store(kickPos - 1, std::memory_order_relaxed);
                    kickTo[(size_t) b][(size_t) bin[b]].store(kickPos, std::memory_order_relaxed);
                    record(fullScMin[(size_t) b], fullScMax[(size_t) b], wholeKick);
                }
                auto& lo = bwMin[(size_t) b][(size_t) bin[b]];
                auto& hi = bwMax[(size_t) b][(size_t) bin[b]];
                if (isNew) { lo.store(v, std::memory_order_relaxed); hi.store(v, std::memory_order_relaxed); }
                else
                {
                    if (v < lo.load(std::memory_order_relaxed)) lo.store(v, std::memory_order_relaxed);
                    if (v > hi.load(std::memory_order_relaxed)) hi.store(v, std::memory_order_relaxed);
                }
                bandLastBin[b] = bin[b];
            }
    }
    kickWritten.store(kickPos, std::memory_order_release);
    if (bad) { crossover.reset(); dynEq.reset(); linCrossover.reset(); }
    if (trigUsesSc) trigLevel.store((float) trigDet.level(), std::memory_order_relaxed);
    for (int b = 0; b < 3; ++b) uiResting[b + 1].store(trigOn && trigPos[b + 1] >= trigEnd[b], std::memory_order_relaxed);

    for (int b = 0; b < 3; ++b)
    {
        laneDeclick[b] = lane[b].declick;
        bandFreePhase[b] = fract(bandFreePhase[b] + n * lane[b].freeInc);
        if (! scopeHold) bandPhase[(size_t) b].store((float) lane[b].p, std::memory_order_relaxed);
    }
    expectedPpqValid = anyHost;
    expectedPpq = ppq + n * ppqPerSample;
}

void FreeLfoProcessor::getStateInformation(juce::MemoryBlock& dest)
{
    auto state = apvts.copyState();
    state.setProperty("envelope", juce::String(getEnvelope().serialize()), nullptr);
    state.setProperty("envLow", juce::String(getEnvelope(1).serialize()), nullptr);
    state.setProperty("envMid", juce::String(getEnvelope(2).serialize()), nullptr);
    state.setProperty("envHigh", juce::String(getEnvelope(3).serialize()), nullptr);
    state.setProperty("endZone", showEndZone.load(), nullptr);
    state.setProperty("bandKick", ! showFullKick.load(), nullptr);
    state.setProperty("hideKick", hideKick.load(), nullptr);
    state.setProperty("hidePlayhead", hidePlayhead.load(), nullptr);
    state.setProperty("combined", showCombined.load(), nullptr);
    state.setProperty("cancelMarks", showCancel.load(), nullptr);
    if (auto xml = state.createXml())
        copyXmlToBinary(*xml, dest);
}

// JUCE (8.0.6) can read past the end of damaged project text, so only complete text, laid out like our own saved
// projects, ever reaches its XML reader (see SavedText.h). The bytes are as AudioProcessor::copyXmlToBinary writes them:
// a marker, the text's length, the text.
static bool looksLikeSavedProject(const void* data, int size)
{
    if (data == nullptr || size <= 8) return false;
    const auto* bytes = static_cast<const char*>(data);
    const int length = (int) juce::ByteOrder::littleEndianInt(bytes + 4);
    return length > 0 && savedtext::isSavedProject(bytes + 8, (size_t) juce::jmin(size - 8, length));
}

void FreeLfoProcessor::setStateInformation(const void* data, int size)
{
    if (! looksLikeSavedProject(data, size)) return; // damaged: keep the current settings

    if (auto xml = getXmlFromBinary(data, size))
    {
        auto state = juce::ValueTree::fromXml(*xml);
        if (state.isValid())
        {
            // settings added after a project was saved are missing from it: they mean their default, not "leave as it is"
            juce::StringArray missing;
            for (const char* id : { "gainL", "gainM", "gainH", "polarity", "alignMs", "ringAmt", "ringSmooth", "ringLen", "ringSens", "adaptive", "spectraAmt", "spectraLen", "trigFull", "midiTrig" })
                if (! state.getChildWithProperty("id", id).isValid()) missing.add(id);
            apvts.replaceState(state);
            for (const auto& id : missing)
                if (auto* prm = apvts.getParameter(id))
                    prm->setValueNotifyingHost(prm->getDefaultValue());
            for (auto* prm : getParameters()) // a damaged project must not leave "not a number" settings behind
                if (auto* ranged = dynamic_cast<juce::RangedAudioParameter*>(prm))
                    if (! std::isfinite(apvts.getRawParameterValue(ranged->paramID)->load()))
                        ranged->setValueNotifyingHost(ranged->getDefaultValue());
            showEndZone.store(state.hasProperty("endZone") && (bool) state["endZone"]);
            showFullKick.store(! (state.hasProperty("bandKick") && (bool) state["bandKick"]));
            hideKick.store(state.hasProperty("hideKick") && (bool) state["hideKick"]);
            hidePlayhead.store(state.hasProperty("hidePlayhead") && (bool) state["hidePlayhead"]);
            showCombined.store(state.hasProperty("combined") && (bool) state["combined"]);
            showCancel.store(state.hasProperty("cancelMarks") && (bool) state["cancelMarks"]);
            if (state.hasProperty("envelope"))
                setEnvelope(Envelope::deserialize(state["envelope"].toString().toStdString()));
            const char* keys[3] = { "envLow", "envMid", "envHigh" };
            for (int b = 0; b < 3; ++b)
                if (state.hasProperty(keys[b]))
                {
                    Envelope fallback; // for damaged data: this band's own default
                    fallback.resetToBandPump(b);
                    setEnvelope(Envelope::deserialize(state[keys[b]].toString().toStdString(), fallback), b + 1);
                }
        }
    }
}

juce::AudioProcessorEditor* FreeLfoProcessor::createEditor() { return new FreeLfoEditor(*this); }

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new FreeLfoProcessor(); }
