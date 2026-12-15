#pragma once
// The MUVMNT design system: every colour, size and type size of the interface. Change the look here, not in the
// drawing code.
//
// The one rule behind the colours: HUE MEANS SOMETHING. Coral, teal and blue are the low, mid and high bands, gold is
// the kick and pinned points, cyan and violet identify the Kick FX traces, and meters go green, yellow, red.
//
// The colours are variables that setDark() reassigns, so everything that draws with theme::xxx follows.
#include <juce_graphics/juce_graphics.h>

namespace theme
{
    inline bool dark = true;
    inline int version = 0; // bumps on every theme change, so cached drawings know to redraw

    // ---- surfaces, from the back to the front
    inline juce::Colour window;   // behind everything
    inline juce::Colour bg;       // wells: the graph, the frequency strip, the meters
    inline juce::Colour panel;    // controls at rest, popups
    inline juce::Colour raised;   // hover, chips that sit on a well
    inline juce::Colour line;     // borders and separators
    inline juce::Colour track;    // the unlit part of knobs and switches; pressed

    // ---- text
    inline juce::Colour text;     // values, names
    inline juce::Colour sub;      // labels
    inline juce::Colour muted;    // quiet hints

    // ---- meaning
    inline juce::Colour accent;   // "on" and "selected", and the Single curve: neutral on purpose
    inline juce::Colour onAccent; // text and marks on top of accent
    inline juce::Colour amber;    // the sidechain kick, and warnings
    inline juce::Colour handle;   // pinned points and kick markers
    inline const juce::Colour bezierHandle { 0xff64b4f5 };

    // ---- the graph's grid (opaque: it must read the same under every waveform)
    inline juce::Colour gridStrong; // quarters of the cycle, the middle and the edges
    inline juce::Colour gridFine;

    // ---- the hardware look: a faceplate with printed (silkscreened) labels and scales, pointer knobs, and a black screen
    inline juce::Colour lit;      // indicator lamps: a switch that is on
    inline juce::Colour knob;     // the body of a knob
    inline juce::Colour knobRim;
    inline juce::Colour pointer;  // the line on a knob
    inline juce::Colour keycap;   // push buttons (Auto Curve)
    inline juce::Colour onKeycap;
    inline const juce::Colour lcdBg { 0xff0d0a02 }, lcdText { 0xfff2c94c }; // the value readouts, the same in both themes

    // Every colour of one theme. Dark: warm graphite. Light: a warm grey faceplate, with light screens too (the graph,
    // the meters); only the frequency strip stays dark in both: see ScreenScope.
    struct Palette
    {
        juce::uint32 window, bg, panel, raised, line, track, text, sub, muted, accent, onAccent, amber, handle,
                     gridStrong, gridFine, lit, knob, knobRim, pointer, keycap, onKeycap;
    };
    inline const Palette darkPalette {   // graphite, with warm ivory knobs
        0xff212224, 0xff141517, 0xff292a2d, 0xff353639, 0xff3d3f42, 0xff303135, 0xfff0f0ee, 0xffb5b6b9, 0xff828489,
        0xffece6dc, 0xff191a1c, 0xfff2c94c, 0xfff2c94c,
        0xff3d3e40, 0xff26272a,
        0xfff0f0ee, 0xffd7d1c4, 0xff606165, 0xff201e1b, 0xff303135, 0xfff0f0ee };
    inline const Palette lightPalette {  // warm light grey
        0xffd9d6cf, 0xffcac6bd, 0xffd9d6cf, 0xffe7e4dd, 0xffb3afa6, 0xffc4c0b7, 0xff151515, 0xff4f4c46, 0xff858178,
        0xff151515, 0xfff0ede6, 0xffc99700, 0xffd49d00,
        0xffa7a399, 0xffb9b5ac,
        0xff151515, 0xff34312e, 0xff4a4844, 0xfff0ede6, 0xff2b2a28, 0xfff0ede6 };

    inline void applyPalette(const Palette& p)
    {
        auto c = [](juce::uint32 v) { return juce::Colour(v); };
        window = c(p.window); bg = c(p.bg); panel = c(p.panel); raised = c(p.raised); line = c(p.line); track = c(p.track);
        text = c(p.text); sub = c(p.sub); muted = c(p.muted); accent = c(p.accent); onAccent = c(p.onAccent);
        amber = c(p.amber); handle = c(p.handle);
        gridStrong = c(p.gridStrong); gridFine = c(p.gridFine); lit = c(p.lit); knob = c(p.knob); knobRim = c(p.knobRim);
        pointer = c(p.pointer); keycap = c(p.keycap); onKeycap = c(p.onKeycap);
    }

