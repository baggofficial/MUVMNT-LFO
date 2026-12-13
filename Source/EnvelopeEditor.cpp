#include "EnvelopeEditor.h"
#include "Overlap.h"

// ---------------------------------------------------------------- EnvelopeEditor

EnvelopeEditor::EnvelopeEditor(FreeLfoProcessor& p, int slotIndex)
    : proc(p), slot(slotIndex), env(p.getEnvelope(slotIndex))
{
    setWantsKeyboardFocus(true);
    initParams();
    if (slot > 0)
        for (int other = 1; other <= 3; ++other)
            if (other != slot) ghost[other - 1] = proc.getEnvelope(other);
}

void EnvelopeEditor::initParams()
{
    static const char* base[3] = { "depth", "smooth", "offset" };
    static const char* link[3] = { "linkDepth", "linkSmooth", "linkOffset" };
    for (int w = 0; w < 3; ++w)
    {
        paramP[w][0] = proc.apvts.getRawParameterValue(base[w]);
        for (int b = 0; b < 3; ++b)
            paramP[w][b + 1] = proc.apvts.getRawParameterValue(juce::String(base[w]) + FreeLfoProcessor::bandSuffix(b));
        linkP[w] = proc.apvts.getRawParameterValue(link[w]);
    }
    bandsP = proc.apvts.getRawParameterValue("mbBands");
}

float EnvelopeEditor::paramValue(int which) const
{
    int s = slot;
    if (s > 0 && linkP[which]->load() > 0.5f) s = bandsP->load() > 0.5f ? 2 : 1;   // linked: every band follows the mid (or low) band
    return paramP[which][s]->load();
}

void EnvelopeEditor::setSlot(int newSlot)
{
    if (newSlot == slot) return;
    slot = newSlot;
    selected = -1; dragPoint = -1; dragKind = 0; dragSeg = -1; controlsHidden = false;
    env = proc.getEnvelope(slot);
    for (int other = 1; other <= 3; ++other)
        if (other != slot) ghost[other - 1] = proc.getEnvelope(other);
    curveKey = 0;
    repaint();
}

void EnvelopeEditor::resetCurve()
{
    Envelope e;                       // the single-band pump
    if (slot >= 1) e.resetToBandPump(slot - 1); // each band's own default
    proc.pushUndo(proc.captureUndoState());
    proc.setEnvelope(e, slot);
    env = e;
    selected = -1;
    controlsHidden = false;
    repaint();
}

juce::Point<float> EnvelopeEditor::toScreen(float x, float y) const
{
    const auto b = plotBounds();
    return { b.getX() + x * b.getWidth(), b.getBottom() - y * b.getHeight() };
}

float EnvelopeEditor::markerX() const
{
    if (! proc.preAvailable()) return -1.f;   // the trigger is on, or Adaptive is (its look-ahead makes the pre-duck work in Sync too)
    const double cycle = cycleSecs();
    if (! (cycle > 1e-4)) return -1.f;
    const double ms = proc.apvts.getRawParameterValue("trigPre")->load();
    return (float) juce::jlimit(0.0, 1.0, ms * 0.001 / cycle);
}

juce::Rectangle<float> EnvelopeEditor::markerTab() const
{
    const auto b = plotBounds();
    const float x = toScreen(juce::jmax(0.f, markerX()), 0.f).x;
    return { x - 8.f, 0.f, 16.f, b.getY() + 3.f };
}

bool EnvelopeEditor::onMarkerLine(juce::Point<float> p) const
{
    const float mk = markerX();
    if (mk < 0.f) return false;
    const auto b = plotBounds();
    return std::fabs(p.x - toScreen(mk, 0.f).x) <= 5.f && p.y >= b.getY() && p.y <= b.getBottom();
}

int EnvelopeEditor::kickIndex() const
{
    for (int i = 0; i < (int) env.points.size(); ++i) if (env.points[(size_t) i].kick) return i;
    return -1;
}

void EnvelopeEditor::setMarkerFrom(float screenX)
{
    auto* prm = proc.apvts.getParameter("trigPre");
    if (prm == nullptr) return;
    const double cycle = cycleSecs();
    const double ms = juce::jlimit(0.0, 30.0, std::round(toNorm({ screenX, 0.f }).x * cycle * 10000.0) / 10.0);   // steps of 0.1 ms, like the parameter
    prm->setValueNotifyingHost(prm->convertTo0to1((float) ms));
    repaint();
}

juce::Point<float> EnvelopeEditor::toNorm(juce::Point<float> p) const
{
    const auto b = plotBounds();
    return { juce::jlimit(0.f, 1.f, (p.x - b.getX()) / b.getWidth()),
             juce::jlimit(0.f, 1.f, (b.getBottom() - p.y) / b.getHeight()) };
}

bool EnvelopeEditor::hasHandle(int pt, int kind) const
{
    if (pt < 0 || pt >= (int) env.points.size()) return false;
    return kind == 1 ? pt > 0 : pt < (int) env.points.size() - 1; // ends only have one side
}

juce::Point<float> EnvelopeEditor::handleScreen(int pt, int kind) const
{
    const auto h = kind == 1 ? env.inHandle((size_t) pt) : env.outHandle((size_t) pt);
    return toScreen(h.first, h.second);
}

int EnvelopeEditor::hitPoint(juce::Point<float> p) const
{
    for (size_t i = 0; i < env.points.size(); ++i)
        if (toScreen(env.points[i].x, env.points[i].y).getDistanceFrom(p) < 9.f) return (int) i;
    return -1;
}

int EnvelopeEditor::hitSegment(juce::Point<float> p) const
{
    for (size_t i = 0; i + 1 < env.points.size(); ++i)
    {
        const auto m = env.bendHandle(i);
        if (toScreen(m.first, m.second).getDistanceFrom(p) < 11.f) return (int) i;
    }
    return -1;
}

bool EnvelopeEditor::handleVisible(int pt, int kind) const
{
    if (!hasHandle(pt, kind)) return false;
    if (pt == selected) return true;
    const auto o = toScreen(env.points[(size_t) pt].x, env.points[(size_t) pt].y);
    return handleScreen(pt, kind).getDistanceFrom(o) > 3.f;
}

std::pair<int, int> EnvelopeEditor::hitHandle(juce::Point<float> p, bool pullZero) const
{
    if (!bezierMode()) return { -1, 0 };

    float best = 10.f;
    std::pair<int, int> hit { -1, 0 };
    for (int pt = 0; pt < (int) env.points.size(); ++pt)
        for (int kind : { 2, 1 })
        {
            if (!handleVisible(pt, kind)) continue;
            const auto origin = toScreen(env.points[(size_t) pt].x, env.points[(size_t) pt].y);
            if (!pullZero && handleScreen(pt, kind).getDistanceFrom(origin) < 4.f) continue; // sits on the point: the point wins
            const float dh = handleScreen(pt, kind).getDistanceFrom(p);
            const float dp = toScreen(env.points[(size_t) pt].x, env.points[(size_t) pt].y).getDistanceFrom(p);
            if (pt != selected && dp < dh) continue;       // a short handle never steals a click aimed at its point
            const float score = dh - (pt == selected ? 3.f : 0.f); // a selected point's handles win ties (they may sit on it)
            if (score < best) { best = score; hit = { pt, kind }; }
        }
    return hit;
}

bool EnvelopeEditor::nearCurve(juce::Point<float> p) const
{
    // distance from p to the drawn polyline, sampled each pixel around p (steep edges are handled as line segments)
    constexpr float reach = 9.f;
    juce::Point<float> prev;
    bool havePrev = false;
    for (float x = p.x - reach - 1.f; x <= p.x + reach + 1.f; x += 1.f)
    {
        const auto n = toNorm({ x, p.y });
        const auto cur = toScreen(n.x, env.evaluate(juce::jmin(n.x, 0.999999f)));
        if (havePrev)
        {
            juce::Point<float> nearest;
            if (juce::Line<float>(prev, cur).getDistanceFromPoint(p, nearest) < reach) return true;
        }
        prev = cur;
        havePrev = true;
    }
    return false;
}

// The first change of a gesture records the state from before it (one undo step per drag, not per mouse move).
void EnvelopeEditor::commit()
{
    if (!gestureRecorded)
    {
        proc.pushUndo(haveGestureStart ? std::move(gestureStart) : proc.captureUndoState());
        haveGestureStart = false;
        gestureRecorded = true;
    }
    proc.setEnvelope(env, slot);
}

