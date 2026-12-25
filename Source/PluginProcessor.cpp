#include "PluginProcessor.h"
#include "ProcessorDsp.h"
#include "PluginEditor.h"

FreeLfoProcessor::FreeLfoProcessor() : FreeLfoProcessor(juce::PluginHostType().isAbletonLive(), true) {}

FreeLfoProcessor::FreeLfoProcessor(bool inLive, bool talkToCompanion)
    : AudioProcessor(BusesProperties()
                         .withInput("Input", juce::AudioChannelSet::stereo(), true)
                         .withOutput("Output", juce::AudioChannelSet::stereo(), true)
                         .withInput("Sidechain", juce::AudioChannelSet::stereo(), false)),
      liveHost(inLive),
      apvts(*this, nullptr, "STATE", createLayout())
{
    auto raw = [this](const juce::String& id) { return apvts.getRawParameterValue(id); };
    pMode = raw("mode");
    pDivision = raw("division");
    pDotted = raw("dotted");
    pTriplet = raw("triplet");
    pHz = raw("hz");
    pDepth = raw("depth");
    pSmooth = raw("smooth");
    pOffset = raw("offset");
    pRetrigger = raw("retrigger");
    pTrig = raw("trigger");
    pMidiTrig = raw("midiTrig");
    pTrigThresh = raw("trigThresh");
    pTrigHold = raw("trigHold");
    pTrigPre = raw("trigPre");
    pTrigFull = raw("trigFull");
    pAlignMs = raw("alignMs");
    pRingAmt = raw("ringAmt");
    pRingSmooth = raw("ringSmooth");
    pRingLen = raw("ringLen");
    pRingSens = raw("ringSens");
    pAdaptive = raw("adaptive");
    pSpectraAmt = raw("spectraAmt");
    pSpectraLen = raw("spectraLen");

    pMb = raw("mb");
    pBypass = raw("bypass");
    pClip = raw("clip");
    pInGain = raw("inGain");
    pPolarity = raw("polarity");
    pOutGain = raw("outGain");
    pEngine = raw("mbEngine");
    bypassParam = dynamic_cast<juce::RangedAudioParameter*>(apvts.getParameter("bypass"));
    pBands = raw("mbBands");
    pXLow = raw("xLow");
    pXHigh = raw("xHigh");
    for (int b = 0; b < 3; ++b) pSoloBand[b] = raw(juce::String("solo") + bandSuffix(b));
    for (int b = 0; b < 3; ++b) pBandGain[b] = raw(juce::String("gain") + bandSuffix(b));
    pSlopeLow = raw("slopeLow");
    pSlopeHigh = raw("slopeHigh");
    pLink = raw("mbLink");
    pLinkDepth = raw("linkDepth");
    pLinkSmooth = raw("linkSmooth");
    pLinkOffset = raw("linkOffset");
    setUpLinkedNames();
    startTimerHz(10); // tells the DAW when a link (or the band count) changes what a parameter is called
    if (liveHost && talkToCompanion)
    {
        linkHub = std::make_unique<juce::SharedResourcePointer<LiveLink::Hub>>();
        (*linkHub)->add(this);
    }

    for (int b = 0; b < 3; ++b)
    {
        const juce::String sfx = bandSuffix(b);
        band[b] = { raw("mode" + sfx), raw("div" + sfx),
                    raw("hz" + sfx), raw("depth" + sfx),
                    raw("smooth" + sfx),
                    raw("dot" + sfx), raw("trip" + sfx),
                    raw("offset" + sfx) };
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
    noteOnCount = noteBlockSize = 0;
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
            noteOnCount = 0;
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

void FreeLfoProcessor::matchRateForModeSwitch(const juce::String& suffix, bool toHz)
{
    const bool band = suffix.isNotEmpty();
    const juce::String divId = band ? "div" + suffix : "division", dotId = band ? "dot" + suffix : "dotted",
                       tripId = band ? "trip" + suffix : "triplet", hzId = "hz" + suffix;
    const double bpm = hostBpm.load(std::memory_order_relaxed);
    auto set = [this](const juce::String& id, float plain) { params::set(apvts.getParameter(id), plain); };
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

// Ring mod: the sound is multiplied by (1 - amount x the kick), sample by sample. Off (0) it costs nothing.
void FreeLfoProcessor::applyRingMod(juce::AudioBuffer<float>& view, const float* const* scAt, int scChannels)
{
    const int seg = view.getNumSamples(), numChannels = view.getNumChannels();
    const double sr = getSampleRate();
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

// Optional output clipper (Multiband only: re-summing the bands can push the peaks past the input's). 1 = soft, 2 = hard.
static void clipOutput(juce::AudioBuffer<float>& buffer, int mode)
{
    const int n = buffer.getNumSamples();
    for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
    {
        float* d = buffer.getWritePointer(ch);
        if (mode == 2)
            for (int i = 0; i < n; ++i) d[i] = juce::jlimit(-1.f, 1.f, d[i]);
        else   // soft: linear up to 0.8, then a tanh shoulder that approaches 1.0 smoothly
            for (int i = 0; i < n; ++i)
            {
                const float a = std::abs(d[i]);
                if (a > 0.8f) d[i] = std::copysign(0.8f + 0.2f * std::tanh((a - 0.8f) * 5.f), d[i]);
            }
    }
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
    recordForAlign(mainBuf, scData, scChannels);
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
    if (!structureInit) { applied = live; structureInit = true; }
    // MIDI trigger: delayed like the trigger's sidechain (needs `applied`, so after the line above)
    collectNoteOns(midi, numSamples, applied.linear() ? linCrossover.latency() - preReq : applied.adapt > 0 ? applied.adapt - preReq : 0);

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

        applyRingMod(view, scAt, scChannels);

        // OUT trim, ahead of the clipper so the clipper's 0 dB ceiling still holds
        if (outGain.isSmoothing() || outGain.getTargetValue() != 1.f) outGain.applyGain(view, seg);

        if (clipMode != 0 && applied.multiband) clipOutput(view, clipMode);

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

juce::AudioProcessorEditor* FreeLfoProcessor::createEditor() { return new FreeLfoEditor(*this); }

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new FreeLfoProcessor(); }
