#pragma once
#include <juce_audio_utils/juce_audio_utils.h>
#include "PluginProcessor.h"
#include "PaperLookAndFeel.h"
#include "TriggerPanel.h"

// The Kick FX panel: two ways of using the kick on the sidechain on top of the curve. The spectral duck cuts the sound only where
// the kick has energy; the ring mod multiplies the sound by the kick. While it is open the graph shows what both are doing.
class KickFxPanel : public juce::Component, private juce::Timer
{
public:
    static constexpr int width = 272, height = 310;

    KickFxPanel(FreeLfoProcessor& p, juce::LookAndFeel& laf)
        : proc(p), duck(p, "spectraAmt", false, false), duckLength(p, "spectraLen", false, false), ringAmount(p, "ringAmt", false, false),
          ringSmooth(p, "ringSmooth", false, false), ringLength(p, "ringLen", false, false), ringSens(p, "ringSens", false, false)
    {
        setLookAndFeel(&laf);
        setSize(width, height);
        for (auto* c : std::initializer_list<juce::Component*> { &duck, &duckLength, &ringAmount, &ringSmooth, &ringLength, &ringSens }) addAndMakeVisible(c);
        duck.setTooltip("Cuts the sound only in the frequencies the kick has (up to 24 dB), and leaves the rest alone. 0 = off. No latency.");
        duckLength.setTooltip("How long after each kick the spectral duck keeps cutting: the cut holds for half of this, fades over the other half, and is gone "
                              "after it, however long the kick itself rings. Shorten it if the sound does not get its low end back before the next kick.");
        ringAmount.setTooltip("Multiplies the sound by the kick, sample by sample, so the two interlock instead of the sound just ducking. 0 = off.");
        ringSmooth.setTooltip("0: the sound comes back at every swing of the kick's waveform. 100%: it follows the kick's envelope smoothly.");
        ringLength.setTooltip("How long after each kick Ring mod works: full for half of this, fading over the other half, then gone, however long the kick rings. "
                              "At the top it lasts as long as the kick does.");
        ringSens.setTooltip("How loud the kick has to be to silence the sound. Lower it and the quiet tail of the kick leaves the sound alone.");
        proc.clearEffectPictures();
        proc.effectPanelOpen.store(true);
        startTimerHz(30);
    }
    ~KickFxPanel() override { proc.effectPanelOpen.store(false); setLookAndFeel(nullptr); }

    void resized() override
    {
        auto r = getLocalBounds().reduced(12, 12);
        TriggerBar* bars[] = { &duck, &duckLength, &ringAmount, &ringSmooth, &ringLength, &ringSens };
        for (int i = 0; i < 6; ++i)
        {
            if (i == 2) r.removeFromTop(14);   // a wider gap between the two effects
            captions[i] = r.removeFromTop(14);
            bars[i]->setBounds(r.removeFromTop(16));
            r.removeFromTop(12);
        }
        noteRow = r;
    }

    void paint(juce::Graphics& g) override
    {
        g.fillAll(theme::panel);
        const auto read = [this](const char* id) { return proc.apvts.getRawParameterValue(id)->load(); };
        const auto percent = [](float v, bool offAtZero) {
            return offAtZero && v < 0.0005f ? juce::String("off") : juce::String(juce::roundToInt(v * 100.f)) + " %";
        };
        const float length = read("ringLen");
        const char* names[] = { "SPECTRAL DUCK", "Length", "RING MOD", "Smooth", "Length", "Sensitivity" };
        const juce::String values[] = { percent(read("spectraAmt"), true), juce::String(juce::roundToInt(read("spectraLen"))) + " ms",
                                        percent(read("ringAmt"), true), percent(read("ringSmooth"), false),
                                        length < 499.5f ? juce::String(juce::roundToInt(length)) + " ms" : juce::String("whole kick"), percent(read("ringSens"), false) };
        for (int i = 0; i < 6; ++i)
        {
            auto caption = captions[i];
            const bool heading = i == 0 || i == 2;
            if (heading)
            {
                g.setColour(i == 0 ? theme::spectralInk() : theme::ringInk());
                g.fillRect(caption.removeFromLeft(12).withSizeKeepingCentre(10, 3));
                caption.removeFromLeft(5);
            }
            g.setFont(heading ? fonts::semibold(12.f).withExtraKerningFactor(0.06f) : fonts::cond(14.f));
            g.setColour(heading ? theme::text : theme::sub);
            g.drawText(names[i], caption, juce::Justification::centredLeft);
            g.setFont(fonts::mono(12.f));
            g.setColour(theme::text);
            g.drawText(values[i], captions[i], juce::Justification::centredRight);
        }
        g.setFont(fonts::cond(13.f));
        g.setColour(theme::sub);
        g.drawFittedText(proc.sidechainActive.load(std::memory_order_relaxed) ? juce::String("Both follow the kick on the sidechain. No added latency.")
                                                                              : juce::String("No sidechain connected: route the kick here first."),
                         noteRow, juce::Justification::topLeft, 2, 1.f);
    }

private:
    void timerCallback() override
    {
        const bool connected = proc.sidechainActive.load(std::memory_order_relaxed);
        if (connected != lastConnected) { lastConnected = connected; repaint(noteRow); }
        for (size_t i = 0; i < parameters.size(); ++i)
        {
            const float value = parameters[i]->load(std::memory_order_relaxed);
            if (value == previous[i]) continue;
            previous[i] = value;
            repaint(captions[i].withHeight(30));
        }
    }

    FreeLfoProcessor& proc;
    bool lastConnected = false;
    std::array<float, 6> previous {};
    const std::array<std::atomic<float>*, 6> parameters {
        proc.apvts.getRawParameterValue("spectraAmt"), proc.apvts.getRawParameterValue("spectraLen"),
        proc.apvts.getRawParameterValue("ringAmt"), proc.apvts.getRawParameterValue("ringSmooth"),
        proc.apvts.getRawParameterValue("ringLen"), proc.apvts.getRawParameterValue("ringSens")
    };
    TriggerBar duck, duckLength, ringAmount, ringSmooth, ringLength, ringSens;
    juce::Rectangle<int> captions[6], noteRow;
};