// One filled outline of a min / max envelope (the signal folded onto the LFO cycle), optionally scaled by the gain
// the plugin applies at each position. A single path per frame: smooth, and cheap.
void EnvelopeEditor::fillWavePath(juce::Graphics& g, const std::array<std::atomic<float>, FreeLfoProcessor::waveBins>& mnArr,
                                  const std::array<std::atomic<float>, FreeLfoProcessor::waveBins>& mxArr,
                                  const float* gain, const juce::FillType& fill)
{
    constexpr int bins = FreeLfoProcessor::waveBins;
    juce::Path w;
    for (int i = 0; i < bins; ++i)
    {
        const float k = gain != nullptr ? gain[i] : 1.f;
        const float mx = juce::jlimit(-1.f, 1.f, mxArr[(size_t) i].load(std::memory_order_relaxed) * k); // gain first, then cut off at the edge
        const auto p = toScreen((float) i / (bins - 1), 0.5f + 0.5f * mx);
        if (i == 0) w.startNewSubPath(p); else w.lineTo(p);
    }
    for (int i = bins - 1; i >= 0; --i)
    {
        const float k = gain != nullptr ? gain[i] : 1.f;
        const float mn = juce::jlimit(-1.f, 1.f, mnArr[(size_t) i].load(std::memory_order_relaxed) * k); // gain first, then cut off at the edge
        w.lineTo(toScreen((float) i / (bins - 1), 0.5f + 0.5f * mn));
    }
    w.closeSubPath();
    g.setFillType(fill);
    g.fillPath(w);
}

// A soft round shadow under a handle or point of the given diameter, a touch below it: where two overlap, the top
// one's shadow falls on the one beneath, so both stay visible
static void dropShadow(juce::Graphics& g, juce::Point<float> centre, float diameter)
{
    const juce::Point<float> c(centre.x, centre.y + 0.75f);
    const float r = diameter * 0.5f + 3.5f;
    juce::ColourGradient shade(juce::Colours::black.withAlpha(theme::dark ? 0.55f : 0.25f), c.x, c.y,
                               juce::Colours::transparentBlack, c.x + r, c.y, true);
    shade.addColour(0.6, juce::Colours::black.withAlpha(theme::dark ? 0.42f : 0.19f));
    g.setGradientFill(shade);
    g.fillEllipse(c.x - r, c.y - r, 2.f * r, 2.f * r);
}

// The output waveform coloured by pitch like MiniMeters (red sub bass, pink low mids ... yellow highs). The hue per position comes from the audio thread's rough pitch tracker. Returns false until something was measured.
bool EnvelopeEditor::rainbowFill(float alpha, juce::FillType& out) const
{
    constexpr int stops = 64, bins = FreeLfoProcessor::waveBins, per = bins / stops;
    float hue[stops];
    bool any = false;
    for (int k = 0; k < stops; ++k)
    {
        float sum = 0.f; int n = 0;
        for (int i = k * per; i < (k + 1) * per; ++i)
        {
            const float h = proc.waveHue[(size_t) i].load(std::memory_order_relaxed);
            if (h >= 0.f) { sum += h; ++n; }
        }
        hue[k] = n > 0 ? sum / (float) n : -1.f;
        any = any || n > 0;
    }
    if (!any) return false;

    float last = -1.f; // gaps (silence) take the colour of their neighbours
    for (int k = 0; k < stops; ++k) { if (hue[k] >= 0.f) last = hue[k]; else hue[k] = last; }
    last = -1.f;
    for (int k = stops - 1; k >= 0; --k) { if (hue[k] >= 0.f) last = hue[k]; else hue[k] = last; }
    float soft[stops];
    for (int k = 0; k < stops; ++k) // a little blur, so the colours flow
        soft[k] = (hue[juce::jmax(0, k - 1)] + 2.f * hue[k] + hue[juce::jmin(stops - 1, k + 1)]) * 0.25f;

    float mix[stops];
    for (int k = 0; k < stops; ++k)
    {
        float sum = 0.f;
        for (int i = k * per; i < (k + 1) * per; ++i) sum += proc.waveMix[(size_t) i].load(std::memory_order_relaxed);
        mix[k] = sum / (float) per;
    }
    const float x0 = toScreen(0.f, 0.5f).x, x1 = toScreen(1.f, 0.5f).x;
    // t (0..1 on a log axis, 40 Hz .. 16 kHz) -> colour, following MiniMeters: red up to 100 Hz, orange 200, yellow 250, lime 300,
    // green 400, turquoise 1 k, light blue 1.5 k, full blue from 5 k. Hue is in degrees, interpolated between these anchors.
    auto colourAt = [alpha](float t, float m) {
        struct Anchor { float hz, hue, sat; };
        static const Anchor a[] = { { 40.f, 0.f, 0.90f }, { 100.f, 0.f, 0.90f }, { 200.f, 30.f, 0.92f }, { 250.f, 55.f, 0.92f },
                                    { 300.f, 85.f, 0.90f }, { 400.f, 125.f, 0.85f }, { 1000.f, 172.f, 0.85f }, { 1500.f, 200.f, 0.80f },
                                    { 5000.f, 230.f, 0.88f }, { 16000.f, 235.f, 0.90f } };
        const float hz = 40.f * std::pow(16000.f / 40.f, juce::jlimit(0.f, 1.f, t));
        size_t i = 0;
        while (i + 2 < std::size(a) && hz > a[i + 1].hz) ++i;
        const float k = juce::jlimit(0.f, 1.f, std::log(hz / a[i].hz) / std::log(a[i + 1].hz / a[i].hz));
        const float hue = a[i].hue + (a[i + 1].hue - a[i].hue) * k;
        const float sat = a[i].sat + (a[i + 1].sat - a[i].sat) * k;
        const auto c = juce::Colour::fromHSV(std::fmod(hue, 360.f) / 360.f, sat * 0.82f, theme::dark ? 1.f : 0.88f, alpha);
        // lots of bass and highs together: toward pink / purple
        const auto blend = juce::Colour::fromHSV(0.84f, 0.65f, theme::dark ? 1.f : 0.88f, alpha);
        return c.interpolatedWith(blend, juce::jlimit(0.f, 1.f, m * m * 1.4f) * 0.8f);
    };
    juce::ColourGradient grad(colourAt(soft[0], mix[0]), x0, 0.f, colourAt(soft[stops - 1], mix[stops - 1]), x1, 0.f, false);
    for (int k = 1; k < stops - 1; ++k) grad.addColour((double) k / (stops - 1), colourAt(soft[k], mix[k]));
    out = juce::FillType(grad);
    return true;
}

// Everything that only changes when the user edits (grid, curve, handles, gain preview) is drawn
// once into cached images; each frame then only blits those and redraws what really moves.
std::array<juce::String, 4> EnvelopeEditor::positionLabels() const
{
    std::array<juce::String, 4> out;
    auto value = [this](const juce::String& id) { return proc.apvts.getRawParameterValue(id)->load(); };
    juce::String suffix; // which rate drives this curve: its own, or in a linked Multiband the mid (2 bands: low) band's
    if (slot > 0)
    {
        const int source = value("mbLink") > 0.5f ? (bandsP->load() > 0.5f ? 1 : 0) : slot - 1;
        suffix = FreeLfoProcessor::bandSuffix(source);
    }
    const bool single = slot == 0; // the bands' rate parameters have shorter names than the single curve's
    if (value("mode" + suffix) > 0.5f) return out; // Hz: the cycle is not a note value

    const double beats = FreeLfoProcessor::divisionBeats[(size_t) juce::jlimit(0, FreeLfoProcessor::numDivisions - 1, (int) value(juce::String(single ? "division" : "div") + suffix))];
    const juce::String mark = value(juce::String(single ? "dotted" : "dot") + suffix) > 0.5f ? "D" : value(juce::String(single ? "triplet" : "trip") + suffix) > 0.5f ? "T" : ""; // like the Rate knob
    for (int k = 1; k <= 4; ++k)
    {
        const double whole = beats * k / 16.0; // beats are quarter notes: a quarter of the cycle, in whole notes (bars)
        juce::String text;
        if (whole >= 1.0) text = juce::String(whole) + (whole > 1.0 ? " bars" : " bar");
        else
        {
            int num = juce::roundToInt(whole * 256.0), den = 256;
            while (num % 2 == 0 && den > 1) { num /= 2; den /= 2; }
            text = juce::String(num) + "/" + juce::String(den);
        }
        out[(size_t) (k - 1)] = text + mark;
    }
    return out;
}

