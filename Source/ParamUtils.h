#pragma once
#include <juce_audio_processors/juce_audio_processors.h>

// Changing a setting from the plugin itself, as one gesture, so the DAW records it for automation and undo.
// A null parameter does nothing.
namespace params
{
    inline void setNormalised(juce::RangedAudioParameter* p, float value)
    {
        if (p == nullptr) return;
        p->beginChangeGesture();
        p->setValueNotifyingHost(value);
        p->endChangeGesture();
    }
    inline void set(juce::RangedAudioParameter* p, float plain) { if (p != nullptr) setNormalised(p, p->convertTo0to1(plain)); }
    inline void reset(juce::RangedAudioParameter* p)            { if (p != nullptr) setNormalised(p, p->getDefaultValue()); }
    inline void toggle(juce::RangedAudioParameter* p)           { if (p != nullptr) setNormalised(p, p->getValue() > 0.5f ? 0.f : 1.f); }
}