    inline void setDark(bool on)
    {
        dark = on;
        applyPalette(on ? darkPalette : lightPalette);
        ++version;
    }

    // The screen is black in both themes. Whatever draws on it (the graph, the frequency strip, the meters) opens one of
    // these at the top of its paint(): in the light theme it switches every colour to the dark theme's until the end of
    // that paint(), without telling cached drawings that the theme changed.
    struct ScreenScope
    {
        ScreenScope() : swapped(!dark) { if (swapped) { applyPalette(darkPalette); dark = true; } }
        ~ScreenScope() { if (swapped) { applyPalette(lightPalette); dark = false; } }
        ScreenScope(const ScreenScope&) = delete;
        ScreenScope& operator=(const ScreenScope&) = delete;
        const bool swapped;
    };
    namespace detail { inline const bool initialised = (setDark(true), true); }

    inline juce::Colour spectralInk() { return juce::Colour(dark ? 0xff5fd4f0 : 0xff0b7fa3); }
    inline juce::Colour ringInk() { return juce::Colour(dark ? 0xffc58cff : 0xff7b35c9); }

    // ---- frequency bands: low coral, mid teal, high blue
    inline juce::Colour bandColour(int band)
    {
        if (dark) return juce::Colour(band == 0 ? 0xffe58d62 : band == 1 ? 0xff54bfa0 : 0xff729eff);
        return juce::Colour(band == 0 ? 0xffc4632f : band == 1 ? 0xff1f8a6d : 0xff3a6bd8);
    }
    // Text colour for a band name
    inline juce::Colour bandText(int band) { return dark ? bandColour(band).brighter(0.1f) : bandColour(band).darker(0.25f); }
    // A colour for outlines of the band curves: a touch darker on light, a touch brighter on dark
    inline juce::Colour strong(juce::Colour c) { return dark ? c.brighter(0.15f) : c.darker(0.2f); }

    // guides and quiet marks: light ink on the dark theme, dark ink on the light one
    inline juce::Colour ink(float alpha) { return dark ? juce::Colours::white.withAlpha(alpha * 0.7f) : juce::Colours::black.withAlpha(alpha); }
    inline juce::Colour gridMajor() { return gridStrong; }
    inline juce::Colour gridMinor() { return gridFine; }

    // level meters
    // the end-of-cycle arrow, by distance from the centre line (0 .. 1): white when safe, then soft yellow and orange,
    // to red at the peaks. On the light theme the safe end is graphite, because white would vanish there.
    inline juce::Colour wrapColour(float distance)
    {
        const juce::Colour stop[] { juce::Colour(dark ? 0xffffffff : 0xff222a35), juce::Colour(dark ? 0xfff4d675 : 0xffb58900),
                                    juce::Colour(dark ? 0xfff0924a : 0xffd2691e), juce::Colour(dark ? 0xffe5484d : 0xffd32f36) };
        constexpr float at[] { 0.f, 0.4f, 0.7f, 1.f };
        const float a = juce::jlimit(0.f, 1.f, distance);
        const int i = a < at[1] ? 0 : a < at[2] ? 1 : 2;
        return stop[i].interpolatedWith(stop[i + 1], (a - at[i]) / (at[i + 1] - at[i]));
    }
    // the level bars: a quieter, studio-style progression from low to over
    inline const juce::Colour levelLow { 0xff2f7d62 }, levelNormal { 0xff45a878 }, levelHigh { 0xffc3b254 },
                              levelNear { 0xffd58a43 }, levelOver { 0xffe5484d };

    // ---- sizes (logical pixels)
    namespace size
    {
        constexpr float radius = 2.f;        // wells, buttons, popups: nearly square, like machined parts
        constexpr float radiusSmall = 1.5f;  // chips
        constexpr float border = 1.f;
        constexpr int edge = 14;             // window edge to content
        constexpr int top = 4;               // above the first bar
        constexpr int globalBar = 28;         // first bar: sidechain and global controls
        constexpr int toolBar = 28;          // second bar: the LFO's setup on the left, editing tools on the right
        constexpr int barGap = 4;
        constexpr int gap = 8;               // between controls that belong together
        constexpr int groupGap = 16;         // between groups
    }

    // ---- type sizes (bundled fonts; see Fonts.h)
    namespace type
    {
        constexpr float label = 12.5f;       // the names over the knobs (IBM Plex Sans Condensed)
        constexpr float control = 13.f;      // buttons, dropdowns, menus
        constexpr float value = 13.f;
        constexpr float axis = 9.5f;         // note values under the graph
    }
}
