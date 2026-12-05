#pragma once
#include <juce_audio_utils/juce_audio_utils.h>
#include "PluginProcessor.h"
#include "PaperLookAndFeel.h"
#include "Fonts.h"

// A studio-style peak meter: a column of LEDs, with a round clip LED above it and its name below. Placed at the same height as the graph, the bar spans exactly what the curve does, from 0% to 100%.
// In Full Band the scale ends at 0 dB: the plugin can only turn the sound down there, so a full bar is the top, level
// with the top of the curve. In Multiband, where re-summed bands and boosts can go over, it runs up to +6 dB, with a
// bright line at 0 dB and a faintly red zone above it; whatever reaches into that zone is red.
// The colour belongs to the level, not to the bar: muted green, turning yellow and then orange just under 0 dB.
// The bar follows the signal (the 80 dB/s fall is done on the audio thread; there is no peak hold). The lamp is the one
// thing that holds: any peak above 0 dBFS keeps it lit for two seconds, so even a single short one is seen.
// This just reads the values and redraws when the bar moves by half a decibel or the lamp changes.
class LevelMeter : public juce::Component
{
public:
    static constexpr float fullBandTopDb = 0.f, multibandTopDb = 6.f;

    LevelMeter(FreeLfoProcessor& p, bool isOutput, juce::String name, float fullAtDb)
        : topDb(fullAtDb), proc(p), output(isOutput), label(std::move(name)), seenOvers(overs().load(std::memory_order_relaxed))
    {
        setInterceptsMouseClicks(false, false);
    }
    static constexpr float bottomDb = -36.f;  // an empty bar
    static constexpr float stepDb = 0.5f;
    const float topDb;                        // a full one
    static constexpr double lampHoldMs = 2000.0;

    // Where the bar runs: the graph's plot has the same insets (10 above, 14 below), see EnvelopeEditor::plotBounds.
    // The two meters stand side by side: IN's bar on its right, OUT's on its left, IN's scale in the room on its left.
    juce::Rectangle<float> barArea() const
    {
        const float x = output ? 2.f : (float) getWidth() - 10.f;
        return juce::Rectangle<float>(x, 10.f, 8.f, (float) getHeight() - 24.f);
    }
    bool isClipLampLit() const { return clipped; }
    int litSteps() const { return lit; }

    // A column of LEDs, like a hardware meter: every LED is there all the time, dim in its own colour, and lights up
    // as the level reaches it. Green, then yellow and orange near 0 dB, red above it. A round red clip LED on top.
    void paint(juce::Graphics& g) override
    {
        const auto b = getLocalBounds().toFloat();
        const auto bar = barArea();
        g.setColour(theme::sub);
        g.setFont(fonts::mono(8.5f));
        g.drawText(label, juce::Rectangle<float>(bar.getCentreX() - 12.f, b.getBottom() - 11.f, 24.f, 11.f), juce::Justification::centred);

        // the well behind the LEDs
        const auto well = bar.expanded(2.f, 2.f);
        g.setColour(theme::bg);
        g.fillRect(well);

        auto yOf = [&](float db) { return bar.getBottom() - bar.getHeight() * (db - bottomDb) / (topDb - bottomDb); };
        const float level = bottomDb + (float) lit * stepDb;
        auto colourAt = [](float db) {
            return db > 0.f ? theme::levelOver : db > -4.f ? theme::levelNear : db > -9.f ? theme::levelHigh
                 : db > -18.f ? theme::levelNormal : theme::levelLow;
        };
        auto led = [&](juce::Rectangle<float> cell, float loDb, float hiDb) {
            const auto colour = colourAt(0.5f * (loDb + hiDb));
            const bool on = level >= 0.5f * (loDb + hiDb);
            g.setColour(on ? (theme::dark ? colour.brighter(0.15f) : colour) : colour.withAlpha(theme::dark ? 0.16f : 0.22f));
            g.fillRect(cell);
            if (on) { g.setColour(juce::Colours::white.withAlpha(0.25f)); g.fillRect(cell.withHeight(1.f)); }
        };
        constexpr float pitch = 5.f, cellH = 3.f;
        const float zeroY = yOf(0.f);
        for (float y = zeroY; y - pitch >= bar.getY() - 0.01f; y -= pitch)   // above 0 dB (Multiband)
            led({ bar.getX(), y - cellH, bar.getWidth(), cellH }, 0.f + (zeroY - y) / bar.getHeight() * (topDb - bottomDb),
                0.f + (zeroY - y + pitch) / bar.getHeight() * (topDb - bottomDb));
        for (float y = zeroY; y + pitch <= bar.getBottom() + 0.01f; y += pitch) // from 0 dB down
        {
            const float hi = (bar.getBottom() - y) / bar.getHeight() * (topDb - bottomDb) + bottomDb;
            led({ bar.getX(), y + pitch - cellH, bar.getWidth(), cellH }, hi - pitch / bar.getHeight() * (topDb - bottomDb), hi);
        }

        // the clip LED: round, above the column
        const auto lamp = juce::Rectangle<float>(7.f, 7.f).withCentre({ bar.getCentreX(), 4.5f });
        g.setColour(theme::bg);
        g.fillEllipse(lamp.expanded(1.5f));
        g.setColour(clipped ? theme::levelOver.brighter(0.2f) : theme::levelOver.withAlpha(0.22f));
        g.fillEllipse(lamp);
        if (clipped) { g.setColour(juce::Colours::white.withAlpha(0.5f)); g.fillEllipse(lamp.reduced(2.5f).translated(-0.75f, -0.75f)); }

        // the printed scale: numbers left of IN, ticks right of OUT
        g.setFont(fonts::mono(8.f));
        for (const float db : { 6.f, 0.f, -6.f, -12.f, -24.f, -36.f })
        {
            if (db > topDb) continue;
            const float y = std::round(yOf(db));
            g.setColour(db == 0.f ? theme::text : theme::sub);
            if (!output)
                g.drawText(db > 0.f ? "+6" : juce::String((int) -db), juce::Rectangle<float>(0.f, y - 4.5f, bar.getX() - 3.f, 9.f),
                           juce::Justification::centredRight, false);
            else
                g.fillRect(juce::Rectangle<float>(well.getRight() + 1.f, y - 0.5f, db == 0.f ? 4.f : 2.5f, 1.f));
        }
    }

    void animate() // one step of the editor's animation clock
    {
        const float lin = (output ? proc.meterOut : proc.meterIn).load(std::memory_order_relaxed);
        const float db = lin > 1e-5f ? 20.f * std::log10(lin) : -120.f;
        // rounded up to a whole step, so that 0 dB ends exactly on its line and only a real over shows red above it
        const int now = db <= bottomDb ? 0 : juce::jmin(steps(), (int) std::ceil((db - bottomDb) / stepDb - 0.01f));

        const double time = juce::Time::getMillisecondCounterHiRes();
        const unsigned count = overs().load(std::memory_order_relaxed);
        if (count != seenOvers) { seenOvers = count; lampOffAt = time + lampHoldMs; }
        const bool lampNow = time < lampOffAt;

        if (now != lit || lampNow != clipped) { lit = now; clipped = lampNow; repaint(); }
    }

private:
    int steps() const { return juce::roundToInt((topDb - bottomDb) / stepDb); }
    const std::atomic<unsigned>& overs() const { return output ? proc.oversOut : proc.oversIn; }

    FreeLfoProcessor& proc;
    const bool output;
    const juce::String label;
    unsigned seenOvers;
    double lampOffAt = 0.0;
    bool clipped = false;
    int lit = 0; // how much of the bar is on, in steps of half a decibel
};
