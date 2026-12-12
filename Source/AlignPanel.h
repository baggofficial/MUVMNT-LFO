#pragma once
#include <juce_audio_utils/juce_audio_utils.h>
#include "PluginProcessor.h"
#include "PaperLookAndFeel.h"
#include "TriggerPanel.h"

// The Align panel: hold the sound back against the kick (Delay, with Auto to find it), and the Ring mod that multiplies the
// sound by the kick. Both need the kick on the sidechain input. Neither adds latency: Delay deliberately moves the sound
// against the kick, so the host is not told about it.
class AlignPanel : public juce::Component, private juce::Timer
{
public:
    static constexpr int width = 272, height = 360;

    AlignPanel(FreeLfoProcessor& p, juce::LookAndFeel& laf)
        : proc(p), autoKey("Auto align", 0.f, false), delay(p, "alignMs", false, false), adaptiveKey("Adaptive (adds 200 ms)", 0.f, false),
          spectra(p, "spectraAmt", false, false), spectraLength(p, "spectraLen", false, false), ringAmount(p, "ringAmt", false, false), ringSmooth(p, "ringSmooth", false, false)
    {
        setLookAndFeel(&laf);
        setSize(width, height);
        for (auto* c : std::initializer_list<juce::Component*> { &autoKey, &delay, &adaptiveKey, &spectra, &spectraLength, &ringAmount, &ringSmooth }) addAndMakeVisible(c);
        autoKey.setTooltip("Press while the kick and the sound play together: it listens for a second, then sets Delay (and the "
                           "input polarity) so the low end of the two add up instead of cancelling.");
        delay.setTooltip("Holds the sound back by up to 20 ms, against the kick. The curve keeps its own timing.");
        ringAmount.setTooltip("Multiplies the sound by the kick, sample by sample, so the two interlock instead of the sound just ducking. 0 = off.");
        ringSmooth.setTooltip("0: the sound comes back at every swing of the kick's waveform. 100%: it follows the kick's envelope smoothly.");
        adaptiveKey.setTooltip("Re-measures the delay and polarity at every kick, so the alignment follows the bass as it changes note. "
                               "The audio runs 200 ms late so it can look ahead (your DAW is told). Not used in Linear phase.");
        spectra.setTooltip("Cuts the sound only in the frequencies the kick has (up to 24 dB), and leaves the rest alone. 0 = off. No latency.");
        spectraLength.setTooltip("How long after each kick Spectra keeps cutting: the cut holds for half of this, fades over the other half, and is gone after it, "
                                 "however long the kick itself rings. Shorten it if the sound does not get its low end back before the next kick.");
        adaptiveKey.onClick = [this] {
            if (auto* prm = proc.apvts.getParameter("adaptive"))
            {
                prm->beginChangeGesture(); prm->setValueNotifyingHost(prm->getValue() > 0.5f ? 0.f : 1.f); prm->endChangeGesture();
            }
        };
        autoKey.onClick = [this] {
            if (proc.alignState() == FreeLfoProcessor::alignListening) return;
            if (! proc.sidechainActive.load(std::memory_order_relaxed)) { message = "No sidechain connected: route the kick here first."; return; }
            proc.alignStart();
            startedMs = juce::Time::getMillisecondCounterHiRes();
            message = "Listening... keep the DAW playing with the kick and the sound.";
        };
        startTimerHz(30);
    }
    ~AlignPanel() override { proc.alignCancel(); setLookAndFeel(nullptr); }

