#pragma once
// The product's name in the top left corner: "muvmnt lfo" in lowercase mono.
// This is a placeholder. When the final MUVMNT wordmark exists (a vector path), draw it in
// place of the first text here; nothing else in the layout needs to change.
#include <juce_gui_basics/juce_gui_basics.h>
#include "Fonts.h"
#include "Theme.h"

class BrandMark : public juce::Component
{
public:
    static constexpr int width = 150;

    BrandMark()
    {
        setInterceptsMouseClicks(false, false);
        setTitle("MUVMNT LFO");
    }

    void paint(juce::Graphics& g) override
    {
        // the name in the labels' condensed sans, capitals with open tracking: MUVMNT bold and bright, LFO regular and quieter
        auto b = getLocalBounds().toFloat();
        const auto brand = fonts::condBold(16.f).withExtraKerningFactor(0.14f);
        const auto kind = fonts::cond(16.f).withExtraKerningFactor(0.14f);
        const float w = std::ceil(juce::GlyphArrangement::getStringWidth(brand, "MUVMNT"));
        g.setColour(theme::text);
        g.setFont(brand);
        g.drawText("MUVMNT", b.removeFromLeft(w + 1.f), juce::Justification::centredLeft, false);
        b.removeFromLeft(7.f);
        g.setColour(theme::sub);
        g.setFont(kind);
        g.drawText("LFO", b, juce::Justification::centredLeft, false);
    }
};
