#pragma once
#include <juce_audio_utils/juce_audio_utils.h>
#include "PluginProcessor.h"
#include "PaperLookAndFeel.h"

// The sidechain trigger's controls: a key among the curve tools that opens a small panel (on / off, a level meter with the
// threshold on it, the hold-off, and a lamp that flashes on every hit).

// A flat key with a lamp and a word. In the tools bar it opens the panel (the lamp shows whether the trigger is on); in the
// panel it is the on / off switch.
class TriggerKey : public juce::Button
{
public:
    TriggerKey(const juce::String& label, float verticalInset, bool chevron)
        : juce::Button("trigger"), text(label), inset(verticalInset), showChevron(chevron)
    {
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
    }

    void setLit(bool on) { if (on != lit) { lit = on; repaint(); } }
    // called every animation step: the lamp glows for a moment after every hit
    void animate(const FreeLfoProcessor& proc)
    {
        const auto hits = proc.trigHits.load(std::memory_order_relaxed);
        if (hits != seenHits) { seenHits = hits; flash = 1.f; repaint(); return; }
        if (flash > 0.f) { flash = flash > 0.06f ? flash - 0.06f : 0.f; repaint(); }
    }

    void paintButton(juce::Graphics& g, bool over, bool down) override
    {
        auto b = getLocalBounds().toFloat().reduced(0.5f, inset);
        panelparts::drawKey(g, b, over, down);
        auto row = b.withTrimmedLeft(9.f);
        const auto lamp = row.removeFromLeft(9.f).withSizeKeepingCentre(9.f, 9.f);
        if (flash > 0.f) { g.setColour(theme::lit.withAlpha(0.4f * flash)); g.fillRect(lamp.expanded(3.f)); }
        panelparts::drawLamp(g, lamp, lit, theme::lit);
        row.removeFromLeft(7.f);
        g.setFont(fonts::cond(14.f));
        g.setColour(theme::text);
        g.drawText(text, row.withTrimmedRight(showChevron ? 16.f : 4.f), juce::Justification::centredLeft, false);
        if (showChevron)
        {
            juce::Path chev;
            const auto c = juce::Point<float>(b.getRight() - 12.f, b.getCentreY());
            chev.startNewSubPath(c.x - 3.5f, c.y - 1.6f);
            chev.lineTo(c.x, c.y + 1.8f);
            chev.lineTo(c.x + 3.5f, c.y - 1.6f);
            g.setColour(theme::sub);
            g.strokePath(chev, juce::PathStrokeType(1.4f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        }
    }

private:
    juce::String text;
    float inset;
    bool showChevron, lit = false;
    float flash = 0.f;
    unsigned seenHits = 0;
};

// A horizontal bar that sets one parameter by dragging (double-click: back to the default). With `showLevel` it also
// draws the sidechain's level behind the marker, so the threshold can be set against the real kick.
class TriggerBar : public juce::Component, public juce::SettableTooltipClient
{
public:
    TriggerBar(FreeLfoProcessor& p, const char* paramId, bool level, bool markerOnly)
        : proc(p), param(p.apvts.getParameter(paramId)), showLevel(level), marker(markerOnly)
    {
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
    }

    void paint(juce::Graphics& g) override
    {
        auto b = getLocalBounds().toFloat();
        g.setColour(theme::track);
        g.fillRect(b);
        const float at = param != nullptr ? param->getValue() : 0.f;
        if (showLevel)
        {   // the sidechain's level in dB (-60 .. 0), with the part above the threshold drawn brighter
            const float db = 20.f * std::log10(std::max(1e-6f, proc.trigLevel.load(std::memory_order_relaxed)));
            const float w = juce::jlimit(0.f, 1.f, (db + 60.f) / 60.f);
            g.setColour(theme::sub.withAlpha(0.55f));
            g.fillRect(b.withWidth(b.getWidth() * std::min(w, at)));
            if (w > at) { g.setColour(theme::amber); g.fillRect(b.withTrimmedLeft(b.getWidth() * at).withWidth(b.getWidth() * (w - at))); }
        }
        else
        {
            g.setColour(theme::sub.withAlpha(0.55f));
            g.fillRect(b.withWidth(b.getWidth() * at));
        }
        const float x = b.getX() + b.getWidth() * at;
        g.setColour(theme::handle);
        g.fillRect(juce::Rectangle<float>(2.f, b.getHeight()).withCentre({ x, b.getCentreY() }).constrainedWithin(b));
        (void) marker;
    }

    void mouseDown(const juce::MouseEvent& e) override { if (param != nullptr) { param->beginChangeGesture(); set(e); } }
    void mouseDrag(const juce::MouseEvent& e) override { set(e); }
    void mouseUp(const juce::MouseEvent&) override { if (param != nullptr) param->endChangeGesture(); }
    void mouseDoubleClick(const juce::MouseEvent&) override
    {
        if (param == nullptr) return;
        param->beginChangeGesture(); param->setValueNotifyingHost(param->getDefaultValue()); param->endChangeGesture();
    }

private:
    void set(const juce::MouseEvent& e)
    {
        if (param == nullptr || getWidth() <= 0) return;
        param->setValueNotifyingHost(juce::jlimit(0.f, 1.f, (float) e.x / (float) getWidth()));
        repaint();
    }
    FreeLfoProcessor& proc;
    juce::RangedAudioParameter* param;
    bool showLevel, marker;
};

class TriggerPanel : public juce::Component, private juce::Timer
{
public:
    static constexpr int width = 272, height = 328;

    TriggerPanel(FreeLfoProcessor& p, juce::LookAndFeel& laf)
        : proc(p), onKey("Sidechain trigger", 0.f, false), threshold(p, "trigThresh", true, false), hold(p, "trigHold", false, false),
          pre(p, "trigPre", false, false), autoPre("Auto pre-duck", 0.f, false), fullKey("Full band", 0.f, false), midiKey("MIDI trigger", 0.f, false)
    {
        setLookAndFeel(&laf);
        setSize(width, height);
        onParam = proc.apvts.getParameter("trigger");
        addAndMakeVisible(onKey);
        addAndMakeVisible(threshold);
        addAndMakeVisible(hold);
        addAndMakeVisible(pre);
        addAndMakeVisible(autoPre);
        addAndMakeVisible(fullKey);
        addAndMakeVisible(midiKey);
        autoPre.setTooltip("Sets Pre-duck from the kicks it has heard: how late the plugin finds them, plus 2.5 ms for the duck itself. "
                           "With that, the whole start of every kick is clear of the sound.");
        fullKey.setTooltip("The trigger listens to the whole signal, not just the part below 150 Hz. Use it when the sidechain is the kick alone "
                           "and its start is mostly click (hats and snares would count too).");
        autoPre.onClick = [this] {
            const float worst = proc.trigLagWorstMs.load();
            if (worst < 0.f) return;
            if (auto* prm = proc.apvts.getParameter("trigPre"))
            {
                prm->beginChangeGesture(); prm->setValueNotifyingHost(prm->convertTo0to1(FreeLfoProcessor::recommendedPreMs(worst))); prm->endChangeGesture();
            }
        };
        fullKey.onClick = [this] {
            if (auto* prm = proc.apvts.getParameter("trigFull"))
            {
                prm->beginChangeGesture(); prm->setValueNotifyingHost(prm->getValue() > 0.5f ? 0.f : 1.f); prm->endChangeGesture();
            }
        };        pre.setTooltip("Pre-duck: start the curve this long BEFORE the kick is heard, so the sound dips just before it. "
                       "The audio is delayed by this much (your DAW is told, so other tracks stay in time). Free in Linear phase, and with Adaptive on (which also makes it work in Sync mode without the trigger).");
        midiKey.setTooltip("Every MIDI note-on starts the curve, in Sync, Hz and Multiband. It plays once, then waits for the next note. "
                           "Send the ghost notes (or the kick pattern) to this track's MIDI input. Works with or without the sidechain trigger; Pre-duck applies to both.");
        midiKey.onClick = [this] {
            if (auto* prm = proc.apvts.getParameter("midiTrig"))
            {
                prm->beginChangeGesture(); prm->setValueNotifyingHost(prm->getValue() > 0.5f ? 0.f : 1.f); prm->endChangeGesture();
            }
        };
        onKey.setTooltip("A kick in the sidechain starts the curve. It plays once, then waits for the next kick.");
        onKey.onClick = [this] {
            if (onParam == nullptr) return;
            onParam->beginChangeGesture(); onParam->setValueNotifyingHost(onParam->getValue() > 0.5f ? 0.f : 1.f); onParam->endChangeGesture();
        };
        proc.trigMonitor.store(true);
        startTimerHz(30);
        timerCallback();
    }
    ~TriggerPanel() override { proc.trigMonitor.store(false); setLookAndFeel(nullptr); }

    void resized() override
    {
        auto r = getLocalBounds().reduced(12, 12);
        onKey.setBounds(r.removeFromTop(24).removeFromLeft(168));
        r.removeFromTop(8);
        midiKey.setBounds(r.removeFromTop(24).removeFromLeft(168));
        r.removeFromTop(12);
        thresholdCaption = r.removeFromTop(14);
        threshold.setBounds(r.removeFromTop(16));
        r.removeFromTop(12);
        holdCaption = r.removeFromTop(14);
        hold.setBounds(r.removeFromTop(16));
        r.removeFromTop(12);
        preCaption = r.removeFromTop(14);
        pre.setBounds(r.removeFromTop(16));
        r.removeFromTop(8);
        {
            auto keys = r.removeFromTop(24);
            autoPre.setBounds(keys.removeFromLeft(130));
            keys.removeFromLeft(8);
            fullKey.setBounds(keys.removeFromLeft(104));
        }
        r.removeFromTop(8);
        lagRow = r.removeFromTop(34);
        r.removeFromTop(6);
        statusRow = r.removeFromTop(32);
        hitLamp = juce::Rectangle<float>(9.f, 9.f).withCentre({ (float) getWidth() - 20.f, 24.f });
    }

    void paint(juce::Graphics& g) override
    {
        g.fillAll(theme::panel);
        const auto label = [&](juce::Rectangle<int> area, const juce::String& caption, const juce::String& value) {
            g.setFont(fonts::semibold(11.f).withExtraKerningFactor(0.06f));
            g.setColour(theme::sub);
            g.drawText(caption, area, juce::Justification::centredLeft);
            g.setFont(fonts::mono(12.f));
            g.setColour(theme::text);
            g.drawText(value, area, juce::Justification::centredRight);
        };
        label(thresholdCaption, "THRESHOLD", juce::String(proc.apvts.getRawParameterValue("trigThresh")->load(), 1) + " dB");
        label(holdCaption, "HOLD-OFF", juce::String(juce::roundToInt(proc.apvts.getRawParameterValue("trigHold")->load())) + " ms");
        const float preMs = proc.apvts.getRawParameterValue("trigPre")->load();
        label(preCaption, "PRE-DUCK", preMs < 0.05f ? juce::String("off") : juce::String(preMs, 1) + " ms");

        if (flash > 0.f) { g.setColour(theme::lit.withAlpha(0.4f * flash)); g.fillRect(hitLamp.expanded(3.f)); }
        panelparts::drawLamp(g, hitLamp, flash > 0.f, theme::lit);

        {   // how late kicks are found, and whether the Pre-duck covers it
            const float worst = proc.trigLagWorstMs.load(std::memory_order_relaxed);
            g.setFont(fonts::cond(13.f));
            juce::String text;
            bool short_ = false;
            if (worst < 0.f) text = "Play a kick to see how late it is found.";
            else
            {
                const float need = FreeLfoProcessor::recommendedPreMs(worst);
                const float have = proc.apvts.getRawParameterValue("trigPre")->load();
                short_ = have + 0.05f < need;
                text = "Kicks are found up to " + juce::String(worst, 2) + " ms after they start. "
                       + (short_ ? "Pre-duck " + juce::String(need, 1) + " ms or more keeps the whole start of the kick clear."
                                 : "Pre-duck covers it: the sound is clear from the kick's first sample.");
            }
            g.setColour(short_ ? theme::amber : theme::sub);
            g.drawFittedText(text, lagRow, juce::Justification::topLeft, 3, 1.f);
        }
        g.setFont(fonts::cond(13.f));
        const bool connected = proc.sidechainActive.load(std::memory_order_relaxed);
        const bool scTrig = proc.apvts.getRawParameterValue("trigger")->load() > 0.5f;
        const bool midiTrig = proc.apvts.getRawParameterValue("midiTrig")->load() > 0.5f;
        const bool on = scTrig || midiTrig;
        const bool adaptive = proc.apvts.getRawParameterValue("adaptive")->load() > 0.5f;
        const bool linear = proc.apvts.getRawParameterValue("mb")->load() > 0.5f && juce::roundToInt(proc.apvts.getRawParameterValue("mbEngine")->load()) == 2;
        juce::String note = midiTrig && scTrig ? "Each kick and each MIDI note starts the curve; it plays once."
                          : midiTrig ? "Each MIDI note starts the curve; it plays once."
                          : scTrig ? "Each kick starts the curve; it plays once." : "Off. Set the threshold against your kick, then switch on.";
        if (on && preMs >= 0.05f)
            note = "The curve starts " + juce::String(preMs, 1) + " ms before the kick. "
                   + (linear ? "No added latency: Linear phase is late already." : adaptive ? "No added latency: Adaptive is late already." : "Adds " + juce::String(preMs, 1) + " ms of latency, which your DAW is told about.");
        const bool noSidechain = ! connected && (scTrig || ! midiTrig);
        if (noSidechain) note = midiTrig ? "No sidechain connected: only MIDI notes start the curve." : "No sidechain connected: the curve keeps running as usual.";
        g.setColour(noSidechain && ! midiTrig ? theme::amber : theme::sub);
        g.drawFittedText(note, statusRow, juce::Justification::topLeft, 2, 1.f);
    }

private:
    void timerCallback() override
    {
        onKey.setLit(proc.apvts.getRawParameterValue("trigger")->load() > 0.5f);
        midiKey.setLit(proc.apvts.getRawParameterValue("midiTrig")->load() > 0.5f);
        fullKey.setLit(proc.apvts.getRawParameterValue("trigFull")->load() > 0.5f);
        const auto hits = proc.trigHits.load(std::memory_order_relaxed);
        if (hits != seenHits) { seenHits = hits; flash = 1.f; }
        else if (flash > 0.f) flash = flash > 0.12f ? flash - 0.12f : 0.f;
        threshold.repaint();
        hold.repaint();
        pre.repaint();
        repaint();
    }

    FreeLfoProcessor& proc;
    TriggerKey onKey;
    TriggerBar threshold, hold, pre;
    TriggerKey autoPre, fullKey, midiKey;
    juce::RangedAudioParameter* onParam = nullptr;
    juce::Rectangle<int> thresholdCaption, holdCaption, preCaption, lagRow, statusRow;
    juce::Rectangle<float> hitLamp;
    float flash = 0.f;
    unsigned seenHits = 0;
};