    void resized() override
    {
        auto r = getLocalBounds().reduced(12, 12);
        autoKey.setBounds(r.removeFromTop(24).removeFromLeft(168));
        r.removeFromTop(12);
        delayCaption = r.removeFromTop(14);
        delay.setBounds(r.removeFromTop(16));
        r.removeFromTop(8);
        statusRow = r.removeFromTop(48);
        r.removeFromTop(6);
        adaptiveKey.setBounds(r.removeFromTop(24).removeFromLeft(196));
        r.removeFromTop(12);
        spectraCaption = r.removeFromTop(14);
        spectra.setBounds(r.removeFromTop(16));
        r.removeFromTop(8);
        spectraLenCaption = r.removeFromTop(14);
        spectraLength.setBounds(r.removeFromTop(16));
        r.removeFromTop(12);
        ringCaption = r.removeFromTop(14);
        ringAmount.setBounds(r.removeFromTop(16));
        r.removeFromTop(12);
        smoothCaption = r.removeFromTop(14);
        ringSmooth.setBounds(r.removeFromTop(16));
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
        const float ms = proc.apvts.getRawParameterValue("alignMs")->load();
        label(delayCaption, "DELAY", ms < 0.005f ? juce::String("off") : juce::String(ms, 2) + " ms");
        const float cut = proc.apvts.getRawParameterValue("spectraAmt")->load();
        label(spectraCaption, "SPECTRA", cut < 0.0005f ? juce::String("off") : juce::String(juce::roundToInt(cut * 100.f)) + " %");
        label(spectraLenCaption, "SPECTRA LENGTH", juce::String(juce::roundToInt(proc.apvts.getRawParameterValue("spectraLen")->load())) + " ms");
        const float amount = proc.apvts.getRawParameterValue("ringAmt")->load();
        label(ringCaption, "RING MOD", amount < 0.0005f ? juce::String("off") : juce::String(juce::roundToInt(amount * 100.f)) + " %");
        label(smoothCaption, "RING SMOOTH", juce::String(juce::roundToInt(proc.apvts.getRawParameterValue("ringSmooth")->load() * 100.f)) + " %");

        const bool reversed = proc.apvts.getRawParameterValue("polarity")->load() > 0.5f;
        juce::String note = message;
        const bool adaptive = proc.apvts.getRawParameterValue("adaptive")->load() > 0.5f;
        const bool linear = proc.apvts.getRawParameterValue("mb")->load() > 0.5f && juce::roundToInt(proc.apvts.getRawParameterValue("mbEngine")->load()) == 2;
        if (note.isEmpty())
            note = adaptive ? (linear ? "Adaptive is not used in Linear phase (it is late already)."
                                      : proc.adaptReadMs.load(std::memory_order_relaxed) < 0.f
                                            ? "Adaptive: waiting for a kick to measure."
                                            : "Adaptive now: " + juce::String(proc.adaptReadMs.load(std::memory_order_relaxed), 2) + " ms"
                                                  + (proc.adaptReadInvert.load(std::memory_order_relaxed) ? ", polarity flipped." : "."))
                            : "Press Auto align while the kick and the sound play. Adds no latency."
                                  + juce::String(reversed ? " Input polarity is reversed." : "");
        g.setFont(fonts::cond(13.f));
        g.setColour(theme::sub);
        g.drawFittedText(note, statusRow, juce::Justification::topLeft, 3, 1.f);
    }

private:
    void timerCallback() override
    {
        const int state = proc.alignState();
        autoKey.setLit(state == FreeLfoProcessor::alignListening);
        if (state == FreeLfoProcessor::alignReady)
        {
            const auto r = proc.alignFinish();
            if (r.valid)
                message = "Delay set to " + juce::String(r.delayMs, 2) + " ms, " + (r.invert ? "polarity flipped" : "polarity kept")
                          + " (match " + juce::String(juce::roundToInt(r.match * 100.f)) + " %).";
            else
                message = "Found no kick and sound that share the low end. Try again with both playing.";
        }
        else if (state == FreeLfoProcessor::alignListening && juce::Time::getMillisecondCounterHiRes() - startedMs > 6000.0)
        {
            proc.alignCancel();
            autoKey.setLit(false);
            message = "Heard nothing: press play with the kick and the sound, then try again.";
        }
        adaptiveKey.setLit(proc.apvts.getRawParameterValue("adaptive")->load() > 0.5f);
        spectra.repaint();
        spectraLength.repaint();
        delay.repaint();
        ringAmount.repaint();
        ringSmooth.repaint();
        repaint();
    }

    FreeLfoProcessor& proc;
    TriggerKey autoKey;
    TriggerBar delay;
    TriggerKey adaptiveKey;
    TriggerBar spectra, spectraLength, ringAmount, ringSmooth;
    juce::Rectangle<int> delayCaption, statusRow, spectraCaption, spectraLenCaption, ringCaption, smoothCaption;
    juce::String message;
    double startedMs = 0.0;
};
