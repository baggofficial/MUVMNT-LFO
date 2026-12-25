// The two render paths: Full Band (one curve on the volume) and Multiband (a curve per band).
#include "PluginProcessor.h"
#include "ProcessorDsp.h"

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
    NoteCursor notes { midiOffset, midiOffset + numSamples };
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
                const bool hit = triggerHit(start + i, scChannels, notes);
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
                trackRange(waveMin[(size_t) bin], waveMax[(size_t) bin], mono, isNew);
                if (scChannels > 0) noteHeadroom((size_t) bin, isNew, mono * outGain.getTargetValue(), scMono);
                if (scChannels > 0) trackRange(scMin[(size_t) bin], scMax[(size_t) bin], scMono, isNew);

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
    NoteCursor notes { midiOffset, midiOffset + n };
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
        const bool hit = trigOn && triggerHit(s, scChannels, notes);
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
                    if (isNew) kickFrom[(size_t) b][(size_t) bin[b]].store(kickPos - 1, std::memory_order_relaxed);
                    kickTo[(size_t) b][(size_t) bin[b]].store(kickPos, std::memory_order_relaxed);
                    trackRange(fullScMin[(size_t) b][(size_t) bin[b]], fullScMax[(size_t) b][(size_t) bin[b]], wholeKick, isNew);
                }
                trackRange(bwMin[(size_t) b][(size_t) bin[b]], bwMax[(size_t) b][(size_t) bin[b]], v, isNew);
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

template void FreeLfoProcessor::processMultiband<true>(juce::AudioBuffer<float>&, const HostInfo&, const float* const*, int, int, bool);
template void FreeLfoProcessor::processMultiband<false>(juce::AudioBuffer<float>&, const HostInfo&, const float* const*, int, int, bool);
