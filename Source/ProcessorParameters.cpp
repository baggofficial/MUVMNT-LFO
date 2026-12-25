// The parameter list, and the names the DAW sees for linked controls.
#include "PluginProcessor.h"

const std::array<const char*, FreeLfoProcessor::numDivisions> FreeLfoProcessor::divisionNames = {
    "8 bars", "4 bars", "2 bars", "1 bar", "1/2", "1/4", "1/8", "1/16", "1/32", "1/64"
};

const std::array<double, FreeLfoProcessor::numDivisions> FreeLfoProcessor::divisionBeats = {
    32.0, 16.0, 8.0, 4.0, 2.0, 1.0, 0.5, 0.25, 0.125, 0.0625
};

namespace
{
    // A band parameter that, while its control is linked, is the one every band follows. The DAW should then call it
    // "All Bands ..." (in automation clips and lists), not after the band it happens to live in.
    struct LinkedName
    {
        juce::String shared;                                          // empty: never linked
        const std::atomic<float>* link = nullptr;                     // the link switch that applies to this control
        const std::atomic<float>* threeBands = nullptr;
        bool middle = false;                                          // linked bands follow Mid (3 bands) or Low (2 bands)
        bool isShared() const
        {
            return link != nullptr && link->load() > 0.5f && (threeBands->load() > 0.5f) == middle;
        }
    };

    template <class Parameter>
    struct BandParameter : Parameter, LinkedName
    {
        using Parameter::Parameter;
        juce::String getName(int maximumLength) const override
        {
            return isShared() ? shared.substring(0, maximumLength) : Parameter::getName(maximumLength);
        }
    };
}

void FreeLfoProcessor::refreshParameterNames()
{
    auto on = [this](const char* id) { return apvts.getRawParameterValue(id)->load() > 0.5f ? 1 : 0; };
    const int links = on("mbLink") | on("linkDepth") << 1 | on("linkSmooth") << 2 | on("linkOffset") << 3;
    const int state = links == 0 ? 0 : links | on("mbBands") << 4; // with nothing linked, the band count changes no names
    if (state == namedState) return;
    namedState = state;
    updateHostDisplay(juce::AudioProcessorListener::ChangeDetails().withParameterInfoChanged(true));
}