void EnvelopeEditor::renderGrid(juce::Graphics& g)
{
    auto area = getLocalBounds().toFloat();
    g.setColour(theme::bg);   // an open display: no frame, just the darker screen
    g.fillRect(area);

    // grid: a line for every division, every quarter of the cycle and the middle a bit stronger
    const int gx = gridX(), gy = gridY();
    const int strong = juce::jmax(1, gx / 4);
    const int strongY = juce::jmax(1, gy / 2);
    auto snap = [](float v) { return std::round(v); };
    auto crisp = [](float v) { return std::floor(v) + 0.5f; }; // a 1 px line on a whole pixel, not smeared over two
    for (int i = 0; i <= gx; ++i)
    {
        g.setColour(i % strong == 0 ? theme::gridMajor() : theme::gridMinor());
        auto a = toScreen((float) i / gx, 0.f), b = toScreen((float) i / gx, 1.f);
        g.drawLine(crisp(a.x), a.y, crisp(b.x), b.y, 1.f);
    }
    for (int i = 0; i <= gy; ++i)
    {
        g.setColour(i % strongY == 0 ? theme::gridMajor() : theme::gridMinor());
        auto a = toScreen(0.f, (float) i / gy), b = toScreen(1.f, (float) i / gy);
        g.drawLine(a.x, crisp(a.y), b.x, crisp(b.y), 1.f);
    }
    // the ruler under the graph: a tick per division, a longer one at each quarter
    for (int i = 0; i <= gx; ++i)
    {
        const auto p = toScreen((float) i / gx, 0.f);
        const bool quarter = i % strong == 0;
        g.setColour(quarter ? theme::sub.withAlpha(0.7f) : theme::gridMajor());
        g.fillRect(snap(p.x) - 0.5f, snap(p.y) + 3.f, 1.f, quarter ? 6.f : 3.f);
    }

    // very small note values under the graph, to find your way in the cycle (drawn at the quarters, whatever the grid is)
    const auto labels = positionLabels();
    g.setFont(fonts::mono(theme::type::axis));
    g.setColour(theme::sub);
    for (int k = 1; k <= 4; ++k)
    {
        const auto at = toScreen((float) k / 4.f, 0.f);
        // like a ruler: each value sits just beside its tick (the last one before it)
        const auto box = juce::Rectangle<float>(60.f, 10.f).withPosition(k == 4 ? at.x - 64.f : at.x + 4.f, area.getBottom() - 11.f);
        g.drawText(labels[(size_t) (k - 1)], box, k == 4 ? juce::Justification::centredRight : juce::Justification::centredLeft, false);
    }
}

