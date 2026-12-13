#pragma once
#include <juce_audio_utils/juce_audio_utils.h>
#include "PluginProcessor.h"
#include "PaperLookAndFeel.h"
#include "Presets.h"

// The preset button among the curve tools: a small curve icon, "Presets" and a chevron. Click for the preset menu
// (factory presets with a thumbnail of each curve, your own saved presets, copy / paste / save).
class PresetButton : public juce::Button
{
public:
    PresetButton() : juce::Button("presets") { setTooltip("Curve presets, copy and paste"); }
    void paintButton(juce::Graphics& g, bool over, bool down) override;
};

namespace PresetMenu
{
    // Opens the popup as a layer inside `host` (the editor), dropping down from `anchor`. The chosen preset / pasted
    // curve replaces the curve in `slot`. `changed` is called after a change so the editor can redraw;
    // `dismissRequested` is called when the popup wants to close (a click outside, Escape, or a choice): the caller
    // should then destroy the returned component (do it from the message loop, not from inside the callback).
    std::unique_ptr<juce::Component> open(juce::Component& host, juce::Component& anchor, FreeLfoProcessor& proc, int slot,
                                          std::function<void()> changed, std::function<void()> dismissRequested);

    // Any other panel in the same kind of popup (the Trigger panel): the same layer, position and way of closing.
    std::unique_ptr<juce::Component> openPanel(juce::Component& host, juce::Component& anchor, std::unique_ptr<juce::Component> content,
                                               std::function<void()> dismissRequested, bool atRight = false);

    // The popup's content (also used by the tests to render it without a screen).
    std::unique_ptr<juce::Component> createPanel(FreeLfoProcessor& proc, int slot, std::function<void()> changed, juce::LookAndFeel& laf);

    // Folder with the user's own presets (one small text file per preset).
    juce::File userFolder();
}