juce::AudioProcessorValueTreeState::ParameterLayout FreeLfoProcessor::createLayout()
{
    using namespace juce;
    AudioProcessorValueTreeState::ParameterLayout l;
    l.add(std::make_unique<AudioParameterChoice>(ParameterID { "mode", 1 }, "Mode",
                                                 StringArray { "Sync", "Hz" }, 0));

    StringArray divs;
    for (auto* n : divisionNames) divs.add(n);
    l.add(std::make_unique<AudioParameterChoice>(ParameterID { "division", 1 }, "Rate", divs, 5)); // 1/4
    l.add(std::make_unique<AudioParameterBool>(ParameterID { "dotted", 1 }, "Dotted", false));
    l.add(std::make_unique<AudioParameterBool>(ParameterID { "triplet", 1 }, "Triplet", false));
    StringArray gridNames;
    for (int n : gridStops) gridNames.add(String(n));
    l.add(std::make_unique<AudioParameterChoice>(ParameterID { "gridDiv", 1 }, "Grid Lines", gridNames, defaultGridStop)); // curve editor grid + snap

    l.add(std::make_unique<AudioParameterFloat>(ParameterID { "hz", 1 }, "Frequency",
                                                NormalisableRange<float>(0.01f, 40.f, 0.001f, 0.35f), 2.f));
    l.add(std::make_unique<AudioParameterFloat>(ParameterID { "depth", 1 }, "Depth",
                                                NormalisableRange<float>(0.f, 1.f, 0.001f), 1.f));
    l.add(std::make_unique<AudioParameterFloat>(ParameterID { "smooth", 1 }, "Smooth (ms)",
                                                NormalisableRange<float>(0.f, 200.f, 0.01f, 0.4f), 0.f));
    l.add(std::make_unique<AudioParameterFloat>(ParameterID { "offset", 1 }, "Phase Offset",
                                                NormalisableRange<float>(0.f, 1.f, 0.001f), 0.f));
    l.add(std::make_unique<AudioParameterFloat>(ParameterID { "waveOpacity", 1 }, "Waveform Opacity",
                                                NormalisableRange<float>(0.f, 1.f, 0.01f), 1.f));
    l.add(std::make_unique<AudioParameterBool>(ParameterID { "bezier", 1 }, "Bezier Handles", true));
    l.add(std::make_unique<AudioParameterBool>(ParameterID { "retrigger", 1 }, "MIDI Retrigger (Hz mode)", false));
    // Sidechain trigger: a kick in the sidechain starts the curve (off by default)
    l.add(std::make_unique<AudioParameterBool>(ParameterID { "trigger", 1 }, "Sidechain Trigger", false));
    l.add(std::make_unique<AudioParameterFloat>(ParameterID { "trigThresh", 1 }, "Trigger Threshold",
                                                NormalisableRange<float>(-60.f, 0.f, 0.1f), -24.f,
                                                AudioParameterFloatAttributes().withLabel("dB")));
    l.add(std::make_unique<AudioParameterBool>(ParameterID { "trigFull", 1 }, "Trigger Full Band", false));
    l.add(std::make_unique<AudioParameterFloat>(ParameterID { "trigPre", 1 }, "Trigger Pre-duck",
                                                NormalisableRange<float>(0.f, 30.f, 0.1f), 3.f,
                                                AudioParameterFloatAttributes().withLabel("ms")));
    l.add(std::make_unique<AudioParameterFloat>(ParameterID { "trigHold", 1 }, "Trigger Hold-off",
                                                NormalisableRange<float>(5.f, 500.f, 1.f, 0.5f), 60.f,
                                                AudioParameterFloatAttributes().withLabel("ms")));

    // Align: hold the sound back against the kick (no latency reported), and ring-modulate it with the kick
    l.add(std::make_unique<AudioParameterFloat>(ParameterID { "alignMs", 1 }, "Align Delay",
                                                NormalisableRange<float>(0.f, 20.f, 0.01f), 0.f,
                                                AudioParameterFloatAttributes().withLabel("ms")));
    l.add(std::make_unique<AudioParameterFloat>(ParameterID { "ringAmt", 1 }, "Ring Mod Amount",
                                                NormalisableRange<float>(0.f, 1.f, 0.001f), 0.f));
    l.add(std::make_unique<AudioParameterFloat>(ParameterID { "ringSmooth", 1 }, "Ring Mod Smooth",
                                                NormalisableRange<float>(0.f, 1.f, 0.001f), 0.5f));
    // Length: how long after each kick Ring mod works; the top of the range (the default) is "for as long as the kick rings"
    l.add(std::make_unique<AudioParameterFloat>(ParameterID { "ringLen", 1 }, "Ring Mod Length",
                                                NormalisableRange<float>(30.f, 500.f, 1.f, 0.6f), 500.f,
                                                AudioParameterFloatAttributes().withLabel("ms")));
    // Sensitivity: how loud the kick has to be to duck fully; 50 % is as before
    l.add(std::make_unique<AudioParameterFloat>(ParameterID { "ringSens", 1 }, "Ring Mod Sensitivity",
                                                NormalisableRange<float>(0.f, 1.f, 0.001f), 0.5f));

    l.add(std::make_unique<AudioParameterBool>(ParameterID { "adaptive", 1 }, "Adaptive Align", false));
    l.add(std::make_unique<AudioParameterFloat>(ParameterID { "spectraAmt", 1 }, "Spectral Duck Amount",
                                                NormalisableRange<float>(0.f, 1.f, 0.001f), 0.f));
    l.add(std::make_unique<AudioParameterFloat>(ParameterID { "spectraLen", 1 }, "Spectral Duck Length",
                                                NormalisableRange<float>(30.f, 500.f, 1.f, 0.6f), 150.f,
                                                AudioParameterFloatAttributes().withLabel("ms")));

    // ---- Multiband tab ----
    l.add(std::make_unique<AudioParameterBool>(ParameterID { "mb", 1 }, "Multiband", false));
    l.add(std::make_unique<AudioParameterBool>(ParameterID { "bypass", 1 }, "Bypass", false));
    for (const char* id : { "inGain", "outGain" })
        l.add(std::make_unique<AudioParameterFloat>(ParameterID { id, 1 }, String(id) == "inGain" ? "Input Gain" : "Output Gain",
                                                    NormalisableRange<float>(-24.f, 24.f, 0.1f), 0.f,
                                                    AudioParameterFloatAttributes().withLabel("dB")));
    l.add(std::make_unique<AudioParameterChoice>(ParameterID { "clip", 1 }, "Output Clipper", StringArray { "Off", "Soft", "Hard" }, 0));
    l.add(std::make_unique<AudioParameterChoice>(ParameterID { "mbEngine", 1 }, "Multiband Type", StringArray { "Crossover", "Dynamic EQ", "Linear phase" }, 0));
    l.add(std::make_unique<AudioParameterChoice>(ParameterID { "mbBands", 1 }, "Bands", StringArray { "2 bands", "3 bands" }, 1));
    l.add(std::make_unique<AudioParameterFloat>(ParameterID { "xLow", 1 }, "Low Split",
                                                NormalisableRange<float>(40.f, 12000.f, 1.f, 0.3f), 200.f));
    l.add(std::make_unique<AudioParameterFloat>(ParameterID { "xHigh", 1 }, "High Split",
                                                NormalisableRange<float>(500.f, 12000.f, 1.f, 0.4f), 2500.f));
    for (const char* id : { "slopeLow", "slopeHigh" })
        l.add(std::make_unique<AudioParameterChoice>(ParameterID { id, 1 },
                                                     String(id) == "slopeLow" ? "Low Split Slope" : "High Split Slope",
                                                     StringArray { "6 dB/oct", "12 dB/oct", "24 dB/oct", "48 dB/oct", "72 dB/oct", "96 dB/oct" }, 2));
    // Solo is one switch per band, so any combination can be heard together (e.g. lows + mids)
    l.add(std::make_unique<AudioParameterBool>(ParameterID { "soloL", 1 }, "Solo Low", false));
    l.add(std::make_unique<AudioParameterBool>(ParameterID { "soloM", 1 }, "Solo Mid", false));
    l.add(std::make_unique<AudioParameterBool>(ParameterID { "soloH", 1 }, "Solo High", false));
    l.add(std::make_unique<AudioParameterBool>(ParameterID { "mbLink", 1 }, "Link Rates", true));

    const char* names[3] = { "Low", "Mid", "High" };
    for (int b = 0; b < 3; ++b)
    {
        const String sfx = bandSuffix(b), nm = names[b];
        l.add(std::make_unique<BandParameter<AudioParameterChoice>>(ParameterID { "mode" + sfx, 1 }, nm + " Mode", StringArray { "Sync", "Hz" }, 0));
        l.add(std::make_unique<BandParameter<AudioParameterChoice>>(ParameterID { "div" + sfx, 1 }, nm + " Rate", divs, 5));
        l.add(std::make_unique<BandParameter<AudioParameterBool>>(ParameterID { "dot" + sfx, 1 }, nm + " Dotted", false));
        l.add(std::make_unique<BandParameter<AudioParameterBool>>(ParameterID { "trip" + sfx, 1 }, nm + " Triplet", false));
        l.add(std::make_unique<BandParameter<AudioParameterFloat>>(ParameterID { "hz" + sfx, 1 }, nm + " Frequency",
                                                    NormalisableRange<float>(0.01f, 40.f, 0.001f, 0.35f), 2.f));
        l.add(std::make_unique<BandParameter<AudioParameterFloat>>(ParameterID { "depth" + sfx, 1 }, nm + " Depth",
                                                    NormalisableRange<float>(0.f, 1.f, 0.001f), 1.f));
        l.add(std::make_unique<BandParameter<AudioParameterFloat>>(ParameterID { "smooth" + sfx, 1 }, nm + " Smooth (ms)",
                                                    NormalisableRange<float>(0.f, 200.f, 0.01f, 0.4f), 0.f));
        l.add(std::make_unique<BandParameter<AudioParameterFloat>>(ParameterID { "offset" + sfx, 1 }, nm + " Phase Offset",
                                                    NormalisableRange<float>(0.f, 1.f, 0.001f), 0.f));
    }
    // Per-knob links: when on, every band follows one band's value for that control
    l.add(std::make_unique<AudioParameterBool>(ParameterID { "linkDepth", 1 }, "Link Depth", false));
    l.add(std::make_unique<AudioParameterBool>(ParameterID { "linkSmooth", 1 }, "Link Smooth", false));
    l.add(std::make_unique<AudioParameterBool>(ParameterID { "linkOffset", 1 }, "Link Offset", false));
    l.add(std::make_unique<AudioParameterBool>(ParameterID { "polarity", 1 }, "Reverse Input Polarity", false));
    // Each band's own level, after its ducking (never linked: these set the balance between the bands)
    for (int b = 0; b < 3; ++b)
        l.add(std::make_unique<AudioParameterFloat>(ParameterID { "gain" + String(bandSuffix(b)), 1 }, String(names[b]) + " Volume",
                                                    NormalisableRange<float>(minBandDb, maxBandDb, 0.1f), 0.f,
                                                    AudioParameterFloatAttributes().withLabel("dB")));
    // Appended, so the order other hosts see is unchanged
    l.add(std::make_unique<AudioParameterBool>(ParameterID { "midiTrig", 1 }, "MIDI Trigger", false));
    return l;
}