// The input signal is drawn faint and the output (input x the gain the plugin really applies) on top of it, so the
// ducking is visible on the audio itself. Single tab: neutral input, accent-coloured output. Multiband: the band's colour.
void EnvelopeEditor::drawWaveforms(juce::Graphics& g)
{
    constexpr float outputStrength = 0.82f; // clearly visible, but behind the curve you edit
    const float waveOpacity = proc.apvts.getRawParameterValue("waveOpacity")->load();
    if (waveOpacity < 0.01f) return;
    const bool wantCombined = proc.showCombined.load(std::memory_order_relaxed);
    if (wantCombined && proc.sidechainActive.load())
    {
        drawCombined(g, waveOpacity);
        return;
    }
    if (wantCombined) drawViewLabel(g, "Kick + output needs a kick in the sidechain");
    const auto in = slot > 0 ? theme::bandColour(slot - 1) : (theme::dark ? juce::Colours::white : juce::Colours::black);
    const auto out = slot > 0 ? theme::bandColour(slot - 1) : theme::accent;
    const auto& mnArr = slot > 0 ? proc.bwMin[(size_t) slot - 1] : proc.waveMin;
    const auto& mxArr = slot > 0 ? proc.bwMax[(size_t) slot - 1] : proc.waveMax;

    fillWavePath(g, mnArr, mxArr, nullptr, in.withAlpha(waveOpacity * 0.30f));
    juce::FillType outFill(out.withAlpha(waveOpacity * outputStrength));
    if (slot == 0) rainbowFill(waveOpacity * outputStrength, outFill); // single tab: rainbow; the multiband tab keeps its band colours
    if (const float volume = bandVolumeGain(); volume != 1.f) // what the plugin lets through: the band's volume counts too
    {
        float scaled[FreeLfoProcessor::waveBins];
        for (int i = 0; i < FreeLfoProcessor::waveBins; ++i) scaled[i] = outGain[i] * volume;
        fillWavePath(g, mnArr, mxArr, scaled, outFill);
    }
    else
        fillWavePath(g, mnArr, mxArr, outGain, outFill);

    if (proc.sidechainActive.load())
    {
        // The sidechain signal (the kick routed in from another channel), and where it fights with the output
        const auto& partMn = slot > 0 ? proc.bandScMin[(size_t) slot - 1] : proc.scMin;
        const auto& partMx = slot > 0 ? proc.bandScMax[(size_t) slot - 1] : proc.scMax;
        // gold: both loud (always compared band with band). Red: the finished output and the kick cancel.
        bool cancelling[FreeLfoProcessor::waveBins];
        const bool anyCancel = findCancel(cancelling);
        const bool noKick = proc.hideKick.load(std::memory_order_relaxed); // no outline and no overlap; the red warning has its own switch
        if (! noKick) drawOverlap(g, mnArr, mxArr, partMn, partMx, cancelling, waveOpacity);
        if (anyCancel)
            hatch(g, cancelling, theme::levelOver.withAlpha(0.2f * juce::jmax(0.3f, waveOpacity)),
                  theme::levelOver.withAlpha(0.8f * juce::jmax(0.4f, waveOpacity)));
        if (noKick) return;

        // In Multiband the outline is the band's part of the kick, or the whole kick if asked for
        const bool whole = slot > 0 && proc.showFullKick.load(std::memory_order_relaxed);
        const auto& scMn = whole ? proc.fullScMin[(size_t) slot - 1] : partMn;
        const auto& scMx = whole ? proc.fullScMax[(size_t) slot - 1] : partMx;

        constexpr int bins = FreeLfoProcessor::waveBins;
        juce::Path w;
        for (int i = 0; i < bins; ++i)
        {
            const float mx = juce::jlimit(-1.f, 1.f, scMx[(size_t) i].load(std::memory_order_relaxed));
            auto p = toScreen((float) i / (bins - 1), 0.5f + 0.5f * mx);
            if (i == 0) w.startNewSubPath(p); else w.lineTo(p);
        }
        for (int i = bins - 1; i >= 0; --i)
        {
            const float mn = juce::jlimit(-1.f, 1.f, scMn[(size_t) i].load(std::memory_order_relaxed));
            w.lineTo(toScreen((float) i / (bins - 1), 0.5f + 0.5f * mn));
        }
        w.closeSubPath();
        // Where the kick is silent the outline would be a flat line across the graph: it fades out there instead. Judged on
        // the loudest slice within about a swing to each side, so the kick's own zero crossings don't count as silence
        float strength[bins];
        {
            float level[bins], near[bins], peak = 0.f;
            for (int i = 0; i < bins; ++i)
            {
                level[i] = juce::jmax(std::abs(scMn[(size_t) i].load(std::memory_order_relaxed)), std::abs(scMx[(size_t) i].load(std::memory_order_relaxed)));
                peak = juce::jmax(peak, level[i]);
            }
            const int radius = overlap::radiusFor(cycleSecs());
            // gone below about a pixel's swing, fully there from a few pixels; lower for a kick that is sent in quietly
            const float gone = juce::jmin(0.008f, 0.03f * peak), full = juce::jmax(gone + 1e-6f, juce::jmin(0.035f, 0.12f * peak));
            for (int i = 0; i < bins; ++i)
            {
                float loud = 0.f;
                for (int k = juce::jmax(0, i - radius); k <= juce::jmin(bins - 1, i + radius); ++k) loud = juce::jmax(loud, level[k]);
                const float t = juce::jlimit(0.f, 1.f, (loud - gone) / (full - gone));
                near[i] = t * t * (3.f - 2.f * t);
            }
            for (int i = 0; i < bins; ++i) // and eased, so it never stops with an edge
            {
                float sum = 0.f;
                for (int k = -radius; k <= radius; ++k) sum += near[juce::jlimit(0, bins - 1, i + k)];
                strength[i] = sum / (float) (2 * radius + 1);
            }
        }
        const float left = toScreen(0.f, 0.5f).x, right = toScreen(1.f, 0.5f).x;
        auto faded = [&](juce::Colour colour) {
            // (spelled out from the class: Microsoft's compiler won't take the local constant as one in here)
            static constexpr int stops = 128;
            static constexpr int per = FreeLfoProcessor::waveBins / stops;
            auto at = [&](int k) { return colour.withMultipliedAlpha(strength[juce::jlimit(0, FreeLfoProcessor::waveBins - 1, k * per)]); };
            juce::ColourGradient gradient(at(0), left, 0.f, colour.withMultipliedAlpha(strength[bins - 1]), right, 0.f, false);
            for (int k = 1; k < stops; ++k) gradient.addColour((double) k / stops, at(k));
            return gradient;
        };

        // A contrasting halo (dark on the dark theme, light on the light one), a see-through fill so the scope underneath still
        // shows, and a bright line on top: the kick stays readable over the rainbow and the grey input.
        g.setGradientFill(faded((theme::dark ? juce::Colours::black : juce::Colours::white).withAlpha(0.55f * juce::jmax(0.3f, waveOpacity))));
        g.strokePath(w, juce::PathStrokeType(4.f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        g.setGradientFill(faded(theme::amber.withAlpha(waveOpacity * 0.5f)));
        g.fillPath(w);
        g.setGradientFill(faded(theme::amber.brighter(theme::dark ? 0.35f : 0.f).withAlpha(juce::jmin(1.f, waveOpacity + 0.2f))));
        g.strokePath(w, juce::PathStrokeType(1.7f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }
}

// "Kick + output": the two added together, alone on the graph, always at the same scale as everything else (a view that
// resized itself to the loudest slice would bounce from cycle to cycle). A sum can pass full scale, where the graph ends:
// it is cut off there, and drawOverEdges marks where.
void EnvelopeEditor::drawCombined(juce::Graphics& g, float opacity)
{
    const auto& mn = proc.mixMin[(size_t) slot];
    const auto& mx = proc.mixMax[(size_t) slot];
    // coloured like the output usually is: the band's colour, or in Full Band the rainbow (by the incoming sound's pitch)
    juce::FillType fill((slot > 0 ? theme::bandColour(slot - 1) : theme::accent).withAlpha(opacity * 0.9f));
    if (slot == 0) rainbowFill(opacity * 0.9f, fill);
    bool cancelling[FreeLfoProcessor::waveBins];
    if (findCancel(cancelling)) // behind the waveform here: it is the thing being looked at
        hatch(g, cancelling, theme::levelOver.withAlpha(0.2f * juce::jmax(0.3f, opacity)),
              theme::levelOver.withAlpha(0.65f * juce::jmax(0.4f, opacity)));
    fillWavePath(g, mn, mx, nullptr, fill);
    if (const float alpha = viewLabelAlpha(); alpha > 0.f)
    {
        drawViewLabel(g, "KICK + OUTPUT", alpha);
        viewLabelDrawn = true;
    }
}

// A red line along the top of the graph over every stretch where kick + output goes past +1 (full scale), and one along
// the bottom where it goes past -1. Drawn over the curve and a little clear of its top and bottom positions, so a curve
// at 100 % or 0 % cannot hide them.
void EnvelopeEditor::drawOverEdges(juce::Graphics& g)
{
    if (! proc.showCombined.load(std::memory_order_relaxed) || ! proc.sidechainActive.load()
        || proc.apvts.getRawParameterValue("waveOpacity")->load() < 0.01f)
        return;
    constexpr int bins = FreeLfoProcessor::waveBins;
    const float top = toScreen(0.f, 1.f).y, bottom = toScreen(0.f, 0.f).y;
    g.setColour(theme::levelOver);
    // A loud stretch goes over once per swing of the wave: gaps up to a swing long (as in the overlap marker) are joined,
    // so it reads as one area rather than a row of dots
    const int join = 2 * overlap::radiusFor(cycleSecs());
    auto edge = [&](const std::array<std::atomic<float>, bins>& values, float sign, float y) {
        auto line = [&](int from, int to) {
            const float x0 = toScreen((float) from / bins, 0.f).x, x1 = toScreen((float) to / bins, 0.f).x;
            g.fillRect(x0, y, juce::jmax(6.f, x1 - x0), 3.f);
        };
        int from = -1, to = -1; // the stretch being gathered: first slice over, and one past the last
        for (int i = 0; i < bins; ++i)
        {
            if (! (sign * values[(size_t) i].load(std::memory_order_relaxed) > FreeLfoProcessor::overLevel)) continue;
            if (from >= 0 && i - to > join) { line(from, to); from = -1; }
            if (from < 0) from = i;
            to = i + 1;
        }
        if (from >= 0) line(from, to);
    };
    edge(proc.mixMax[(size_t) slot], 1.f, top - 7.f);
    edge(proc.mixMin[(size_t) slot], -1.f, bottom + 3.f);   // between the curve at 0 % and the note values
}

void EnvelopeEditor::drawViewLabel(juce::Graphics& g, const juce::String& text, float alpha)
{
    const auto plot = plotBounds();
    const auto box = juce::Rectangle<float>(plot.getX() + 5.f, plot.getBottom() - 30.f, juce::jmin(300.f, plot.getWidth() - 10.f), 15.f);
    g.setFont(fonts::mono(theme::type::axis));
    g.setColour(theme::bg.withAlpha(0.75f * alpha));
    g.fillRect(box.withWidth(juce::GlyphArrangement::getStringWidth(fonts::mono(theme::type::axis), text) + 10.f));
    g.setColour(theme::text.withAlpha(0.85f * alpha));
    g.drawText(text, box.withTrimmedLeft(5.f), juce::Justification::centredLeft, false);
}

// Where the sidechain signal (the kick) and the plugin's output are both loud at the same position in the cycle: hatched
// in the kick's colour (see Overlap.h for how "loud" is judged). Each is measured against its own peak, so it does not
// depend on levels; the output is what is left after the ducking, so a spot where the curve really ducks under the kick
// is not marked. In Multiband each band is compared with the same band of the kick. Where the two cancel, the red
// hatching takes its place (see findCancel).
void EnvelopeEditor::drawOverlap(juce::Graphics& g, const std::array<std::atomic<float>, FreeLfoProcessor::waveBins>& mnArr,
                                 const std::array<std::atomic<float>, FreeLfoProcessor::waveBins>& mxArr,
                                 const std::array<std::atomic<float>, FreeLfoProcessor::waveBins>& scMn,
                                 const std::array<std::atomic<float>, FreeLfoProcessor::waveBins>& scMx, const bool* cancelling, float opacity)
{
    constexpr int bins = FreeLfoProcessor::waveBins;
    static_assert(bins == overlap::bins, "the marker works on the scope's slices");
    float kick[bins], sound[bins];
    for (int i = 0; i < bins; ++i)
    {
        kick[i] = juce::jmax(std::abs(scMn[(size_t) i].load(std::memory_order_relaxed)), std::abs(scMx[(size_t) i].load(std::memory_order_relaxed)));
        sound[i] = juce::jmax(std::abs(mnArr[(size_t) i].load(std::memory_order_relaxed)), std::abs(mxArr[(size_t) i].load(std::memory_order_relaxed)));
    }
    bool marked[bins];
    if (! overlap::mark(kick, sound, outGain, cycleSecs(), marked)) return;
    for (int i = 0; i < bins; ++i) marked[i] = marked[i] && ! cancelling[i];   // red takes over from gold
    const auto ink = theme::dark ? juce::Colours::white : juce::Colours::black;
    hatch(g, marked, theme::amber.withAlpha(0.14f * juce::jmax(0.3f, opacity)), ink.withAlpha(0.28f * juce::jmax(0.4f, opacity)));
}

bool EnvelopeEditor::findCancel(bool* marked) const
{
    constexpr int bins = FreeLfoProcessor::waveBins;
    if (! proc.showCancel.load(std::memory_order_relaxed)) // switched off: nothing is red, and the gold stays whole
    {
        std::fill(marked, marked + bins, false);
        return false;
    }
    float out[bins], kick[bins], sum[bins];
    for (int i = 0; i < bins; ++i)
    {
        out[i] = proc.mixOutPower[(size_t) slot][(size_t) i].load(std::memory_order_relaxed);
        kick[i] = proc.mixKickPower[(size_t) slot][(size_t) i].load(std::memory_order_relaxed);
        sum[i] = proc.mixSumPower[(size_t) slot][(size_t) i].load(std::memory_order_relaxed);
    }
    return overlap::markCancel(out, kick, sum, cycleSecs(), marked);
}

// Diagonal hatching over every marked stretch, the height of the graph
void EnvelopeEditor::hatch(juce::Graphics& g, const bool* marked, juce::Colour wash, juce::Colour lines)
{
    constexpr int bins = FreeLfoProcessor::waveBins;
    const float top = toScreen(0.f, 1.f).y, bottom = toScreen(0.f, 0.f).y;
    int runStart = -1;
    auto flush = [&](int endBin) {
        if (runStart < 0) return;
        const float x0 = toScreen((float) runStart / (bins - 1), 0.f).x, x1 = toScreen((float) endBin / (bins - 1), 0.f).x;
        const auto r = juce::Rectangle<float>(x0, top, juce::jmax(2.f, x1 - x0), bottom - top);
        g.setColour(wash);
        g.fillRect(r);
        g.saveState();
        g.reduceClipRegion(r.toNearestInt());
        g.setColour(lines);
        for (float x = r.getX() - r.getHeight(); x < r.getRight(); x += 7.f)   // diagonal hatching
            g.drawLine(x, r.getBottom(), x + r.getHeight(), r.getY(), 1.f);
        g.restoreState();
        runStart = -1;
    };
    for (int i = 0; i < bins; ++i)
    {
        if (marked[i]) { if (runStart < 0) runStart = i; }
        else flush(i);
    }
    flush(bins - 1);
}

void EnvelopeEditor::renderCurveLayer(juce::Graphics& g)
{
    // The other bands' curves, faint and without points, so it's clear only one band is edited at a time
    if (slot > 0)
    {
        const bool three = proc.apvts.getRawParameterValue("mbBands")->load() > 0.5f;
        for (int other = 1; other <= 3; ++other)
        {
            if (other == slot || (other == 2 && !three)) continue;
            juce::Path gp;
            const int gsteps = juce::jmax(2, getWidth());
            for (int i = 0; i <= gsteps; ++i)
            {
                const auto p = toScreen((float) i / gsteps, ghost[other - 1].evaluate(juce::jmin((float) i / gsteps, 0.999999f)));
                if (i == 0) gp.startNewSubPath(p); else gp.lineTo(p);
            }
            gp.lineTo(toScreen(1.f, ghost[other - 1].points.back().y));
            g.setColour(theme::bandColour(other - 1).withAlpha(0.38f));
            g.strokePath(gp, juce::PathStrokeType(2.f, juce::PathStrokeType::curved));
        }
    }

    // curve
    juce::Path line, fill;
    const int steps = juce::jmax(2, (int) getWidth());
    for (int i = 0; i <= steps; ++i)
    {
        auto p = toScreen((float) i / steps, env.evaluate(juce::jmin((float) i / steps, 0.999999f)));
        if (i == 0) { line.startNewSubPath(p); fill.startNewSubPath(toScreen(0.f, 0.f)); fill.lineTo(p); }
        else { line.lineTo(p); fill.lineTo(p); }
    }
    // The samples stop just short of x = 1 (evaluate(1) wraps around to the start), which hides a very steep
    // last edge: close the line on the real end point instead.
    {
        const auto end = toScreen(1.f, env.points.back().y);
        line.lineTo(end);
        fill.lineTo(end);
    }
    fill.lineTo(toScreen(1.f, 0.f));
    fill.closeSubPath();
    // Under the curve: a vertical gradient that fades from the curve colour at the top to almost nothing at the bottom
    const auto curveColour = mainColour();
    {
        const float yTop = toScreen(0.f, 1.f).y, yBottom = toScreen(0.f, 0.f).y;
        const float strength = slot == 0 ? 0.45f : 0.85f; // the neutral Single curve needs less fill than a coloured one
        juce::ignoreUnused(yTop, yBottom);
        g.setColour(curveColour.withAlpha(0.13f * strength)); // a flat, faint fill: the area the sound passes through
        g.fillPath(fill);
    }
    // A contrasting halo under the line (dark on the dark theme, light on the light one) so the curve stays readable
    // on top of a waveform; one faint, narrow glow for depth. All of this is cached, no per-frame cost.
    g.setColour((theme::dark ? juce::Colours::black : juce::Colours::white).withAlpha(0.65f));
    g.strokePath(line, juce::PathStrokeType(6.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    g.setColour(theme::dark && slot > 0 ? curveColour.brighter(0.2f) : curveColour);
    g.strokePath(line, juce::PathStrokeType(2.8f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    // Actual output gain: the curve after depth, smoothing and phase offset, as the audio thread will apply it.
    // Only drawn when it differs from the curve itself.
    const float depth = paramValue(0);
    const float smoothMs = paramValue(1);
    const float offset = paramValue(2);
    const bool differs = depth < 0.999f || smoothMs > 0.05f || offset > 0.0005f;
    {
        constexpr int N = FreeLfoProcessor::waveBins;
        float v[N];
        // Phase offset: at cycle position x the audio reads the curve at x + offset, so the grey line is the curve
        // slid to the left by the offset (and wrapped round)
        for (int i = 0; i < N; ++i) v[i] = env.evaluate((float) i / N + offset);

        const double dt = cycleSecs() / N;
        const float coef = smoothMs < 0.01f ? 0.f : (float) std::exp(-dt / (smoothMs * 0.001));
        float y = 1.f - depth * (1.f - v[N - 1]);
        float out[N];
        for (int pass = 0; pass < 6; ++pass) // run a few cycles so the loop settles to its steady state
            for (int i = 0; i < N; ++i)
            {
                y = coef * y + (1.f - coef) * (1.f - depth * (1.f - v[i]));
                out[i] = y;
            }
        std::copy(out, out + N, outGain);   // the waveform overlay uses the same gain

        if (differs)
        {
        juce::Path actual;
        for (int i = 0; i < N; ++i)
        {
            auto p = toScreen((float) i / (N - 1), out[i]);
            if (i == 0) actual.startNewSubPath(p); else actual.lineTo(p);
        }
        g.setColour(theme::text.withAlpha(0.3f));
        g.strokePath(actual, juce::PathStrokeType(2.f));
        }
    }

    // Bezier handles for every point, After Effects style: thin yellow line to the point, filled yellow dot
    if (bezierMode() && !controlsHidden)
    {
        const juce::Colour tangent = theme::handle;
        for (int pt = 0; pt < (int) env.points.size(); ++pt)
        {
            const auto origin = toScreen(env.points[(size_t) pt].x, env.points[(size_t) pt].y);
            for (int kind : { 1, 2 })
            {
                if (!handleVisible(pt, kind)) continue;
                const auto h = handleScreen(pt, kind);
                const bool active = dragKind == kind && pt == selected;
                g.setColour(tangent.withAlpha(0.85f));
                g.drawLine(origin.x, origin.y, h.x, h.y, 1.f);
                dropShadow(g, h, 7.f);
                g.setColour(active ? tangent.brighter(0.4f) : tangent);
                g.fillEllipse(juce::Rectangle<float>(7.f, 7.f).withCentre(h));   // small and round, as in After Effects
            }
        }
    }

    // points (the selected one is filled); all hidden after a click on empty space
    for (int i = 0; i < (int) env.points.size() && !controlsHidden; ++i)
    {
        auto p = toScreen(env.points[(size_t) i].x, env.points[(size_t) i].y);
        // a small ring (the selected point filled), with a soft shadow, so where two points nearly cover each other the
        // top one's shadow falls on the one beneath and both show
        const auto dot = juce::Rectangle<float>(9.f, 9.f).withCentre(p);
        dropShadow(g, p, 9.f);
        const bool pinned = env.points[(size_t) i].kick;   // pinned to the kick line: a yellow ring, like the line itself
        g.setColour(i == selected || pinned ? theme::handle : mainColour());
        g.fillEllipse(dot);
        if (i != selected) { g.setColour(theme::bg); g.fillEllipse(dot.reduced(pinned ? 2.6f : 2.f)); }
    }

    // Simple mode: one diamond per segment, sitting on the curve
    if (!bezierMode() && !controlsHidden)
    {
        for (int i = 0; i + 1 < (int) env.points.size(); ++i)
        {
            const auto m = env.bendHandle((size_t) i);
            const auto h = toScreen(m.first, m.second);
            juce::Path d;
            d.addQuadrilateral(h.x, h.y - 6, h.x + 6, h.y, h.x, h.y + 6, h.x - 6, h.y);
            g.setColour(theme::panel);
            g.fillPath(d);
            g.setColour(theme::text.withAlpha(dragSeg == i ? 1.f : 0.7f));
            g.strokePath(d, juce::PathStrokeType(1.5f));
        }
    }
}

// The shown band's volume as a gain factor (the single curve has none)
float EnvelopeEditor::bandVolumeGain() const
{
    if (slot == 0) return 1.f;
    return FreeLfoProcessor::volumeGain(proc.apvts.getRawParameterValue(juce::String("gain") + FreeLfoProcessor::bandSuffix(slot - 1))->load());
}

size_t EnvelopeEditor::computeKey() const
{
    size_t h = 1469598103u;
    auto mix = [&h](float f) { h = (h ^ (size_t) (juce::roundToInt(f * 10000.f) + 1000003)) * 1099511628211ull; };
    for (auto& pt : env.points) { mix(pt.x); mix(pt.y); mix(pt.inDx); mix(pt.inDy); mix(pt.outDx); mix(pt.outDy); mix(pt.bend); mix(pt.bendX); mix(pt.kick ? 1.f : 0.f); }
    mix(paramValue(0));
    mix(paramValue(1));
    mix(paramValue(2));
    mix((float) cycleSecs());
    mix(proc.apvts.getRawParameterValue("waveOpacity")->load());
    mix((float) theme::version);
    mix((float) selected); mix((float) dragKind); mix((float) dragSeg); mix(controlsHidden ? 1.f : 0.f);
    if (slot > 0)
    {
        for (const char* id : { "xLow", "xHigh", "slopeLow", "slopeHigh", "mbEngine" })
            mix(proc.apvts.getRawParameterValue(id)->load());
        mix(bandVolumeGain());   // the output waveform moves with it, audio running or not
        mix(proc.apvts.getRawParameterValue("mbBands")->load());
        for (int other = 1; other <= 3; ++other)
            if (other != slot)
                for (auto& pt : ghost[other - 1].points) { mix(pt.x); mix(pt.y); mix(pt.inDx); mix(pt.inDy); mix(pt.outDx); mix(pt.outDy); mix(pt.bend); mix(pt.bendX); }
    }
    mix(bezierMode() ? 1.f : 0.f);
    mix(proc.sidechainActive.load() ? 1.f : 0.f);
    if (proc.effectPanelOpen.load())
        for (const char* id : { "ringAmt", "ringSmooth", "ringLen", "ringSens", "spectraAmt", "spectraLen" }) mix(proc.apvts.getRawParameterValue(id)->load());
    mix(proc.effectPanelOpen.load() ? 1.f : 0.f);
    mix(slot > 0 && proc.showFullKick.load() ? 1.f : 0.f);   // a held graph must redraw when the kick view is switched
    mix(proc.hideKick.load() ? 1.f : 0.f);
    mix(proc.hidePlayhead.load() ? 1.f : 0.f);
    mix(proc.showCombined.load() ? 1.f : 0.f);
    mix(proc.showCancel.load() ? 1.f : 0.f);
    mix(proc.hideCurve.load() ? 1.f : 0.f);
    return h;
}

// Playhead position at this instant: the audio thread publishes the phase once per block, so
// extrapolate from it for smooth motion between blocks.
float EnvelopeEditor::predictedPhase() const
{
    // waiting for the next kick: the phase is standing still, so there is nothing to extrapolate
    const bool resting = proc.uiResting[(size_t) slot].load(std::memory_order_relaxed);
    const double elapsedMs = proc.scopeFrozen.load(std::memory_order_acquire) || resting ? 0.0
                             : juce::jlimit(0.0, 60.0, juce::Time::getMillisecondCounterHiRes()
                                                           - proc.uiPhaseTimeMs.load(std::memory_order_relaxed));
    const double cycle = juce::jmax(1e-3, cycleSecs());
    double ph = (slot == 0 ? proc.uiPhase.load(std::memory_order_relaxed) : proc.bandPhase[(size_t) slot - 1].load(std::memory_order_relaxed)) + elapsedMs * 0.001 / cycle;
    return (float) (ph - std::floor(ph));
}

void EnvelopeEditor::animate()
{
    const double now = juce::Time::getMillisecondCounterHiRes();

    // Copy a curve only when it changed (many times a second would otherwise copy up to three curves for nothing)
    if (dragPoint < 0 && dragKind == 0 && dragSeg < 0)
    {
        const int v = proc.envelopeVersion(slot);
        const float pin = proc.kickPosition(slot);
        if (v != seenVersion[0] || seenSlot != slot || seenPin[0] != pin) { seenPin[0] = pin; env = proc.getEnvelope(slot); seenVersion[0] = v; seenSlot = slot; }
    }
    if (slot > 0)
        for (int other = 1; other <= 3; ++other)
            if (other != slot)
            {
                const int v = proc.envelopeVersion(other);
                const float pin = proc.kickPosition(other);
                if (v != seenVersion[other] || seenPin[other] != pin) { seenPin[other] = pin; ghost[other - 1] = proc.getEnvelope(other); seenVersion[other] = v; }
            }

    // Idle = no repaint: only redraw when audio is flowing or something changed. A held graph (DAW stopped) doesn't
    // move; it is drawn once more as it freezes or lets go.
    const bool frozen = proc.scopeFrozen.load(std::memory_order_acquire);
    const bool frozenChanged = frozen != lastFrozen;
    lastFrozen = frozen;
    const unsigned blk = proc.blockCounter.load(std::memory_order_relaxed);
    const bool audioMoving = ! frozen && (blk != lastBlock || (now - proc.uiPhaseTimeMs.load(std::memory_order_relaxed)) < 60.0);
    lastBlock = blk;
    const bool noteExpired = noteDrawn && !isShowingNote(); // one more repaint to take the note away
    // the label: redrawn while it fades, and once more to take it away
    const bool labelMoving = viewLabelDrawn && viewLabelAlpha() < 1.f;
    if (labelMoving && viewLabelAlpha() <= 0.f) { viewLabelDrawn = false; viewLabelAt = -1.0; }
    const float mk = markerX();
    const bool markerChanged = mk != lastMarkerShown;
    lastMarkerShown = mk;
    if (markerChanged || noteExpired || labelMoving || audioMoving || frozenChanged || positionLabels()[3] != cachedLabels || computeKey() != curveKey || cachedGrid != gridX() || cachedTheme != theme::version) repaint();
}

// What Spectral duck and Ring mod really did to the sound, slice by slice, recorded by the audio thread: shown while the Kick FX panel is
// open, so that Length and Smooth can be set against the kick. Spectral duck is a strip near the top, as strong as the cut; Ring mod is
// the range of its gain, on the same scale as the curve.
void EnvelopeEditor::drawEffects(juce::Graphics& g)
{
    if (! proc.effectPanelOpen.load(std::memory_order_relaxed)) return;
    constexpr int bins = FreeLfoProcessor::waveBins;
    const auto b = plotBounds();
    const auto at = (size_t) slot;
    const float wide = b.getWidth() / (float) bins;
    const auto read = [](const std::atomic<float>& v) { return juce::jlimit(0.f, 1.f, v.load(std::memory_order_relaxed)); };

    if (proc.apvts.getRawParameterValue("ringAmt")->load() > 0.0005f)
    {
        const auto colour = theme::ringInk();
        juce::Path area, low;
        for (int i = 0; i < bins; ++i)
        {
            const auto p = toScreen(((float) i + 0.5f) / bins, read(proc.ringHigh[at][(size_t) i]));
            if (i == 0) area.startNewSubPath(p); else area.lineTo(p);
        }
        for (int i = bins - 1; i >= 0; --i) area.lineTo(toScreen(((float) i + 0.5f) / bins, read(proc.ringLow[at][(size_t) i])));
        area.closeSubPath();
        for (int i = 0; i < bins; ++i)
        {
            const auto p = toScreen(((float) i + 0.5f) / bins, read(proc.ringLow[at][(size_t) i]));
            if (i == 0) low.startNewSubPath(p); else low.lineTo(p);
        }
        g.setColour(colour.withAlpha(0.22f));
        g.fillPath(area);
        g.setColour(colour.withAlpha(0.9f));
        g.strokePath(low, juce::PathStrokeType(1.2f));
        g.setFont(fonts::condBold(12.f));
        g.drawText("RING MOD", juce::Rectangle<float>(b.getX() + 6.f, b.getBottom() - 18.f, 90.f, 14.f), juce::Justification::centredLeft, false);
    }

    if (proc.apvts.getRawParameterValue("spectraAmt")->load() > 0.0005f)
    {
        const auto colour = theme::spectralInk();
        const float y = b.getY() + 32.f;
        for (int i = 0; i < bins; ++i)
            if (const float v = read(proc.spectraShown[at][(size_t) i]); v > 0.01f)
            {
                g.setColour(colour.withAlpha(0.85f * v));
                g.fillRect(juce::Rectangle<float>(b.getX() + (float) i * wide, y, wide + 0.5f, 9.f));
            }
        g.setColour(colour);
        g.setFont(fonts::condBold(12.f));
        g.drawText("SPECTRAL DUCK " + juce::String(juce::roundToInt(proc.apvts.getRawParameterValue("spectraLen")->load())) + " ms",
                   juce::Rectangle<float>(b.getX() + 6.f, y + 11.f, 130.f, 14.f), juce::Justification::centredLeft, false);
    }
}

void EnvelopeEditor::paint(juce::Graphics& g)
{
    const float scale = (float) g.getInternalContext().getPhysicalPixelScaleFactor();
    const int pw = juce::roundToInt(getWidth() * scale), ph = juce::roundToInt(getHeight() * scale);

    auto rebuild = [&](juce::Image& img, auto&& draw) {
        img = juce::Image(juce::Image::ARGB, juce::jmax(1, pw), juce::jmax(1, ph), true);
        juce::Graphics ig(img);
        ig.addTransform(juce::AffineTransform::scale(scale));
        draw(ig);
    };

    const bool sizeChanged = !gridImg.isValid() || gridImg.getWidth() != pw || gridImg.getHeight() != ph;
    const auto labelNow = positionLabels()[3]; // the end label changes with every rate, dotted, triplet or Hz change
    if (sizeChanged || labelNow != cachedLabels || cachedGrid != gridX() || cachedTheme != theme::version) // the grid is cached too: redraw when its lines or the theme change
    {
        rebuild(gridImg, [this](juce::Graphics& ig) { renderGrid(ig); });
        cachedGrid = gridX();
        cachedLabels = labelNow;
        cachedTheme = theme::version;
        curveKey = 0;
    }

    const size_t key = computeKey();
    if (key != curveKey || sizeChanged) { rebuild(curveImg, [this](juce::Graphics& ig) { renderCurveLayer(ig); }); curveKey = key; }

    const auto unscale = juce::AffineTransform::scale(1.f / scale);
    g.drawImageTransformed(gridImg, unscale);
    if (slot > 0) proc.refreshBandKick(slot - 1);   // the band's part of the kick, filtered without delay
    drawWaveforms(g);
    g.setColour(juce::Colours::black); // drawImage uses the current colour's alpha as the image's opacity: the scope must not dim the curve
    if (! proc.hideCurve.load()) g.drawImageTransformed(curveImg, unscale); // (still rendered: it works out the gain the waveform uses)
    drawOverEdges(g);
    drawEffects(g);

    // Sidechain trigger: where the kick lands. Left of the line is the time before the kick (the pre-duck); the handle on
    // top drags it.
    if (const float mk = markerX(); mk >= 0.f)
    {
        const auto b = plotBounds();
        const float x = toScreen(mk, 0.f).x;
        const float preMs = proc.apvts.getRawParameterValue("trigPre")->load();
        if (mk > 0.f) { g.setColour(theme::handle.withAlpha(0.07f)); g.fillRect(b.withRight(x)); }
        g.setColour(theme::handle.withAlpha(0.85f));
        for (float y = b.getY(); y < b.getBottom(); y += 7.f) g.drawLine(x, y, x, std::min(y + 3.5f, b.getBottom()), 1.f);
        juce::Path tab;
        tab.addTriangle(x - 6.f, 1.f, x + 6.f, 1.f, x, b.getY() + 1.f);
        g.fillPath(tab);
        g.setFont(fonts::cond(12.f));
        const juce::String label = preMs < 0.05f ? juce::String("KICK") : "KICK  " + juce::String(preMs, 1) + " ms ahead";
        const float w = juce::GlyphArrangement::getStringWidth(g.getCurrentFont(), label) + 4.f;
        const bool left = x + 8.f + w > b.getRight();
        g.drawText(label, juce::Rectangle<float>(w, 14.f).withPosition(left ? x - 8.f - w : x + 8.f, b.getY() + 2.f),
                   left ? juce::Justification::centredRight : juce::Justification::centredLeft, false);
        if (preMs >= 0.05f && kickIndex() < 0)   // how to pin a point to the line
        {
            g.setFont(fonts::cond(11.f));
            g.setColour(theme::handle.withAlpha(0.6f));
            const juce::String hint = "double-click the line to pin a 0% point";
            const float hw = juce::GlyphArrangement::getStringWidth(g.getCurrentFont(), hint) + 4.f;
            g.drawText(hint, juce::Rectangle<float>(hw, 13.f).withPosition(left ? x - 8.f - hw : x + 8.f, b.getY() + 15.f),
                       left ? juce::Justification::centredRight : juce::Justification::centredLeft, false);
        }
    }

    // playhead: just a thin line (nothing else is redrawn per frame)
    if (! proc.hidePlayhead.load(std::memory_order_relaxed))
    {
        const float phase = predictedPhase();
        auto top = toScreen(phase, 1.f), bottom = toScreen(phase, 0.f);
        g.setColour(theme::text.withAlpha(0.7f));
        g.drawLine(top.x, top.y, bottom.x, bottom.y, 1.f);
    }

    noteDrawn = isShowingNote();
    if (noteDrawn)
    {
        const float width = juce::jmin(470.f, (float) getWidth() - 16.f);
        const auto note = juce::Rectangle<float>(width, 26.f).withCentre({ (float) getWidth() * 0.5f, 29.f });
        g.setColour(theme::panel.withAlpha(0.96f));
        g.fillRoundedRectangle(note, 2.f);
        g.setColour(theme::amber);
        g.drawRoundedRectangle(note, 2.f, 1.2f);
        g.setColour(theme::text);
        g.setFont(fonts::regular(12.f));
        g.drawFittedText(noteText, note.reduced(6.f, 0.f).toNearestInt(), juce::Justification::centred, 2, 0.85f);
    }
}

void EnvelopeEditor::mouseMove(const juce::MouseEvent& e)
{
    setMouseCursor(markerX() >= 0.f && markerTab().contains(e.position) ? juce::MouseCursor::LeftRightResizeCursor : juce::MouseCursor::NormalCursor);
}

void EnvelopeEditor::mouseDown(const juce::MouseEvent& e)
{
    grabKeyboardFocus();
    if (markerX() >= 0.f && ! e.mods.isPopupMenu() && markerTab().contains(e.position))   // the Pre-duck handle
    {
        dragMarker = true;
        markerStartMs = proc.apvts.getRawParameterValue("trigPre")->load();
        if (auto* prm = proc.apvts.getParameter("trigPre")) prm->beginChangeGesture();
        setMarkerFrom(e.position.x);
        return;
    }
    if (proc.hideCurve.load()) // nothing that can't be seen can be edited
    {
        dragKind = 0; dragPoint = -1; dragSeg = -1; haveGestureStart = false;
        showNote("The curve is hidden. Press the eye button in the top bar to edit it.");
        return;
    }
    gestureStart = proc.captureUndoState(); haveGestureStart = true; gestureRecorded = false;
    env = proc.getEnvelope(slot);
    if (selected >= (int) env.points.size()) selected = -1;
    const auto pos = e.position;

    // With everything hidden, only a click on the curve itself brings the points and handles back
    if (controlsHidden)
    {
        dragKind = 0; dragPoint = -1; dragSeg = -1;
        if (nearCurve(pos)) controlsHidden = false;
        repaint();
        return;
    }

    const auto grabbed = e.mods.isPopupMenu() ? std::pair<int, int> { -1, 0 } : hitHandle(pos, e.mods.isAltDown());
    dragKind = grabbed.second;
    if (dragKind != 0) selected = grabbed.first; // grabbing any handle selects its point
    dragPoint = -1;

    // Mirror the opposite handle only if this point is already smooth (its two handles are collinear, or the
    // other one is still unset). A point whose handles point in different directions, e.g. right after a
    // conversion from simple mode, keeps them independent so a small nudge doesn't swing the other handle.
    mirrorDrag = false;
    if (dragKind != 0 && selected > 0 && selected < (int) env.points.size() - 1)
    {
        const auto origin = toScreen(env.points[(size_t) selected].x, env.points[(size_t) selected].y);
        const auto vo = handleScreen(selected, 2) - origin, vi = handleScreen(selected, 1) - origin;
        const float lo = vo.getDistanceFromOrigin(), li = vi.getDistanceFromOrigin();
        mirrorDrag = lo < 2.f || li < 2.f || (vo.x * vi.x + vo.y * vi.y) / (lo * li) < -0.985f; // within about 10 degrees
        const auto& sp = env.points[(size_t) selected];
        mirrorLength = dragKind == 2 ? std::hypot(sp.inDx, sp.inDy) : std::hypot(sp.outDx, sp.outDy);
    }
    dragSeg = (!e.mods.isPopupMenu() && !bezierMode()) ? hitSegment(pos) : -1;
    if (dragSeg >= 0)
        selected = -1;
    else if (dragKind == 0)
    {
        const int hit = hitPoint(pos);
        selected = hit;
        dragPoint = e.mods.isPopupMenu() ? -1 : hit;
        // a click on neither a point, a handle nor the curve hides all the controls, so the bare curve shows
        if (hit < 0 && !e.mods.isPopupMenu() && !nearCurve(pos)) controlsHidden = true;
    }
    repaint();
}

void EnvelopeEditor::mouseDrag(const juce::MouseEvent& e)
{
    if (dragMarker) { setMarkerFrom(e.position.x); return; }
    if (proc.hideCurve.load()) return;
    if (dragPoint >= 0)
    {
        auto n = toNorm(e.position);
        if (snapNow(e.mods))
        {
            n.x = std::round(n.x * gridX()) / gridX();   // exactly on the drawn grid lines
            n.y = std::round(n.y * gridY()) / gridY();
        }
        auto& pt = env.points[(size_t) dragPoint];
        pt.y = n.y;
        // the first and last points always share one height (no click where the loop wraps), so they move together
        if (dragPoint == 0) env.points.back().y = n.y;
        else if (dragPoint == (int) env.points.size() - 1) env.points.front().y = n.y;
        if (dragPoint > 0 && dragPoint < (int) env.points.size() - 1)
        {
            const float lo = env.points[(size_t) dragPoint - 1].x + 0.002f;
            const float hi = env.points[(size_t) dragPoint + 1].x - 0.002f;
            if (! pt.kick) pt.x = juce::jlimit(lo, hi, n.x);   // a pinned point stays on the kick line: only its height moves
        }
        commit();
        repaint();
    }
    else if (dragSeg >= 0)
    {
        // Simple mode: the diamond sits on the curve; the segment bends through wherever it's dropped.
        const auto n = toNorm(e.position);
        env.bendSegmentThrough((size_t) dragSeg, n.x, n.y);
        commit();
        repaint();
    }
    else if (dragKind != 0 && selected >= 0)
    {
        auto& p = env.points[(size_t) selected];
        auto n = toNorm(e.position);
        // Holding Option / Alt or Ctrl snaps the handle's tip to the grid lines (the Snap switch reverses that)
        if (snapHandleNow(e.mods))
        {
            n.x = std::round(n.x * gridX()) / gridX();
            n.y = std::round(n.y * gridY()) / gridY();
        }

        // Offsets are kept relative to the point; x is limited to the neighbouring segment.
        float dx = n.x - p.x, dy = n.y - p.y;
        if (dragKind == 2)
        {
            dx = juce::jlimit(0.f, env.points[(size_t) selected + 1].x - p.x, dx);
            p.outDx = dx; p.outDy = dy;
        }
        else
        {
            dx = juce::jlimit(p.x - env.points[(size_t) selected - 1].x > 0.f
                                  ? -(p.x - env.points[(size_t) selected - 1].x) : 0.f, 0.f, dx);
            p.inDx = dx; p.inDy = dy;
        }

        // Smooth points: the opposite handle mirrors this one's direction (keeps its length).
        // Hold Shift to break the handles apart.
        const bool interior = selected > 0 && selected < (int) env.points.size() - 1;
        const bool mirror = interior && mirrorDrag && !e.mods.isShiftDown();
        if (mirror) env.mirrorHandle((size_t) selected, dragKind == 2, mirrorLength);

        // Handles and the simple-mode bend are two ways to shape the same segment: using one clears the other
        const int draggedSeg = dragKind == 2 ? selected : selected - 1;
        const int otherSeg = dragKind == 2 ? selected - 1 : selected;
        auto clearBend = [this](int seg) {
            if (seg >= 0 && seg + 1 < (int) env.points.size()) { env.points[(size_t) seg].bend = 0.f; env.points[(size_t) seg].bendX = 0.5f; }
        };
        clearBend(draggedSeg);
        if (mirror) clearBend(otherSeg);

        commit();
        repaint();
    }
}

void EnvelopeEditor::mouseUp(const juce::MouseEvent&)
{
    if (dragMarker)
    {
        dragMarker = false;
        if (auto* prm = proc.apvts.getParameter("trigPre")) prm->endChangeGesture();
        if (std::fabs(proc.apvts.getRawParameterValue("trigPre")->load() - markerStartMs) > 1e-4f)
        {   // one undo step for the whole drag
            auto before = proc.captureUndoState();
            before.preMs = markerStartMs;
            proc.pushUndo(std::move(before));
        }
        repaint();
        return;
    }
    haveGestureStart = false; gestureRecorded = false; dragPoint = -1; dragKind = 0; dragSeg = -1; repaint();
}

void EnvelopeEditor::mouseDoubleClick(const juce::MouseEvent& e)
{
    if (markerX() >= 0.f && markerTab().contains(e.position))   // double-click the Pre-duck handle: back to none
    {
        if (auto* prm = proc.apvts.getParameter("trigPre"))
        {
            const float was = proc.apvts.getRawParameterValue("trigPre")->load();
            prm->beginChangeGesture(); prm->setValueNotifyingHost(prm->getDefaultValue()); prm->endChangeGesture();
            if (std::fabs(proc.apvts.getRawParameterValue("trigPre")->load() - was) > 1e-4f)
            {
                auto before = proc.captureUndoState();
                before.preMs = was;
                proc.pushUndo(std::move(before));
            }
        }
        repaint();
        return;
    }
    if (proc.hideCurve.load()) return;
    env = proc.getEnvelope(slot);
    const int hit = hitPoint(e.position);
    const int seg = bezierMode() ? -1 : hitSegment(e.position);

    // Double-click a handle: join the point's two handles again. The clicked one stays, the other lines up with it,
    // and one that had become too short to see comes back.
    // A short handle sits within reach of its point, so it only counts when the click is nearer the handle.
    const auto handle = controlsHidden ? std::pair<int, int> { -1, 0 } : hitHandle(e.position);
    if (handle.first >= 0
        && (hit < 0 || handleScreen(handle.first, handle.second).getDistanceFrom(e.position)
                           < toScreen(env.points[(size_t) hit].x, env.points[(size_t) hit].y).getDistanceFrom(e.position)))
    {
        const int i = handle.first;
        selected = i;
        if (i > 0 && i < (int) env.points.size() - 1) // the first and last points only have one handle
        {
            const auto before = env.serialize();
            // A handle that short hides under its point: bring it back at the clicked one's length, not its own
            const bool keepOut = handle.second == 2;
            const auto origin = toScreen(env.points[(size_t) i].x, env.points[(size_t) i].y);
            auto hidden = [&] { return handleScreen(i, keepOut ? 1 : 2).getDistanceFrom(origin) < hiddenHandle; };
            const bool wasHidden = hidden();
            env.rejoinHandles((size_t) i, keepOut, wasHidden);
            if (wasHidden && hidden())
            {   // a neighbour so close that no handle fits in line: the standard one, a third of the way to it, can be seen
                auto& p = env.points[(size_t) i];
                (keepOut ? p.inDx : p.outDx) = 0.f;
                (keepOut ? p.inDy : p.outDy) = 0.f;
            }
            for (int s : { i - 1, i }) { env.points[(size_t) s].bend = 0.f; env.points[(size_t) s].bendX = 0.5f; }
            if (env.serialize() != before) commit(); // nothing to undo if they were already joined
        }
        repaint();
        return;
    }

    // Adds a point at n (a double-click on empty space, or on the kick line for a point pinned to it). False: nothing added.
    auto addPointAt = [&](juce::Point<float> n, bool pinned) -> bool {
        if (n.x <= 0.f || n.x >= 1.f) return false;
        if (env.points.size() >= Envelope::maxPoints) // full: say so, and leave the curve and the undo history alone
        {
            showNote(limitNoteText());
            return false;
        }
        env.points.push_back({ n.x, n.y });
        env.normalize();
        controlsHidden = false;
        for (int i = 0; i < (int) env.points.size(); ++i)
            if (env.points[(size_t) i].x == n.x && env.points[(size_t) i].y == n.y) selected = i;

        // A new point starts smooth, with its handles spread out to either side along the direction between its
        // neighbours (as in After Effects), so the point itself can be grabbed instead of two handles stacked on it.
        if (bezierMode() && selected > 0 && selected < (int) env.points.size() - 1)
        {
            auto& q = env.points[(size_t) selected];
            const auto& prev = env.points[(size_t) selected - 1];
            const auto& next = env.points[(size_t) selected + 1];
            const float run = next.x - prev.x;
            const float slope = run > 1e-4f ? (next.y - prev.y) / run : 0.f;

            auto fit = [&q](float dx, float dy) { // shrink along its own direction if it would leave 0..1
                float k = 1.f;
                if (dy > 0.f && q.y + dy > 1.f) k = (1.f - q.y) / dy;
                if (dy < 0.f && q.y + dy < 0.f) k = (0.f - q.y) / dy;
                return std::pair<float, float> { dx * k, dy * k };
            };
            // a third of the way to each neighbour, but never shorter than ~28 px (unless the neighbour is closer than that),
            // so the handles stay clearly apart from the point even when it is placed right next to another one
            const float minDx = 28.f / juce::jmax(1.f, (float) getWidth() - 20.f);
            const float dr = juce::jmax((next.x - q.x) / 3.f, juce::jmin(next.x - q.x, minDx));
            const float dl = juce::jmax((q.x - prev.x) / 3.f, juce::jmin(q.x - prev.x, minDx));
            const auto o = fit(dr, slope * dr), i = fit(-dl, -slope * dl);
            q.outDx = o.first; q.outDy = o.second;
            q.inDx = i.first;  q.inDy = i.second;
        }
        if (pinned && selected >= 0) env.points[(size_t) selected].kick = true;
        return true;
    };

    // Double-click the kick line: pin a point to it at 0%, so the curve is at 0% exactly when the kick lands. It follows
    // the line from then on (see FreeLfoProcessor::kickPosition).
    if (hit < 0 && handle.first < 0 && onMarkerLine(e.position))
    {
        const float mk = markerX();
        if (kickIndex() >= 0) { showNote("A point is already pinned to the kick line. Double-click it to remove it."); return; }
        if (mk < 0.002f || mk > 0.998f) { showNote("Drag the handle on the kick line to the right first: the point is pinned to where the kick lands."); return; }
        if (! addPointAt({ mk, 0.f }, true)) return;
        commit();
        repaint();
        return;
    }

    if (hit < 0 && seg >= 0)
    {
        // Simple mode: double-click a diamond to straighten that segment
        auto& a = env.points[(size_t) seg];
        auto& b = env.points[(size_t) seg + 1];
        a.outDx = a.outDy = b.inDx = b.inDy = 0.f;
        a.bend = 0.f; a.bendX = 0.5f;
    }
    else if (hit > 0 && hit < (int) env.points.size() - 1)
    {
        // Double-click a point: delete it (the first and last points are fixed)
        env.points.erase(env.points.begin() + hit);
        selected = -1;
    }
    else if (hit >= 0)
    {
        // Double-click the first / last point: toggle "easy ease" (flat tangents). Again: back to a straight line.
        auto& p = env.points[(size_t) hit];
        if (hit > 0) { env.points[(size_t) hit - 1].bend = 0.f; env.points[(size_t) hit - 1].bendX = 0.5f; }
        if (hit + 1 < (int) env.points.size()) { p.bend = 0.f; p.bendX = 0.5f; }
        const bool hasAny = std::fabs(p.inDx) + std::fabs(p.inDy) + std::fabs(p.outDx) + std::fabs(p.outDy) > 1e-4f;
        if (hasAny)
            p.inDx = p.inDy = p.outDx = p.outDy = 0.f;
        else
        {
            if (hit > 0) p.inDx = -(p.x - env.points[(size_t) hit - 1].x) / 3.f;
            if (hit + 1 < (int) env.points.size()) p.outDx = (env.points[(size_t) hit + 1].x - p.x) / 3.f;
        }
        selected = hit;
    }
    else
    {
        auto n = toNorm(e.position);
        if (snapNow(e.mods)) n.x = std::round(n.x * gridX()) / gridX();
        if (! addPointAt(n, false)) return;
    }
    commit();
    repaint();
}


bool EnvelopeEditor::keyPressed(const juce::KeyPress& k)
{
    const auto m = k.getModifiers();
    const int c = k.getKeyCode();
    const bool z = c == 'z' || c == 'Z', y = c == 'y' || c == 'Y';
    if (!m.isCommandDown() && !m.isCtrlDown()) return false;
    if ((z && m.isShiftDown()) || y) return proc.redo();
    if (z) return proc.undo();
    return false;
}
