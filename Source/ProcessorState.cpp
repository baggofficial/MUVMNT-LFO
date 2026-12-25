// The curves: editing, undo, "Curve from kick", and saving / loading the project.
#include "PluginProcessor.h"
#include "ProcessorDsp.h"
#include "SavedText.h"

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
    s.bezier = isOn("bezier");
    s.preMs = value("trigPre");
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
        if ((prm->getValue() > 0.5f) != on) params::toggle(prm);
}

void FreeLfoProcessor::applyUndoState(const UndoState& s)
{
    if (s.bands >= 0) setSwitch(apvts, "mbBands", s.bands == 1);
    restoringUndo = true; // setting the Bezier switch must not convert the curves a second time
    setSwitch(apvts, "bezier", s.bezier);
    for (int i = 0; i < numSlots; ++i) setEnvelope(s.env[(size_t) i], i);
    restoringUndo = false;
    if (s.preMs >= 0.f) params::set(apvts.getParameter("trigPre"), s.preMs);
}

void FreeLfoProcessor::applyCurve(Envelope e, int slot)
{
    if (isOn("bezier")) e.convertToBezier(); else e = e.simplifiedCopy();
    pushUndo(captureUndoState());
    setEnvelope(e, slot);
}

void FreeLfoProcessor::applyBandCurves(const std::array<Envelope, 3>& curves, bool threeBands)
{
    auto before = captureUndoState();
    before.bands = isOn("mbBands") ? 1 : 0;
    pushUndo(std::move(before));
    const bool bezier = isOn("bezier");
    for (int b = 0; b < 3; ++b)
    {
        if (b == 1 && !threeBands) continue;
        Envelope e = curves[(size_t) b];
        if (bezier) e.convertToBezier(); else e = e.simplifiedCopy();
        setEnvelope(e, b + 1);
    }
    setSwitch(apvts, "mbBands", threeBands);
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
        const bool three = isOn("mbBands");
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
    if (s.bands >= 0) current.bands = isOn("mbBands") ? 1 : 0;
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
    if (s.bands >= 0) current.bands = isOn("mbBands") ? 1 : 0;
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
            juce::Array<juce::RangedAudioParameter*> missing;
            for (auto* prm : getParameters())
                if (auto* ranged = dynamic_cast<juce::RangedAudioParameter*>(prm))
                    if (! state.getChildWithProperty("id", ranged->paramID).isValid()) missing.add(ranged);
            apvts.replaceState(state);
            for (auto* prm : missing)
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