int FreeLfoProcessor::parseDivisionText(const juce::String& text)
{
    auto t = text.trim().toLowerCase().removeCharacters(" ");
    if (t.endsWithChar('d') || t.endsWithChar('t')) t = t.dropLastCharacters(1);
    if (t.containsOnly("0123456789"))            // "8" means 1/8; plain "1" means one bar
        t = t == "1" ? juce::String("1bar") : "1/" + t;
    for (int i = 0; i < numDivisions; ++i)
        if (juce::String(divisionNames[(size_t) i]).toLowerCase().removeCharacters(" ") == t) return i;
    if (t == "1bars") return 3;
    return -1;
}

void FreeLfoProcessor::setUpLinkedNames()
{
    // which parameters turn into "All Bands ..." when their control is linked
    {
        struct Control { const char* id; const char* name; const char* linkId; };
        const Control controls[] = { { "mode", "Mode", "mbLink" }, { "div", "Rate", "mbLink" }, { "dot", "Dotted", "mbLink" },
                                     { "trip", "Triplet", "mbLink" }, { "hz", "Frequency", "mbLink" }, { "depth", "Depth", "linkDepth" },
                                     { "smooth", "Smooth (ms)", "linkSmooth" }, { "offset", "Phase Offset", "linkOffset" } };
        for (const auto& control : controls)
            for (int b = 0; b < 2; ++b) // only Low and Mid can be the one that is followed
                if (auto* linked = dynamic_cast<LinkedName*>(apvts.getParameter(juce::String(control.id) + bandSuffix(b))))
                {
                    linked->shared = juce::String("All Bands ") + control.name;
                    linked->link = apvts.getRawParameterValue(control.linkId);
                    linked->threeBands = pBands;
                    linked->middle = b == 1;
                }
    }
}
