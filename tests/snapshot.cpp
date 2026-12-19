// Renders the editor to PNG files without a screen, so the UI can be checked headlessly.
// Build: cmake -B build -DFREELFO_BENCH=ON && cmake --build build --target LfoSnap
// Run:   build/LfoSnap_artefacts/Release/LfoSnap <output-dir>
#include "../Source/PluginProcessor.h"
#include "../Source/PluginEditor.h"
#include "../Source/LevelMeter.h"
#include "../Source/Presets.h"
#include "../Source/PresetMenu.h"
#include "fake_host.h"
#include <cstdio>

static void setParam(FreeLfoProcessor& p, const char* id, float plain)
{
    auto* prm = p.apvts.getParameter(id);
    prm->setValueNotifyingHost(prm->convertTo0to1(plain));
}

static void save(const juce::Image& img, const juce::File& f)
{
    f.deleteFile();
    juce::FileOutputStream out(f);
    juce::PNGImageFormat().writeImageToStream(img, out);
    std::printf("wrote %s\n", f.getFullPathName().toRawUTF8());
}


// Drives an EnvelopeEditor with synthetic mouse events (headless).
struct MouseDriver
{
    EnvelopeEditor& ed;
    juce::MouseInputSource src = juce::Desktop::getInstance().getMainMouseSource();
    juce::Point<float> downPos;
    juce::Time downTime = juce::Time::getCurrentTime();

    juce::MouseEvent make(juce::Point<float> pos, bool dragged, juce::ModifierKeys mods = {})
    {
        return juce::MouseEvent(src, pos, mods, 1.f, 0.f, 0.f, 0.f, 0.f, &ed, &ed, juce::Time::getCurrentTime(),
                                downPos, downTime, 1, dragged);
    }
    void down(juce::Point<float> pos) { downPos = pos; ed.mouseDown(make(pos, false, juce::ModifierKeys::leftButtonModifier)); }
    void drag(juce::Point<float> pos) { ed.mouseDrag(make(pos, true, juce::ModifierKeys::leftButtonModifier)); }
    void dragCtrl(juce::Point<float> pos) { ed.mouseDrag(make(pos, true, juce::ModifierKeys::leftButtonModifier | juce::ModifierKeys::ctrlModifier)); }
    void dragAlt(juce::Point<float> pos) { ed.mouseDrag(make(pos, true, juce::ModifierKeys::leftButtonModifier | juce::ModifierKeys::altModifier)); }
    void up(juce::Point<float> pos) { ed.mouseUp(make(pos, true)); }
};

static float curveDifference(const Envelope& a, const Envelope& b, float from, float to)
{
    float worst = 0.f;
    for (int i = 0; i <= 200; ++i)
    {
        const float x = from + (to - from) * (float) i / 200.f;
        worst = std::max(worst, std::fabs(a.evaluate(x) - b.evaluate(x)));
    }
    return worst;
}

// The reported flow: finish a curve in simple mode, switch to Bezier handles, edit the left handle, then nudge
// the right handle slightly. The nudge must not swing the shape of the curve you just made.
static bool handleNudgeRegression()
{
    FreeLfoProcessor p;
    p.setRateAndBufferSizeDetails(48000.0, 512);
    p.prepareToPlay(48000.0, 512);
    EnvelopeEditor ed(p, 0);
    ed.setBounds(0, 0, 800, 400);
    auto toScreen = [](float x, float y) { return juce::Point<float>(10.f + x * 780.f, 386.f - y * 376.f); };

    Envelope e; e.points = { { 0.f, 0.f }, { 0.5f, 1.f }, { 1.f, 1.f } };
    e.bendSegmentThrough(0, 0.37f, 0.17f);              // "final edit in simple mode"
    p.setEnvelope(e, 0);
    p.convertCurveMode(true);                            // switch to Bezier handles: converted
    auto* bez = p.apvts.getParameter("bezier");
    bez->setValueNotifyingHost(1.f);

    MouseDriver m { ed };
    const auto top = toScreen(0.5f, 1.f);
    m.down(top); m.up(top);                              // select the peak point: its handles appear

    // left (in) handle: grab it where it is drawn and move it
    auto env0 = p.getEnvelope(0);
    const auto inH = env0.inHandle(1);
    const auto inScreen = toScreen(inH.first, inH.second);
    m.down(inScreen); m.drag(inScreen + juce::Point<float>(30.f, 25.f)); m.up(inScreen + juce::Point<float>(30.f, 25.f));
    const auto afterLeft = p.getEnvelope(0);

    // right (out) handle: grab where it's drawn and nudge by a few pixels
    const auto outH = afterLeft.outHandle(1);
    const auto outScreen = toScreen(outH.first, outH.second);
    m.down(outScreen); m.drag(outScreen + juce::Point<float>(6.f, 0.f)); m.up(outScreen + juce::Point<float>(6.f, 0.f));
    const auto afterRight = p.getEnvelope(0);

    const float change = curveDifference(afterLeft, afterRight, 0.f, 0.5f);
    std::printf("handle nudge regression: left-of-peak curve changed by %.4f (must stay tiny)\n", change);
    return change < 0.02f;
}

// A smooth point at 100% or 0%: nudging one handle into the graph (the other one would have to leave it) must leave
// the other handle lying flat at its own length, not wear it away bit by bit and then jump back.
static bool edgeHandleRegression(const juce::File& dir)
{
    bool ok = true;
    for (const float level : { 1.f, 0.f })
        for (const bool dragOut : { false, true })
        {
            FreeLfoProcessor p;
            p.setRateAndBufferSizeDetails(48000.0, 512);
            p.prepareToPlay(48000.0, 512);
            EnvelopeEditor ed(p, 0);
            ed.setBounds(0, 0, 800, 400);
            auto toScreen = [](float x, float y) { return juce::Point<float>(10.f + x * 780.f, 386.f - y * 376.f); };

            Envelope e; e.points = { { 0.f, 0.5f }, { 0.5f, level, -0.2f, 0.f, 0.15f, 0.f }, { 1.f, 0.5f } };
            p.setEnvelope(e, 0);
            p.apvts.getParameter("bezier")->setValueNotifyingHost(1.f);

            MouseDriver m { ed };
            const auto point = toScreen(0.5f, level);
            m.down(point); m.up(point);

            const auto start = toScreen(dragOut ? 0.65f : 0.3f, level);
            const float into = level > 0.5f ? 1.f : -1.f; // screen direction that leads into the graph
            const float length = dragOut ? 0.2f : 0.15f;  // of the handle that isn't being dragged
            m.down(start);
            float worst = 0.f;
            for (int i = 1; i <= 240; ++i) // 120 one-pixel nudges into the graph, then back
            {
                m.drag(start + juce::Point<float>(0.f, into * (float) (i <= 120 ? i : 240 - i)));
                const auto pt = p.getEnvelope(0).points[1];
                const float ox = dragOut ? pt.inDx : pt.outDx, oy = dragOut ? pt.inDy : pt.outDy;
                worst = std::max(worst, std::max(std::fabs(std::hypot(ox, oy) - length), std::fabs(oy)));
                if (i == 120)
                    save(ed.createComponentSnapshot(ed.getLocalBounds(), true, 2.f),
                         dir.getChildFile(juce::String("handle_edge_") + (level > 0.5f ? "100" : "0") + (dragOut ? "_right_dragged.png" : "_left_dragged.png")));
            }
            m.up(start);
            std::printf("handle at %3.0f%% regression, %s dragged: other handle strayed by %.6f (must stay tiny)\n",
                        level * 100.f, dragOut ? "right" : "left ", worst);
            ok = ok && worst < 1e-4f;
        }
    return ok;
}

// Handles pulled apart: double-clicking one joins them again (it stays, the other lines up), and from then on a normal
// drag moves both. The points must all survive, and one undo takes the rejoin back.
static bool rejoinHandleRegression()
{
    bool ok = true;
    for (const bool clickOut : { false, true })
    {
        FreeLfoProcessor p;
        p.setRateAndBufferSizeDetails(48000.0, 512);
        p.prepareToPlay(48000.0, 512);
        EnvelopeEditor ed(p, 0);
        ed.setBounds(0, 0, 800, 400);
        auto toScreen = [](float x, float y) { return juce::Point<float>(10.f + x * 780.f, 386.f - y * 376.f); };

        Envelope e; e.points = { { 0.f, 0.f }, { 0.5f, 0.5f, -0.15f, -0.2f, 0.15f, 0.f }, { 1.f, 0.f } };
        p.setEnvelope(e, 0);
        p.apvts.getParameter("bezier")->setValueNotifyingHost(1.f);

        // how far from "exactly opposite" the two handles are (0 = in line)
        auto bent = [&] {
            const auto q = p.getEnvelope(0).points[1];
            const float c = (q.inDx * q.outDx + q.inDy * q.outDy) / (std::hypot(q.inDx, q.inDy) * std::hypot(q.outDx, q.outDy));
            return 1.f + c;
        };
        MouseDriver m { ed };
        const auto h = clickOut ? p.getEnvelope(0).outHandle(1) : p.getEnvelope(0).inHandle(1);
        const auto at = toScreen(h.first, h.second);
        const auto before = p.getEnvelope(0).serialize();
        m.down(at); m.up(at); m.down(at);
        ed.mouseDoubleClick(m.make(at, false, juce::ModifierKeys::leftButtonModifier));
        m.up(at);
        const auto joined = p.getEnvelope(0);
        const auto k = clickOut ? joined.outHandle(1) : joined.inHandle(1);
        bool good = joined.points.size() == 3 && bent() < 1e-4f
                    && std::fabs(k.first - h.first) < 1e-5f && std::fabs(k.second - h.second) < 1e-5f;

        // an ordinary drag now carries the other handle along
        const auto otherBefore = clickOut ? joined.inHandle(1) : joined.outHandle(1);
        m.down(at); m.drag(at + juce::Point<float>(0.f, -30.f)); m.up(at + juce::Point<float>(0.f, -30.f));
        const auto moved = clickOut ? p.getEnvelope(0).inHandle(1) : p.getEnvelope(0).outHandle(1);
        good = good && bent() < 1e-4f && std::fabs(moved.second - otherBefore.second) > 0.02f;

        p.undo(); p.undo();
        good = good && p.getEnvelope(0).serialize() == before;
        std::printf("rejoin by double-clicking the %s handle: %s\n", clickOut ? "right" : "left ", good ? "ok" : "FAILED");
        ok = ok && good;
    }
    return ok;
}

// A handle too short to be seen comes back when the other one is double-clicked: on either side, and also beside a
// neighbour so close that nothing fits in line.
static bool hiddenHandleRegression()
{
    bool ok = true;
    struct Case { const char* name; Envelope curve; bool clickOut; };
    auto make = [](std::vector<EnvPoint> points) { Envelope e; e.points = std::move(points); return e; };
    const Case cases[] = {
        { "left handle shrunk onto the point", make({ { 0.f, 0.f }, { 0.5f, 0.8f, -0.004f, -0.004f, 0.15f, -0.02f }, { 1.f, 0.5f } }), true },
        { "right handle shrunk onto the point", make({ { 0.f, 0.f }, { 0.5f, 0.8f, -0.15f, -0.1f, 0.003f, 0.f }, { 1.f, 0.5f } }), false },
        { "left handle shrunk, point at 100%", make({ { 0.f, 0.f }, { 0.5f, 1.f, 0.f, -0.002f, 0.15f, -0.1f }, { 1.f, 0.5f } }), true },
        { "no room: neighbour right beside it", make({ { 0.f, 0.f }, { 0.495f, 0.2f }, { 0.5f, 0.8f, -0.002f, -0.002f, 0.15f, 0.f }, { 1.f, 0.5f } }), true },
    };
    for (const auto& c : cases)
    {
        FreeLfoProcessor p;
        p.setRateAndBufferSizeDetails(48000.0, 512);
        p.prepareToPlay(48000.0, 512);
        EnvelopeEditor ed(p, 0);
        ed.setBounds(0, 0, 800, 400);
        auto toScreen = [](float x, float y) { return juce::Point<float>(10.f + x * 780.f, 386.f - y * 376.f); };
        p.setEnvelope(c.curve, 0);
        p.apvts.getParameter("bezier")->setValueNotifyingHost(1.f);

        const size_t i = c.curve.points.size() - 2;
        auto length = [&](bool out) {
            const auto e = p.getEnvelope(0);
            const auto h = out ? e.outHandle(i) : e.inHandle(i);
            return toScreen(h.first, h.second).getDistanceFrom(toScreen(e.points[i].x, e.points[i].y));
        };
        const bool startsHidden = length(! c.clickOut) < 10.f;
        const auto before = p.getEnvelope(0).serialize();
        const auto h = c.clickOut ? p.getEnvelope(0).outHandle(i) : p.getEnvelope(0).inHandle(i);
        const auto at = toScreen(h.first, h.second);
        MouseDriver m { ed };
        m.down(at); m.up(at); m.down(at);
        ed.mouseDoubleClick(m.make(at, false, juce::ModifierKeys::leftButtonModifier));
        m.up(at);
        const auto after = c.clickOut ? p.getEnvelope(0).outHandle(i) : p.getEnvelope(0).inHandle(i);
        bool good = startsHidden && p.getEnvelope(0).points.size() == c.curve.points.size() && length(! c.clickOut) >= 10.f
                    && std::fabs(after.first - h.first) < 1e-5f && std::fabs(after.second - h.second) < 1e-5f;
        p.undo();
        good = good && p.getEnvelope(0).serialize() == before;
        std::printf("hidden handle comes back, %s: %s\n", c.name, good ? "ok" : "FAILED");
        ok = ok && good;
    }
    return ok;
}

static bool viewLabelRegression()
{
    FreeLfoProcessor p;
    p.setRateAndBufferSizeDetails(48000.0, 512);
    p.prepareToPlay(48000.0, 512);
    EnvelopeEditor ed(p, 0);
    ed.setBounds(0, 0, 800, 400);
    bool ok = ed.viewLabelStrength() == 0.f; // nothing until the button is pressed
    ed.showViewLabel();
    ok = ok && ed.viewLabelStrength() == 1.f;
    juce::Thread::sleep(1800);
    ok = ok && ed.viewLabelStrength() == 1.f;
    juce::Thread::sleep(400);
    const float fading = ed.viewLabelStrength();
    ok = ok && fading > 0.f && fading < 1.f;
    juce::Thread::sleep(400);
    ok = ok && ed.viewLabelStrength() == 0.f;
    std::printf("kick + output label: holds two seconds, then fades away: %s\n", ok ? "ok" : "FAILED");
    return ok;
}

// Click empty space: points and handles hide. Click the curve: they come back.
static juce::String g_outDir;
static bool hideShowRegression()
{
    FreeLfoProcessor p;
    p.setRateAndBufferSizeDetails(48000.0, 512);
    p.prepareToPlay(48000.0, 512);
    EnvelopeEditor ed(p, 0);
    ed.setBounds(0, 0, 800, 400);
    auto toScreen = [](float x, float y) { return juce::Point<float>(10.f + x * 780.f, 386.f - y * 376.f); };
    MouseDriver m { ed };
    bool ok = true;
    auto check = [&](bool cond, const char* what) { std::printf("  %-52s %s\n", what, cond ? "ok" : "FAILED"); ok = ok && cond; };

    const auto empty = toScreen(0.9f, 0.3f);
    const auto onCurve = toScreen(0.3f, p.getEnvelope(0).evaluate(0.3f));
    const auto nearCurve = onCurve + juce::Point<float>(0.f, 5.f);
    const auto farFromCurve = toScreen(0.3f, p.getEnvelope(0).evaluate(0.3f) - 0.25f);

    std::printf("hide/show controls:\n");
    check(!ed.areControlsHidden(), "starts with controls visible");
    m.down(farFromCurve); m.up(farFromCurve);
    check(ed.areControlsHidden(), "click away from the curve hides them");
    save(ed.createComponentSnapshot(ed.getLocalBounds(), true, 1.0f), juce::File(g_outDir).getChildFile("bare_curve.png"));
    m.down(empty); m.up(empty);
    check(ed.areControlsHidden(), "another empty click keeps them hidden");
    m.down(nearCurve); m.up(nearCurve);
    check(!ed.areControlsHidden(), "click on the curve brings them back");
    m.down(onCurve); m.up(onCurve);
    check(!ed.areControlsHidden(), "clicking the curve again keeps them visible");
    const auto pt = toScreen(0.5f, 1.f);                    // the first point on the full-level plateau
    m.down(pt); m.up(pt);
    check(!ed.areControlsHidden(), "clicking a point does not hide them");
    m.down(farFromCurve); m.up(farFromCurve);
    check(ed.areControlsHidden(), "hidden again");
    m.down(farFromCurve); ed.mouseDoubleClick(m.make(farFromCurve, false)); m.up(farFromCurve);
    check(!ed.areControlsHidden() && p.getEnvelope(0).points.size() == 7, "double-click on empty space adds a point and shows them");
    return ok;
}

// A point added by double-click gets handles spread to its sides, so the point can be dragged on its own.
static bool newPointRegression()
{
    FreeLfoProcessor p;
    p.setRateAndBufferSizeDetails(48000.0, 512);
    p.prepareToPlay(48000.0, 512);
    p.apvts.getParameter("bezier")->setValueNotifyingHost(1.f);
    EnvelopeEditor ed(p, 0);
    ed.setBounds(0, 0, 800, 400);
    auto toScreen = [](float x, float y) { return juce::Point<float>(10.f + x * 780.f, 386.f - y * 376.f); };
    MouseDriver m { ed };
    bool ok = true;
    auto check = [&](bool cond, const char* what) { std::printf("  %-60s %s\n", what, cond ? "ok" : "FAILED"); ok = ok && cond; };
    std::printf("new point handles:\n");

    const auto click = toScreen(0.3f, 0.4f);
    m.down(click); ed.mouseDoubleClick(m.make(click, false)); m.up(click);
    auto e1 = p.getEnvelope(0);
    check(e1.points.size() == 7, "double-click adds a point");
    size_t qi = 0;                                           // the new point is the one at the clicked x (snapping is off by default)
    for (size_t i = 0; i < e1.points.size(); ++i) if (std::fabs(e1.points[i].x - 0.3f) < 2e-3f) qi = i;
    const auto& q = e1.points[qi];
    const auto origin = toScreen(q.x, q.y);
    const float lenOut = toScreen(q.x + q.outDx, q.y + q.outDy).getDistanceFrom(origin);
    const float lenIn = toScreen(q.x + q.inDx, q.y + q.inDy).getDistanceFrom(origin);
    std::printf("  handle lengths: out %.0f px, in %.0f px\n", lenOut, lenIn);
    check(lenOut > 20.f && lenIn > 20.f, "handles are spread well away from the point");
    check(q.outDx > 0.f && q.inDx < 0.f, "one handle on each side");
    const auto vo = toScreen(q.x + q.outDx, q.y + q.outDy) - origin, vi = toScreen(q.x + q.inDx, q.y + q.inDy) - origin;
    check((vo.x * vi.x + vo.y * vi.y) / (lenOut * lenIn) < -0.98f, "handles are smooth (opposite directions)");

    // grabbing the point drags the point only, the handles keep their offsets
    const auto before = q;
    m.down(origin); m.drag(origin + juce::Point<float>(20.f, -15.f)); m.up(origin + juce::Point<float>(20.f, -15.f));
    const auto afterDrag = p.getEnvelope(0);   // (a named copy: getEnvelope returns by value)
    const auto& moved = afterDrag.points[qi];
    std::printf("  before: x %.4f y %.4f out(%.4f,%.4f) in(%.4f,%.4f)\n  after:  x %.4f y %.4f out(%.4f,%.4f) in(%.4f,%.4f)\n",
                before.x, before.y, before.outDx, before.outDy, before.inDx, before.inDy,
                moved.x, moved.y, moved.outDx, moved.outDy, moved.inDx, moved.inDy);
    check(std::fabs(moved.y - before.y) > 0.01f, "dragging the point moves it");
    check(std::fabs(moved.outDx - before.outDx) < 1e-5f && std::fabs(moved.outDy - before.outDy) < 1e-5f
              && std::fabs(moved.inDx - before.inDx) < 1e-5f && std::fabs(moved.inDy - before.inDy) < 1e-5f,
          "...and the handles keep their offsets");
    return ok;
}

// The first and last points of the default curve show handles straight away, and they can be dragged at once.
static bool endHandleRegression()
{
    FreeLfoProcessor p;
    p.setRateAndBufferSizeDetails(48000.0, 512);
    p.prepareToPlay(48000.0, 512);
    p.apvts.getParameter("bezier")->setValueNotifyingHost(1.f);
    Envelope straight; straight.points = { { 0.f, 0.4f }, { 0.5f, 1.f }, { 1.f, 0.4f } }; // no handles set anywhere; ends share a height
    p.setEnvelope(straight, 0);
    EnvelopeEditor ed(p, 0);
    ed.setBounds(0, 0, 800, 400);
    auto toScreen = [](float x, float y) { return juce::Point<float>(10.f + x * 780.f, 386.f - y * 376.f); };
    MouseDriver m { ed };
    bool ok = true;
    auto check = [&](bool cond, const char* what) { std::printf("  %-60s %s\n", what, cond ? "ok" : "FAILED"); ok = ok && cond; };
    std::printf("end handles on an untouched curve:\n");

    const auto env0 = p.getEnvelope(0);
    const auto first = toScreen(0.f, 0.4f), last = toScreen(1.f, 0.4f);
    const auto firstOut = toScreen(env0.outHandle(0).first, env0.outHandle(0).second);
    const auto lastIn = toScreen(env0.inHandle(2).first, env0.inHandle(2).second);
    check(firstOut.getDistanceFrom(first) > 20.f, "first point has a visible handle");
    check(lastIn.getDistanceFrom(last) > 20.f, "last point has a visible handle");

    m.down(lastIn); m.drag(lastIn + juce::Point<float>(10.f, 60.f)); m.up(lastIn);
    const auto after = p.getEnvelope(0);
    check(after.points[2].inDx != 0.f || after.points[2].inDy != 0.f, "dragging the last point's handle works on the first try");
    check(std::fabs(after.points[2].x - 1.f) < 1e-6f && std::fabs(after.points[2].y - 0.4f) < 1e-6f, "...without moving the point");
    check(std::fabs(after.evaluate(0.8f) - env0.evaluate(0.8f)) > 0.02f, "...and it reshapes the curve");

    m.down(firstOut); m.drag(firstOut + juce::Point<float>(-5.f, 80.f)); m.up(firstOut);
    const auto after2 = p.getEnvelope(0);
    check(after2.points[0].outDx != 0.f || after2.points[0].outDy != 0.f, "same for the first point's handle");
    return ok;
}

// The loop's first and last points move together vertically (no click at the seam).
static bool seamRegression()
{
    FreeLfoProcessor p;
    p.setRateAndBufferSizeDetails(48000.0, 512);
    p.prepareToPlay(48000.0, 512);
    EnvelopeEditor ed(p, 0);
    ed.setBounds(0, 0, 800, 400);
    auto toScreen = [](float x, float y) { return juce::Point<float>(10.f + x * 780.f, 386.f - y * 376.f); };
    MouseDriver m { ed };
    bool ok = true;
    auto check = [&](bool cond, const char* what) { std::printf("  %-60s %s\n", what, cond ? "ok" : "FAILED"); ok = ok && cond; };
    std::printf("start and end points follow each other:\n");

    const auto start = toScreen(0.f, 0.f);
    m.down(start); m.drag(start + juce::Point<float>(0.f, -120.f)); m.up(start + juce::Point<float>(0.f, -120.f));
    auto e1 = p.getEnvelope(0);
    check(e1.points.front().y > 0.2f, "dragging the first point up raises it");
    check(std::fabs(e1.points.back().y - e1.points.front().y) < 1e-6f, "the last point followed");

    const auto end = toScreen(1.f, e1.points.back().y);
    m.down(end); m.drag(end + juce::Point<float>(0.f, 60.f)); m.up(end + juce::Point<float>(0.f, 60.f));
    auto e2 = p.getEnvelope(0);
    check(e2.points.back().y < e1.points.back().y - 0.05f, "dragging the last point down lowers it");
    check(std::fabs(e2.points.front().y - e2.points.back().y) < 1e-6f, "the first point followed");
    return ok;
}

// The Rate readout says "1/4 T" / "1/4 D" when the buttons are on, and 1/64 exists.
static bool rateReadoutRegression()
{
    FreeLfoProcessor p;
    p.setRateAndBufferSizeDetails(48000.0, 512);
    p.prepareToPlay(48000.0, 512);
    FreeLfoEditor ed(p);
    ed.setSize(960, 610);
    bool ok = true;
    auto check = [&](bool cond, const char* what) { std::printf("  %-64s %s\n", what, cond ? "ok" : "FAILED"); ok = ok && cond; };
    std::printf("rate readout:\n");

    // find the rate knob (the slider whose text is "1/4") and the two small toggle buttons
    juce::Slider* rate = nullptr; juce::TextButton *dot = nullptr, *trip = nullptr;
    for (int i = 0; i < ed.getNumChildComponents(); ++i)
    {
        auto* c = ed.getChildComponent(i);
        if (auto* s = dynamic_cast<juce::Slider*>(c)) if (s->getTextFromValue(s->getValue()) == "1/4") rate = s;
        if (auto* b = dynamic_cast<juce::TextButton*>(c)) { if (b->getButtonText() == "3") trip = b; else if (b->getButtonText().startsWith(juce::String::fromUTF8("\xE2\x80\xA2"))) dot = b; }
    }
    check(rate != nullptr && dot != nullptr && trip != nullptr, "found the rate knob and the dotted / triplet buttons");
    auto click = [](juce::Button* b) { // triggerClick() posts a message: let it run
        b->triggerClick();
        juce::MessageManager::getInstance()->runDispatchLoopUntil(60);
    };
    auto boxText = [](juce::Slider* s) { // the text under the knob is a Label inside the slider
        for (int i = 0; i < s->getNumChildComponents(); ++i)
            if (auto* l = dynamic_cast<juce::Label*>(s->getChildComponent(i))) return l->getText();
        return juce::String();
    };
    if (!ok) return false;
    check(rate->getTextFromValue(rate->getValue()) == "1/4", "starts as 1/4");
    click(trip);
    check(rate->getTextFromValue(rate->getValue()) == "1/4 T", "triplet on: reads 1/4 T");
    check(boxText(rate) == "1/4 T", "...and that is what the knob's text box shows");
    click(dot);
    check(rate->getTextFromValue(rate->getValue()) == "1/4 D" && !trip->getToggleState(), "dotted on: reads 1/4 D, triplet switches off");
    click(dot);
    check(rate->getTextFromValue(rate->getValue()) == "1/4", "both off: back to 1/4");
    rate->setValue(FreeLfoProcessor::numDivisions - 1.0, juce::sendNotificationSync);
    check(rate->getTextFromValue(rate->getValue()) == "1/64", "the knob's fastest position is 1/64");
    click(trip);
    check(boxText(rate) == "1/64 T", "1/64 takes the modifiers too");

    p.apvts.getParameter("mode")->setValueNotifyingHost(1.f);
    juce::MessageManager::getInstance()->runDispatchLoopUntil(300);
    check(boxText(rate).endsWith(" Hz"), "Hz mode: the readout carries the unit");
    return ok;
}

// Snapping: off by default, Option/Alt snaps; with the switch on it is reversed. 4 snap steps between grid lines on both axes.
static bool snapRegression()
{
    FreeLfoProcessor p;
    p.setRateAndBufferSizeDetails(48000.0, 512);
    p.prepareToPlay(48000.0, 512);
    p.apvts.getParameter("bezier")->setValueNotifyingHost(1.f);
    EnvelopeEditor ed(p, 0);
    ed.setBounds(0, 0, 800, 400);
    auto toScreen = [](float x, float y) { return juce::Point<float>(10.f + x * 780.f, 386.f - y * 376.f); };
    MouseDriver m { ed };
    bool ok = true;
    auto check = [&](bool cond, const char* what) { std::printf("  %-64s %s\n", what, cond ? "ok" : "FAILED"); ok = ok && cond; };
    auto onGrid = [](float v, int steps) { return std::fabs(v * (float) steps - std::round(v * (float) steps)) < 1e-3f; };
    std::printf("snapping:\n");
    check(!ed.snapToGrid, "snapping is off by default");

    // drag the plateau point (index 3, at x 0.5) somewhere that is not on any snap position
    const float tx = 0.4137f, ty = 0.5321f;
    auto dragPoint3 = [&](bool alt) {
        const auto start = toScreen(p.getEnvelope(0).points[3].x, p.getEnvelope(0).points[3].y);
        const auto target = toScreen(tx, ty);
        m.down(start);
        if (alt) m.dragAlt(target); else m.drag(target);
        m.up(target);
        return p.getEnvelope(0).points[3];
    };
    auto free = dragPoint3(false);
    check(std::fabs(free.x - tx) < 3e-3f && std::fabs(free.y - ty) < 3e-3f, "a plain drag is free (no snapping)");
    auto snapped = dragPoint3(true);
    check(onGrid(snapped.x, 16), "Option/Alt drag snaps x exactly onto the 16 drawn grid lines");
    check(onGrid(snapped.y, 8), "...and y onto the 8 horizontal lines");
    check(std::fabs(snapped.x - tx) < 1.f / 32.f && std::fabs(snapped.y - ty) < 1.f / 16.f, "...to the nearest line");
    check(!onGrid(free.x, 16) || !onGrid(free.y, 8), "(sanity: the free drag was off-grid)");

    // the draggable number changes the number of lines, and snapping follows it
    auto* grid = p.apvts.getParameter("gridDiv");
    auto setGrid = [grid](int lines) { // the parameter picks one of the musical stops by index
        for (size_t i = 0; i < FreeLfoProcessor::gridStops.size(); ++i)
            if (FreeLfoProcessor::gridStops[i] == lines) grid->setValueNotifyingHost(grid->convertTo0to1((float) i));
    };
    setGrid(8);
    auto coarse = dragPoint3(true);
    check(onGrid(coarse.x, 8) && onGrid(coarse.y, 4), "grid set to 8: Option/Alt snaps to 8 x 4 lines");
    setGrid(32);
    auto fine = dragPoint3(true);
    check(onGrid(fine.x, 32) && onGrid(fine.y, 16) && std::fabs(fine.x - tx) < 1.f / 64.f, "grid set to 32: snaps to 32 x 16 lines");
    setGrid(12);                                                  // a triplet-friendly stop
    auto triplet = dragPoint3(true);
    check(onGrid(triplet.x, 12) && onGrid(triplet.y, 6), "grid set to 12: snaps to 12 x 6 lines");
    setGrid(16);

    ed.snapToGrid = true;                                       // Snap switch on: reversed
    auto always = dragPoint3(false);
    check(onGrid(always.x, 16) && onGrid(always.y, 8), "with the switch on, a plain drag snaps");
    auto off = dragPoint3(true);
    check(std::fabs(off.x - tx) < 3e-3f && std::fabs(off.y - ty) < 3e-3f, "...and Option/Alt then turns snapping off");

    ed.snapToGrid = false;                                      // adding a point honours it too
    const auto click = toScreen(0.3f, 0.2f);
    m.down(click); ed.mouseDoubleClick(m.make(click, false, juce::ModifierKeys::leftButtonModifier | juce::ModifierKeys::altModifier)); m.up(click);
    bool found = false;
    for (auto& pt : p.getEnvelope(0).points) if (std::fabs(pt.x - 0.3f) < 1.f / 32.f && onGrid(pt.x, 16) && pt.x > 0.f && pt.x < 1.f && pt.x != 0.5f) found = true;
    check(found, "double-click with Option/Alt places the new point on the snap grid");
    return ok;
}

// The draggable grid number only lands on musical stops (8, 12, 24, 36...), one step per notch.
static bool gridStopsRegression()
{
    FreeLfoProcessor p;
    p.setRateAndBufferSizeDetails(48000.0, 512);
    p.prepareToPlay(48000.0, 512);
    FreeLfoEditor ed(p);
    ed.setSize(960, 610);
    bool ok = true;
    auto check = [&](bool cond, const char* what) { std::printf("  %-64s %s\n", what, cond ? "ok" : "FAILED"); ok = ok && cond; };
    std::printf("grid number stops:\n");

    juce::Slider* box = nullptr;
    for (int i = 0; i < ed.getNumChildComponents(); ++i)
        if (auto* s = dynamic_cast<juce::Slider*>(ed.getChildComponent(i))) if (s->isBar()) box = s;
    check(box != nullptr, "found the grid number box");
    if (!box) return false;
    auto shown = [&] { return box->getTextFromValue(box->getValue()); };
    check(shown() == "16", "starts at 16");
    box->setValue(box->getValue() + 1, juce::sendNotificationSync);
    check(shown() == "24", "one step up from 16 is 24");
    box->setValue(box->getValue() + 1, juce::sendNotificationSync);
    check(shown() == "32", "...then 32");
    box->setValue(box->getValue() + 1, juce::sendNotificationSync);
    check(shown() == "36", "...then 36");
    box->setValue(box->getValue() - 5, juce::sendNotificationSync);
    check(shown() == "8", "five steps down from 36 lands on 8");
    box->setValue(box->getValue() + 1, juce::sendNotificationSync);
    check(shown() == "12", "one step up from 8 is 12");
    box->setValue(box->getMinimum(), juce::sendNotificationSync);
    check(shown() == "2", "bottom stop is 2");
    box->setValue(box->getMaximum(), juce::sendNotificationSync);
    check(shown() == "64", "top stop is 64");
    return ok;
}

// Switching theme repaints the curve editor's cached drawing (grid + curve layers) in the new colours.
static bool themeRegression()
{
    FreeLfoProcessor p;
    p.setRateAndBufferSizeDetails(48000.0, 512);
    p.prepareToPlay(48000.0, 512);
    Envelope floorCurve; floorCurve.points = { { 0.f, 0.f }, { 1.f, 0.f } };   // nothing drawn over the background
    p.setEnvelope(floorCurve, 0);
    EnvelopeEditor ed(p, 0);
    ed.setBounds(0, 0, 400, 240);
    bool ok = true;
    auto check = [&](bool cond, const char* what) { std::printf("  %-64s %s\n", what, cond ? "ok" : "FAILED"); ok = ok && cond; };
    auto luma = [&] { auto c = ed.createComponentSnapshot(ed.getLocalBounds(), true, 1.0f).getPixelAt(318, 130); return c.getBrightness(); };
    std::printf("theme switch:\n");
    theme::setDark(false);
    const float light = luma();
    theme::setDark(true);
    const float dark = luma();
    theme::setDark(false);
    const float lightAgain = luma();
    std::printf("  background brightness: light %.2f, dark %.2f, light again %.2f\n", light, dark, lightAgain);
    check(light > 0.7f, "light theme: bright curve area");
    check(dark < 0.25f, "dark theme: dark curve area (the cached drawing was redrawn)");
    check(lightAgain > 0.7f, "and back to light again");
    return ok;
}

// The grey "actual gain" line also appears for a phase offset, slid by that offset.
static bool offsetPreviewRegression(const juce::File& dir)
{
    FreeLfoProcessor p;
    p.setRateAndBufferSizeDetails(48000.0, 512);
    p.prepareToPlay(48000.0, 512);
    EnvelopeEditor ed(p, 0);
    ed.setBounds(0, 0, 600, 300);
    bool ok = true;
    auto check = [&](bool cond, const char* what) { std::printf("  %-64s %s\n", what, cond ? "ok" : "FAILED"); ok = ok && cond; };
    std::printf("offset preview:\n");

    auto snap = [&] { return ed.createComponentSnapshot(ed.getLocalBounds(), true, 1.0f); };
    auto differingPixels = [](const juce::Image& a, const juce::Image& b) {
        int n = 0;
        for (int y = 0; y < a.getHeight(); ++y)
            for (int x = 0; x < a.getWidth(); ++x)
                if (a.getPixelAt(x, y) != b.getPixelAt(x, y)) ++n;
        return n;
    };

    auto noOffset = snap();
    auto* off = p.apvts.getParameter("offset");
    off->setValueNotifyingHost(off->convertTo0to1(0.25f));
    auto shifted = snap();
    save(shifted, dir.getChildFile("offset_preview.png"));
    off->setValueNotifyingHost(off->convertTo0to1(0.5f));
    auto shiftedMore = snap();
    off->setValueNotifyingHost(0.f);
    auto back = snap();

    const int d1 = differingPixels(noOffset, shifted), d2 = differingPixels(shifted, shiftedMore), d3 = differingPixels(noOffset, back);
    std::printf("  changed pixels: offset 0.25 vs none %d, 0.5 vs 0.25 %d, back to 0 vs none %d\n", d1, d2, d3);
    check(d1 > 300, "a phase offset draws the grey line");
    check(d2 > 300, "a different offset moves it");
    check(d3 == 0, "offset back to 0 removes it again");
    return ok;
}

// Header: nothing overlaps, the light/dark button sits just left of Reset, and dark is the default.
static bool headerRegression(const juce::File& dir, bool inLive)
{
    FreeLfoProcessor p(inLive);
    p.setRateAndBufferSizeDetails(48000.0, 512);
    p.prepareToPlay(48000.0, 512);
    bool ok = true;
    auto check = [&](bool cond, const juce::String& what) { std::printf("  %-64s %s\n", what.toRawUTF8(), cond ? "ok" : "FAILED"); ok = ok && cond; };
    std::printf("header (two bars):\n");
    { FreeLfoEditor first(p); check(theme::dark, "dark mode is the default"); }

    struct Case { const char* name; float mb, hz; };
    for (const Case c : { Case { "single, Sync", 0.f, 0.f }, Case { "single, Hz", 0.f, 1.f }, Case { "multiband", 1.f, 0.f } })
    {
        setParam(p, "mb", c.mb);
        setParam(p, "mode", c.hz);
        FreeLfoEditor ed(p);
        bool allClear = true, ordered = true, found = true;
        for (const auto size : { juce::Point<int> { 880, 500 }, juce::Point<int> { 960, 610 }, juce::Point<int> { 2000, 1300 } })
        {
            ed.setSize(size.x, size.y);
            if (inLive && size.x == 880 && c.hz > 0.5f)
                save(ed.createComponentSnapshot(ed.getLocalBounds()), dir.getChildFile("live-pdc.png"));
            juce::Component *theme = nullptr, *preset = nullptr, *bypass = nullptr, *reset = nullptr, *grid = nullptr;
            std::vector<juce::Component*> bars;
            for (auto* child : ed.getChildren())
            {
                if (!child->isVisible() || child->getBottom() > theme::size::top + theme::size::globalBar + theme::size::barGap + theme::size::toolBar) continue;
                bars.push_back(child);
                if (dynamic_cast<ThemeToggle*>(child)) theme = child;
                if (dynamic_cast<PresetButton*>(child)) preset = child;
                if (dynamic_cast<BypassButton*>(child)) bypass = child;
                if (auto* t = dynamic_cast<juce::TextButton*>(child)) if (t->getButtonText() == "Reset curve") reset = child;
                if (auto* slider = dynamic_cast<juce::Slider*>(child)) if (slider->isBar()) grid = child;
            }
            const bool hasPdc = std::any_of(bars.begin(), bars.end(), [](auto* child) {
                return child->getName() == "MUVMNT PDC" && child->getWidth() >= 56;
            });
            if (hasPdc != inLive) found = false;
            if (!(theme && preset && bypass && reset && grid)) { found = false; continue; }
            for (size_t i = 0; i < bars.size(); ++i)
            {
                allClear = allClear && ed.getLocalBounds().contains(bars[i]->getBounds());
                for (size_t j = i + 1; j < bars.size(); ++j)
                    if (bars[i]->getBounds().intersects(bars[j]->getBounds())) allClear = false;
            }
            const int topBarBottom = theme::size::top + theme::size::globalBar;
            ordered = ordered && theme->getBottom() <= topBarBottom && bypass->getBottom() <= topBarBottom
                      && preset->getY() >= topBarBottom && reset->getY() >= topBarBottom && grid->getY() >= topBarBottom // the LFO's own bar
                      && theme->getRight() < bypass->getX()
                      && grid->getRight() < preset->getX() && preset->getRight() < reset->getX() && reset->getX() - preset->getRight() <= 8; // presets beside Reset
        }
        check(found, juce::String(c.name) + ": presets, theme, bypass, Reset and grid are there");
        check(allClear, juce::String(c.name) + ": nothing in either bar overlaps, at three window sizes");
        check(ordered, juce::String(c.name) + ": global controls on top, presets beside Reset in the bar below");
    }
    return ok;
}

// The Multiband type menu lists Crossover, Linear phase, Dynamic EQ, while the parameter keeps its saved order.
static bool engineMenuRegression()
{
    FreeLfoProcessor p;
    p.setRateAndBufferSizeDetails(48000.0, 512);
    p.prepareToPlay(48000.0, 512);
    bool ok = true;
    auto check = [&](bool cond, const char* what) { std::printf("  %-64s %s\n", what, cond ? "ok" : "FAILED"); ok = ok && cond; };
    std::printf("multiband type menu:\n");
    setParam(p, "mb", 1.f);
    FreeLfoEditor ed(p);
    ed.setSize(1100, 700);
    juce::ComboBox* box = nullptr;
    for (auto* c : ed.getChildren())
        if (auto* cb = dynamic_cast<juce::ComboBox*>(c); cb != nullptr && cb->getNumItems() == 3) box = cb;
    check(box != nullptr && box->getItemText(0) == "Crossover" && box->getItemText(1) == "Linear phase" && box->getItemText(2) == "Dynamic EQ",
          "the order is Crossover, Linear phase, Dynamic EQ");
    if (box == nullptr) return false;
    auto* engine = p.apvts.getRawParameterValue("mbEngine");
    bool picks = true;
    for (const auto& [item, value] : { std::pair { 1, 2.f }, std::pair { 2, 1.f }, std::pair { 0, 0.f } })
    {
        box->setSelectedItemIndex(item, juce::sendNotificationSync);
        picks = picks && engine->load() == value;
    }
    check(picks, "each item sets its own type");
    setParam(p, "mbEngine", 1.f);   // e.g. an old project with Dynamic EQ
    check(box->getText() == "Dynamic EQ", "a saved Dynamic EQ shows as Dynamic EQ");
    setParam(p, "mbEngine", 2.f);
    check(box->getText() == "Linear phase", "Linear phase shows as Linear phase");
    return ok;
}

// The sidechain trigger: its key sits among the curve tools without touching a neighbour (also in the narrowest
// Multiband bar), and its panel drops down from the key, with a sidechain connected and without.
static bool triggerPanelRegression(const juce::File& dir)
{
    bool ok = true;
    auto check = [&](bool cond, const char* what) { std::printf("  %-64s %s\n", what, cond ? "ok" : "FAILED"); ok = ok && cond; };
    std::printf("sidechain trigger:\n");
    for (const bool withSidechain : { false, true })
    {
        FreeLfoProcessor p;
        bool connected = true;
        if (withSidechain)
        {
            juce::AudioProcessor::BusesLayout layout;
            layout.inputBuses = { juce::AudioChannelSet::stereo(), juce::AudioChannelSet::stereo() };
            layout.outputBuses = { juce::AudioChannelSet::stereo() };
            connected = p.setBusesLayout(layout);
        }
        p.setRateAndBufferSizeDetails(48000.0, 512);
        p.prepareToPlay(48000.0, 512);
        setParam(p, "trigger", withSidechain ? 1.f : 0.f);
        PaperLookAndFeel laf; laf.applyColours();
        for (const bool multiband : { false, true })
        {
            setParam(p, "mb", multiband ? 1.f : 0.f);
            FreeLfoEditor ed(p);
            ed.setSize(multiband ? 880 : 960, multiband ? 500 : 610);
            TriggerKey* key = nullptr;
            for (auto* c : ed.getChildren()) if (auto* k = dynamic_cast<TriggerKey*>(c)) if (key == nullptr) key = k;   // the first one: Align comes after it
            check(key != nullptr && key->isVisible() && ed.getLocalBounds().contains(key->getBounds()), multiband ? "Multiband: the key is in the window" : "the key is in the window");
            if (key == nullptr) { ok = false; continue; }
            bool clear = true;
            for (auto* c : ed.getChildren())
                if (c != key && c->isVisible() && c->getBounds().getHeight() < 60 && c->getBounds().intersects(key->getBounds())) clear = false;
            check(clear, multiband ? "Multiband: the key touches no neighbour" : "the key touches no neighbour");
            if (withSidechain && connected)
            {   // a few kicks so the level meter has something to show
                juce::AudioBuffer<float> buf(4, 512); juce::MidiBuffer midi;
                long t = 0;
                for (int b = 0; b < 60; ++b)
                {
                    for (int i = 0; i < 512; ++i, ++t)
                    {
                        const double ts = std::fmod((double) t / 48000.0, 0.45);
                        const float v = (float) (0.7 * std::sin(2.0 * juce::MathConstants<double>::pi * 55.0 * ts) * std::exp(-ts / 0.1));
                        buf.setSample(0, i, 0.3f); buf.setSample(1, i, 0.3f); buf.setSample(2, i, v); buf.setSample(3, i, v);
                    }
                    p.processBlock(buf, midi);
                }
            }
            auto popup = PresetMenu::openPanel(ed, *key, std::make_unique<TriggerPanel>(p, laf), nullptr, true);
            check(popup->getChildComponent(0)->getX() > ed.getWidth() / 2, "Trigger leaves the kick onset visible");
            const auto shot = ed.createComponentSnapshot(ed.getLocalBounds(), true, multiband ? 1.f : 1.f);
            save(shot, dir.getChildFile(juce::String("trigger_panel") + (multiband ? "_multiband" : "") + (withSidechain ? "_on" : "_off") + ".png"));
            popup.reset();
        }
    }
    return ok;
}

// The Align key beside the trigger key (also in the narrowest Multiband bar), and its panel
static bool alignPanelRegression(const juce::File& dir)
{
    bool ok = true;
    auto check = [&](bool cond, const char* what) { std::printf("  %-64s %s\n", what, cond ? "ok" : "FAILED"); ok = ok && cond; };
    std::printf("kick fx panel:\n");
    FreeLfoProcessor p;
    p.setRateAndBufferSizeDetails(48000.0, 512);
    p.prepareToPlay(48000.0, 512);
    PaperLookAndFeel laf; laf.applyColours();
    setParam(p, "alignMs", 3.4f); setParam(p, "ringAmt", 0.8f); setParam(p, "spectraAmt", 0.8f);
    for (const bool multiband : { false, true })
    {
        setParam(p, "mb", multiband ? 1.f : 0.f);
        FreeLfoEditor ed(p);
        ed.setSize(multiband ? 880 : 960, multiband ? 500 : 610);
        TriggerKey* key = nullptr;
        int seen = 0;
        for (auto* c : ed.getChildren()) if (auto* k = dynamic_cast<TriggerKey*>(c)) if (++seen == 3) key = k;
        check(key != nullptr && key->isVisible() && ed.getLocalBounds().contains(key->getBounds()), multiband ? "Multiband: the Kick FX key is in the window" : "the Kick FX key is in the window");
        if (key == nullptr) { ok = false; continue; }
        bool clear = true;
        for (auto* c : ed.getChildren())
            if (c != key && c->isVisible() && c->getBounds().getHeight() < 60 && c->getBounds().intersects(key->getBounds())) clear = false;
        check(clear, multiband ? "Multiband: the Kick FX key touches no neighbour" : "the Kick FX key touches no neighbour");
        auto popup = PresetMenu::openPanel(ed, *key, std::make_unique<KickFxPanel>(p, laf), nullptr, true);
        {   // a kick and a sound playing, so the graph has Spectral duck and Ring mod to show
            juce::AudioProcessor::BusesLayout layout;
            layout.inputBuses = { juce::AudioChannelSet::stereo(), juce::AudioChannelSet::stereo() };
            layout.outputBuses = { juce::AudioChannelSet::stereo() };
            p.setBusesLayout(layout); p.prepareToPlay(48000.0, 512);
            p.editorOpen.store(true);
            juce::AudioBuffer<float> buf(4, 512); juce::MidiBuffer midi; long n = 0;
            for (int b = 0; b < 200; ++b)
            {
                for (int i = 0; i < 512; ++i, ++n)
                {
                    const double into = std::fmod((double) n / 48000.0, 0.5);
                    const float k = 0.9f * (float) (std::sin(6.283185 * 55.0 * into) * std::exp(-into / 0.09));
                    const float s = 0.4f * (float) std::sin(6.283185 * 110.0 * (double) n / 48000.0);
                    buf.setSample(0, i, s); buf.setSample(1, i, s); buf.setSample(2, i, k); buf.setSample(3, i, k);
                }
                p.processBlock(buf, midi);
            }
        }
        const auto shot = ed.createComponentSnapshot(ed.getLocalBounds(), true, 1.f);
        save(shot, dir.getChildFile(juce::String("kickfx_panel") + (multiband ? "_multiband" : "") + ".png"));
        popup.reset();
    }
    return ok;
}

// The trigger's kick marker on the curve: shows where the kick lands (Pre-duck over the cycle), and its handle sets Pre-duck.
static bool triggerMarkerRegression(const juce::File& dir)
{
    FreeLfoProcessor p;
    p.setRateAndBufferSizeDetails(48000.0, 512);
    p.prepareToPlay(48000.0, 512);
    bool ok = true;
    auto check = [&](bool cond, const char* what) { std::printf("  %-64s %s\n", what, cond ? "ok" : "FAILED"); ok = ok && cond; };
    std::printf("trigger kick marker:\n");
    setParam(p, "mode", 1.f); setParam(p, "hz", 8.f);   // a cycle of 125 ms
    { juce::AudioBuffer<float> buf(2, 512); juce::MidiBuffer midi; p.processBlock(buf, midi); }   // so the plugin has worked out the cycle length
    EnvelopeEditor ed(p, 0);
    ed.setBounds(0, 0, 800, 400);
    MouseDriver m { ed };
    const auto plot = ed.plotBounds();
    auto pre = [&] { return p.apvts.getRawParameterValue("trigPre")->load(); };
    auto tabAt = [&](float x) { return juce::Point<float>(plot.getX() + x * plot.getWidth(), 3.f); };

    setParam(p, "trigPre", 0.f);   // the default is 3 ms; these drags start from none
    setParam(p, "trigger", 0.f);
    m.down(tabAt(0.f)); m.drag(tabAt(0.1f)); m.up(tabAt(0.1f));
    check(pre() == 0.f, "trigger off: no handle (a drag along the top does nothing)");

    setParam(p, "trigger", 1.f);
    m.down(tabAt(0.f)); m.drag(tabAt(0.04f)); m.drag(tabAt(0.08f)); m.up(tabAt(0.08f));
    check(std::fabs(pre() - 10.f) < 0.15f, "dragging the handle to 8% of the cycle sets Pre-duck to 10 ms");
    save(ed.createComponentSnapshot(ed.getLocalBounds(), true, 1.0f), dir.getChildFile("trigger_marker.png"));

    m.down(tabAt(0.08f)); m.drag(tabAt(0.9f)); m.up(tabAt(0.9f));
    check(pre() == 30.f, "dragging far to the right stops at 30 ms");
    m.down(tabAt(30.f / 125.f)); m.drag(tabAt(-0.5f)); m.up(tabAt(-0.5f));
    check(pre() == 0.f, "dragging far to the left stops at 0");

    setParam(p, "trigPre", 12.f);
    m.down({ plot.getX() + plot.getWidth() * 0.5f, plot.getCentreY() }); m.up({ plot.getX() + plot.getWidth() * 0.5f, plot.getCentreY() });
    check(pre() == 12.f, "a click on the graph itself leaves Pre-duck alone");
    ed.mouseDoubleClick(m.make(tabAt(12.f / 125.f), false, juce::ModifierKeys::leftButtonModifier));
    check(pre() == 3.f, "double-clicking the handle resets Pre-duck to its default (3 ms)");

    // it follows the cycle: at 1/4 note (461 ms at 130 bpm) 10 ms is a thin sliver, at 4 Hz it is 4% of the cycle
    setParam(p, "trigPre", 10.f); setParam(p, "hz", 4.f);
    { juce::AudioBuffer<float> buf(2, 512); juce::MidiBuffer midi; p.processBlock(buf, midi); }
    m.down(tabAt(0.04f)); m.drag(tabAt(0.04f)); m.up(tabAt(0.04f));
    check(std::fabs(pre() - 10.f) < 0.15f, "at 4 Hz (250 ms) the handle for 10 ms sits at 4% of the cycle");

    // double-click the dashed line: a pinned point at 0%
    auto pins = [&] { int n = 0; for (const auto& pt : p.getEnvelope(0).points) n += pt.kick ? 1 : 0; return n; };
    auto total = [&] { return (int) p.getEnvelope(0).points.size(); };
    const auto lineAt = juce::Point<float>(plot.getX() + 0.04f * plot.getWidth(), plot.getY() + plot.getHeight() * 0.3f);
    const int n0 = total();
    ed.mouseDoubleClick(m.make(lineAt, false, juce::ModifierKeys::leftButtonModifier));
    check(pins() == 1 && total() == n0 + 1, "double-clicking the dashed line adds one pinned point");
    float px = -1.f, py = -1.f;
    for (const auto& pt : p.getEnvelope(0).points) if (pt.kick) { px = pt.x; py = pt.y; }
    check(std::fabs(px - 0.04f) < 0.002f && py < 0.001f, "the pinned point sits at 0% right on the line");
    ed.mouseDoubleClick(m.make(lineAt, false, juce::ModifierKeys::leftButtonModifier));
    check(pins() == 1 && total() == n0 + 1, "a second double-click on the line adds nothing");
    setParam(p, "trigPre", 20.f);
    for (const auto& pt : p.getEnvelope(0).points) if (pt.kick) px = pt.x;
    check(std::fabs(px - 0.08f) < 0.002f, "moving the handle moves the pinned point with it");
    save(ed.createComponentSnapshot(ed.getLocalBounds(), true, 1.0f), dir.getChildFile("trigger_pinned.png"));
    {   // dragging the pinned point keeps its x
        const auto at = juce::Point<float>(plot.getX() + px * plot.getWidth(), plot.getBottom());
        m.down(at); m.drag(at + juce::Point<float>(60.f, -40.f)); m.up(at + juce::Point<float>(60.f, -40.f));
        float x2 = -1.f; for (const auto& pt : p.getEnvelope(0).points) if (pt.kick) x2 = pt.x;
        check(pins() == 1 && std::fabs(x2 - px) < 0.002f, "dragging the pinned point leaves it on the line");
    }
    ed.mouseDoubleClick(m.make({ plot.getX() + px * plot.getWidth(), plot.getBottom() }, false, juce::ModifierKeys::leftButtonModifier));
    check(pins() == 0 && total() == n0, "double-clicking the pinned point removes it");
    return ok;
}

// The 60 / 30 fps switch, and the header with it in the narrowest window, where it is fullest.
static bool frameRateRegression(const juce::File& dir)
{
    FreeLfoProcessor p;
    p.setRateAndBufferSizeDetails(48000.0, 512);
    p.prepareToPlay(48000.0, 512);
    bool ok = true;
    auto check = [&](bool cond, const char* what) { std::printf("  %-64s %s\n", what, cond ? "ok" : "FAILED"); ok = ok && cond; };
    std::printf("frame rate switch:\n");
    const auto parameters = [&] { juce::String s; for (auto* prm : p.getParameters()) s << prm->getValue() << " "; return s; };
    for (const bool multiband : { false, true })
    {
        setParam(p, "mb", multiband ? 1.f : 0.f);
        FreeLfoEditor ed(p);
        ed.setSize(880, 500);
        FrameRateButton* button = nullptr;
        std::vector<juce::Component*> row;
        for (auto* c : ed.getChildren())
        {
            if (auto* b = dynamic_cast<FrameRateButton*>(c)) button = b;
            if (c->isVisible() && c->getBottom() <= 76) row.push_back(c);
        }
        check(button != nullptr && button->isVisible(), multiband ? "multiband: the switch is in the header" : "single: the switch is in the header");
        if (button == nullptr) return false;
        bool overlap = false;
        for (size_t i = 0; i < row.size(); ++i)
            for (size_t j = i + 1; j < row.size(); ++j)
                if (row[i]->getBounds().intersects(row[j]->getBounds())) overlap = true;
        check(!overlap, multiband ? "multiband, 880 wide: nothing in the header overlaps" : "single, 880 wide: nothing in the header overlaps");
        const auto before = parameters();
        const bool starts60 = ed.frameRate() == 60 && button->shown() == 60 && ed.animationStepMs() < 16.0;
        button->onClick();
        const bool then30 = ed.frameRate() == 30 && button->shown() == 30 && ed.animationStepMs() > 25.0 && ed.animationStepMs() < 33.0;
        save(ed.createComponentSnapshot(ed.getLocalBounds(), true, 2.0f), dir.getChildFile(multiband ? "fps30_multiband_narrow.png" : "fps30_single_narrow.png"));
        button->onClick();
        check(starts60 && then30 && ed.frameRate() == 60, "starts at 60, a click gives 30, another gives 60 again");
        check(parameters() == before, "switching changes no plugin parameter");
    }
    setParam(p, "mb", 0.f);
    setParam(p, "mode", 1.f);
    FreeLfoEditor hz(p);
    hz.setSize(880, 500);
    bool clear = true, found = false;
    for (auto* c : hz.getChildren())
    {
        if (auto* knob = dynamic_cast<Knob*>(c); knob && knob->hostParam == p.apvts.getParameter("depth"))
            check(knob->getTextFromValue(0.375) == "37.5%" && std::abs(knob->getValueFromText("37.5%") - 0.375) < 1e-6
                  && std::abs(knob->getValueFromText("75") - 0.75) < 1e-6, "Depth displays and accepts percentages");
        if (! c->isVisible() || c->getBottom() > 34) continue;
        if (auto* b = dynamic_cast<juce::ToggleButton*>(c)) found |= b->getButtonText() == "MIDI retrigger";
        for (auto* other : hz.getChildren())
            if (c != other && other->isVisible() && c->getBounds().intersects(other->getBounds())) clear = false;
    }
    check(found && clear, "880 wide in Hz mode: MIDI retrigger fits beside the sidechain controls");
    save(hz.createComponentSnapshot(hz.getLocalBounds(), true, 1.f), dir.getChildFile("compact_hz.png"));
    return ok;
}

// The controls around the Rate knob: Sync / Hz on its left, dotted over triplet on its right. All can really be clicked
// (nothing lies on top), none touches the dial or each other, and the switch changes the right parameter.
static bool rateControlsRegression(const juce::File& dir)
{
    FreeLfoProcessor p;
    p.setRateAndBufferSizeDetails(48000.0, 512);
    p.prepareToPlay(48000.0, 512);
    bool ok = true;
    auto check = [&](bool cond, const juce::String& what) { std::printf("  %-64s %s\n", what.toRawUTF8(), cond ? "ok" : "FAILED"); ok = ok && cond; };
    std::printf("rate controls:\n");
    for (const bool multiband : { false, true })
    {
        setParam(p, "mb", multiband ? 1.f : 0.f);
        const juce::String name = multiband ? "multiband" : "single";
        const char* modeId = multiband ? "modeM" : "mode"; // multiband starts with the rates linked to Mid
        setParam(p, modeId, 0.f);
        FreeLfoEditor ed(p);
        ed.setVisible(true); // asking what is under a point only works on a visible window
        bool placed = true;
        SyncSwitch* sw = nullptr;
        for (const auto size : { juce::Point<int> { 880, 500 }, juce::Point<int> { 2000, 1300 }, juce::Point<int> { 960, 610 } })
        {
            ed.setSize(size.x, size.y);
            std::vector<juce::Component*> around;
            Knob* rateKnob = nullptr;
            std::function<void(juce::Component&)> walk = [&](juce::Component& c) {
                for (auto* child : c.getChildren())
                {
                    if (!child->isVisible()) continue;
                    if (auto* s = dynamic_cast<SyncSwitch*>(child)) { sw = s; around.push_back(s); }
                    if (auto* b = dynamic_cast<juce::TextButton*>(child))
                        if (b->getButtonText() == "3" || b->getButtonText() == juce::String::fromUTF8("\xE2\x80\xA2")) around.push_back(b);
                    walk(*child);
                }
            };
            walk(ed);
            if (around.size() != 3) { placed = false; continue; }
            for (auto* k : around[0]->getParentComponent()->getChildren())
                if (auto* knob = dynamic_cast<Knob*>(k)) if (knob->isVisible() && (rateKnob == nullptr || knob->getX() < rateKnob->getX())) rateKnob = knob;
            const auto dial = juce::Rectangle<int>(54, 54).withCentre({ rateKnob->getBounds().getCentreX(), rateKnob->getY() + (rateKnob->getHeight() - 16) / 2 });
            for (size_t i = 0; i < around.size(); ++i)
            {
                auto* c = around[i];
                const auto centre = ed.getLocalPoint(c->getParentComponent(), c->getBounds().getCentre());
                auto* hit = ed.getComponentAt(centre);
                placed = placed && hit != nullptr && (hit == c || c->isParentOf(hit)) && !c->getBounds().intersects(dial);
                for (size_t j = i + 1; j < around.size(); ++j) placed = placed && !c->getBounds().intersects(around[j]->getBounds());
            }
        }
        check(placed, name + ": all three are clickable and clear of the dial, at three window sizes");
        if (sw == nullptr) return false;
        auto click = [sw](float y) {
            const auto now = juce::Time::getCurrentTime();
            const juce::Point<float> at(13.f, y);
            sw->mouseDown(juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), at, juce::ModifierKeys::leftButtonModifier,
                                           1.f, 0.f, 0.f, 0.f, 0.f, sw, sw, now, at, now, 1, false));
        };
        auto isHz = [&] { return p.apvts.getRawParameterValue(modeId)->load() > 0.5f; };
        click(36.f);
        const bool toHz = isHz();
        click(36.f);
        const bool stays = isHz();
        juce::MessageManager::getInstance()->runDispatchLoopUntil(250); // the multiband tab rebinds on its timer
        save(ed.createComponentSnapshot(ed.getLocalBounds(), true, 2.0f), dir.getChildFile("rate_hz_" + name + ".png"));
        click(10.f);
        check(toHz && stays && !isHz(), name + ": the lower half selects Hz, the upper half Sync");
    }
    return ok;
}

// The Single / Multiband selector: both halves are there, only the other half switches, and the lit half does nothing.
static bool modeSelectorRegression()
{
    FreeLfoProcessor p;
    p.setRateAndBufferSizeDetails(48000.0, 512);
    p.prepareToPlay(48000.0, 512);
    setParam(p, "mb", 0.f);
    FreeLfoEditor ed(p);
    ed.setSize(880, 500);
    bool ok = true;
    auto check = [&](bool cond, const char* what) { std::printf("  %-64s %s\n", what, cond ? "ok" : "FAILED"); ok = ok && cond; };
    std::printf("single / multiband selector:\n");
    ModeSwitchButton* sel = nullptr;
    for (auto* c : ed.getChildren()) if (auto* m = dynamic_cast<ModeSwitchButton*>(c)) sel = m;
    check(sel != nullptr && sel->isVisible() && (sel->getWidth() == ModeSwitchButton::width || sel->getWidth() == ModeSwitchButton::narrowWidth),
              "it is there with both halves");
    if (sel == nullptr) return false;
    auto click = [sel](int x) {
        const auto now = juce::Time::getCurrentTime();
        const juce::Point<float> at((float) x, 14.f);
        const juce::MouseEvent e(juce::Desktop::getInstance().getMainMouseSource(), at, juce::ModifierKeys::leftButtonModifier,
                                 1.f, 0.f, 0.f, 0.f, 0.f, sel, sel, now, at, now, 1, false);
        sel->mouseDown(e);
        sel->mouseUp(e);
    };
    auto multi = [&] { return p.apvts.getRawParameterValue("mb")->load() > 0.5f; };
    click(40);
    check(!multi() && !sel->isMultiband(), "clicking Single while in Single changes nothing");
    click(150);
    check(multi() && sel->isMultiband(), "clicking Multiband switches to it");
    click(150);
    check(multi(), "clicking Multiband again stays there");
    click(40);
    check(!multi() && !sel->isMultiband(), "clicking Single switches back");
    return ok;
}

// The menu style, shown on screen as the plugin shows it, for both the slope menu and a knob's right-click menu.
static void menuShots(const juce::File& dir)
{
    FreeLfoProcessor p;
    p.setRateAndBufferSizeDetails(48000.0, 512);
    p.prepareToPlay(48000.0, 512);
    for (const bool dark : { true, false })
    {
        FreeLfoEditor ed(p);
        ed.setDarkMode(dark, false);
        auto menu = BandStrip::slopeMenu(2);
        menu.setLookAndFeel(&ed.getLookAndFeel());
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetScreenArea({ 300, 300, 62, 20 }));
        bool saved = false;
        for (int i = 0; i < juce::Desktop::getInstance().getNumComponents() && !saved; ++i)
            if (auto* window = juce::Desktop::getInstance().getComponent(i))
                if (window->getWidth() < 200 && window->getHeight() > 100)
                {
                    save(window->createComponentSnapshot(window->getLocalBounds(), true, 2.0f), dir.getChildFile(dark ? "menu_dark.png" : "menu_light.png"));
                    std::printf("slope menu, %s: drawn %dx%d, see-through corners %s\n", dark ? "dark" : "light", window->getWidth(), window->getHeight(),
                                window->isOpaque() ? "FAILED" : "ok");
                    saved = true;
                }
        if (!saved) std::printf("slope menu: no window to capture\n");
        juce::PopupMenu::dismissAllActiveMenus();
        juce::MessageManager::getInstance()->runDispatchLoopUntil(200);
        ed.setDarkMode(true, false);
    }
}

// Design review screenshots (2x): a point being dragged, the mid band active with its own (unlinked) controls, a held knob.
static void designShots(const juce::File& dir)
{
    FreeLfoProcessor p;
    p.setRateAndBufferSizeDetails(48000.0, 512);
    p.prepareToPlay(48000.0, 512);
    auto find = [](juce::Component& root, auto&& wanted) {
        juce::Component* found = nullptr;
        std::function<void(juce::Component&)> walk = [&](juce::Component& c) {
            for (auto* child : c.getChildren()) { if (found == nullptr && child->isVisible() && wanted(*child)) found = child; walk(*child); }
        };
        walk(root);
        return found;
    };
    {
        FreeLfoEditor ed(p);
        ed.setSize(960, 610);
        auto* graph = dynamic_cast<EnvelopeEditor*>(find(ed, [](juce::Component& c) { return dynamic_cast<EnvelopeEditor*>(&c) != nullptr; }));
        MouseDriver mouse { *graph };
        const auto pt = p.getEnvelope(0).points[1];
        const juce::Point<float> at(10.f + pt.x * (float) (graph->getWidth() - 20), 10.f + (1.f - pt.y) * (float) (graph->getHeight() - 24));
        mouse.down(at);
        mouse.drag(at.translated(26.f, 18.f));
        save(ed.createComponentSnapshot(ed.getLocalBounds(), true, 2.0f), dir.getChildFile("design_node_drag.png"));
        mouse.up(at.translated(26.f, 18.f));
    }
    setParam(p, "mb", 1.f); setParam(p, "mbLink", 0.f); setParam(p, "depthM", 0.7f); setParam(p, "smoothM", 24.f); setParam(p, "offsetM", 0.3f);
    {
        FreeLfoEditor ed(p);
        ed.setSize(960, 610);
        ed.selectBandForSnapshot(1);
        save(ed.createComponentSnapshot(ed.getLocalBounds(), true, 2.0f), dir.getChildFile("design_mid_band.png"));
    }
}

// The grid is easy to see: its lines are clearly different from the background, in both themes.
static bool gridContrastRegression()
{
    FreeLfoProcessor p;
    p.setRateAndBufferSizeDetails(48000.0, 512);
    p.prepareToPlay(48000.0, 512);
    Envelope floorCurve; floorCurve.points = { { 0.f, 0.f }, { 1.f, 0.f } };   // a flat curve at the bottom: nothing is drawn over the grid
    p.setEnvelope(floorCurve, 0);
    EnvelopeEditor ed(p, 0);
    ed.setBounds(0, 0, 600, 300);
    bool ok = true;
    auto check = [&](bool cond, const char* what) { std::printf("  %-64s %s\n", what, cond ? "ok" : "FAILED"); ok = ok && cond; };
    std::printf("grid visibility:\n");
    const bool wasDark = theme::dark;
    for (bool dark : { true, false })
    {
        theme::setDark(dark);
        auto img = ed.createComponentSnapshot(ed.getLocalBounds(), true, 1.0f);
        // look down the lines at 10/16 (minor) and 12/16 (major), away from the top, middle and bottom rows
        const int majorX = (int) std::round(10.f + 0.75f * 580.f), minorX = (int) std::round(10.f + (10.f / 16.f) * 580.f), emptyX = majorX + 14;
        const float bgLuma = img.getPixelAt(emptyX, 120).getBrightness();
        auto strongest = [&](int cx) { // the strongest dot near this column
            float best = 0.f;
            for (int y = 24; y < 272; ++y)
            {
                if (std::abs(y - 148) < 8) continue;
                for (int dx = -1; dx <= 1; ++dx) best = std::max(best, std::fabs(img.getPixelAt(cx + dx, y).getBrightness() - bgLuma));
            }
            return best;
        };
        const float major = strongest(majorX), minor = strongest(minorX);
        std::printf("  %s: contrast against the background: major line %.3f, minor line %.3f\n", dark ? "dark " : "light", major, minor);
        check(major > 0.10f, dark ? "dark theme: major grid lines stand out" : "light theme: major grid lines stand out");
        check(minor > 0.045f, dark ? "dark theme: minor grid lines are visible" : "light theme: minor grid lines are visible");
        check(major > minor, "major lines are stronger than minor ones");
    }
    theme::setDark(wasDark);
    return ok;
}

// The note values under the graph must follow the rate that really drives each curve.
static bool labelRegression()
{
    FreeLfoProcessor p;
    p.setRateAndBufferSizeDetails(48000.0, 512);
    p.prepareToPlay(48000.0, 512);
    bool ok = true;
    std::printf("graph position labels:\n");
    auto expect = [&](int slot, const char* want, const char* what) {
        const EnvelopeEditor e(p, slot);
        const auto l = e.positionLabels();
        const auto got = l[0] + "," + l[1] + "," + l[2] + "," + l[3];
        const bool good = got == want;
        std::printf("  %-52s %s  (%s)\n", what, good ? "ok" : "FAILED", got.toRawUTF8());
        ok = ok && good;
    };
    expect(0, "1/16,1/8,3/16,1/4", "single, 1/4");
    setParam(p, "division", 2.f);
    expect(0, "1/2,1 bar,1.5 bars,2 bars", "single, 2 bars");
    setParam(p, "division", 6.f); setParam(p, "triplet", 1.f);
    expect(0, "1/32T,1/16T,3/32T,1/8T", "single, 1/8 triplet");
    setParam(p, "mode", 1.f);
    expect(0, ",,,", "single, Hz: no labels");
    for (int s = 1; s <= 3; ++s) expect(s, "1/16,1/8,3/16,1/4", "multiband, linked, default");
    setParam(p, "divM", 6.f); setParam(p, "dotM", 1.f);
    for (int s = 1; s <= 3; ++s) expect(s, "1/32D,1/16D,3/32D,1/8D", "multiband, linked: every band shows the mid rate");
    setParam(p, "mbLink", 0.f); setParam(p, "divL", 4.f); setParam(p, "divH", 7.f); setParam(p, "tripH", 1.f);
    expect(1, "1/8,1/4,3/8,1/2", "multiband, unlinked, low");
    expect(2, "1/32D,1/16D,3/32D,1/8D", "multiband, unlinked, mid");
    expect(3, "1/64T,1/32T,3/64T,1/16T", "multiband, unlinked, high");
    setParam(p, "modeH", 1.f);
    expect(3, ",,,", "multiband, high band in Hz: no labels");
    setParam(p, "mbLink", 1.f); setParam(p, "mbBands", 0.f);
    expect(3, "1/8,1/4,3/8,1/2", "2 bands, linked: follows the low rate");
    return ok;
}

// Ctrl-click (Cmd on macOS) and Alt-click put a knob back to its default.
static bool resetClickRegression()
{
    bool ok = true;
    std::printf("knob reset clicks:\n");
    auto click = [](juce::Slider& s, int mods) {
        const juce::ModifierKeys m(mods | juce::ModifierKeys::leftButtonModifier);
        const auto at = s.getLocalBounds().getCentre().toFloat();
        const auto now = juce::Time::getCurrentTime();
        auto event = [&](juce::Point<float> p, bool dragged) {
            return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), p, m, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                                    &s, &s, now, at, now, 1, dragged);
        };
        juce::Component& c = s;
        c.mouseDown(event(at, false));
        c.mouseDrag(event(at.translated(0.f, -40.f), true));   // a shaky hand must not move it off the default again
        c.mouseUp(event(at.translated(0.f, -40.f), true));
    };
    auto expect = [&](juce::Slider& s, int mods, const char* what) {
        s.setBounds(0, 0, 60, 60);
        s.setRange(-24.0, 24.0, 0.1);
        s.setDoubleClickReturnValue(true, 0.0);   // as the parameter attachment does it
        s.setValue(9.0, juce::dontSendNotification);
        click(s, mods);
        const bool good = std::abs(s.getValue()) < 1e-9;
        std::printf("  %-52s %s\n", what, good ? "ok" : "FAILED");
        ok = ok && good;
    };
    { TrimKnob k; expect(k, juce::ModifierKeys::commandModifier, "gain knob, Ctrl-click (Cmd on macOS)"); }
    { TrimKnob k; expect(k, juce::ModifierKeys::ctrlModifier, "gain knob, the Ctrl key itself"); }
    { TrimKnob k; expect(k, juce::ModifierKeys::altModifier, "gain knob, Alt-click"); }
    { Knob k; k.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag); expect(k, juce::ModifierKeys::commandModifier, "main knob, Ctrl-click (Cmd on macOS)"); }
    { Knob k; k.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag); expect(k, juce::ModifierKeys::altModifier, "main knob, Alt-click"); }
    {   // typing into the value box ends in snapValue(): "nan" and "inf" must leave the knob alone
        Knob k; k.setRange(0.0, 200.0, 0.01); k.setValue(12.0, juce::dontSendNotification);
        bool good = true;
        for (const char* typed : { "nan", "NaN", "inf", "-inf" })
            good = good && k.snapValue(juce::String(typed).getDoubleValue(), juce::Slider::notDragging) >= 0.0
                        && std::isfinite(k.snapValue(juce::String(typed).getDoubleValue(), juce::Slider::notDragging));
        good = good && k.snapValue(std::numeric_limits<double>::quiet_NaN(), juce::Slider::notDragging) == 12.0;
        std::printf("  %-52s %s\n", "typing nan / inf into a knob is ignored", good ? "ok" : "FAILED");
        ok = ok && good;
    }
    return ok;
}

// A stand-in for a DAW that offers right-click options for a parameter: it remembers which parameter was asked about.
struct FakeHostMenus : juce::AudioProcessorEditorHostContext
{
    enum Offer { anItem, noMenu, emptyMenu };
    Offer offer = anItem;
    mutable juce::String asked, ran;

    struct Menu : juce::HostProvidedContextMenu
    {
        const FakeHostMenus& host;
        const juce::String id;
        Menu(const FakeHostMenus& h, juce::String i) : host(h), id(std::move(i)) {}
        juce::PopupMenu getEquivalentPopupMenu() const override
        {
            juce::PopupMenu m;
            if (host.offer == anItem) m.addItem("Create automation clip", true, false, [h = &host, i = id] { h->ran = i; });
            return m;
        }
        void showNativeMenu(juce::Point<int>) const override {}
    };
    std::unique_ptr<juce::HostProvidedContextMenu> getContextMenuForParameter(const juce::AudioProcessorParameter* prm) const override
    {
        const auto* withId = dynamic_cast<const juce::AudioProcessorParameterWithID*>(prm);
        asked = withId != nullptr ? withId->paramID : juce::String();
        if (offer == noMenu) return {};
        return std::make_unique<Menu>(*this, asked);
    }
};

// Right-clicking a knob offers the DAW's options for exactly the parameter that knob is driving at that moment.
static bool hostMenuRegression()
{
    FreeLfoProcessor p;
    p.setRateAndBufferSizeDetails(48000.0, 512);
    p.prepareToPlay(48000.0, 512);
    FakeHostMenus host;
    bool ok = true;
    std::printf("right-click DAW options:\n");
    auto report = [&](bool good, const char* what, const juce::String& detail) {
        std::printf("  %-52s %s  (%s)\n", what, good ? "ok" : "FAILED", detail.toRawUTF8());
        ok = ok && good;
    };

    // every knob on screen, left to right then top to bottom: the parameter its menu asks the DAW about
    auto knobs = [](juce::Component& root) {
        std::vector<ResetClickSlider*> found;
        std::function<void(juce::Component&)> walk = [&](juce::Component& c) {
            for (auto* child : c.getChildren())
                if (child->isVisible()) { if (auto* k = dynamic_cast<ResetClickSlider*>(child)) found.push_back(k); walk(*child); }
        };
        walk(root);
        return found;
    };
    auto expect = [&](const char* what, juce::StringArray want) {
        std::unique_ptr<juce::AudioProcessorEditor> ed(p.createEditor()); // built from the current settings
        ed->setHostContext(&host);
        juce::StringArray got;
        bool offered = true;
        for (auto* k : knobs(*ed))
        {
            host.asked.clear();
            bool listed = false;
            const auto menu = k->buildMenu(); // the iterator only borrows it
            for (juce::PopupMenu::MenuItemIterator it(menu); it.next();)
                if (it.getItem().text == "Create automation clip")
                {
                    listed = true;
                    host.ran.clear();
                    it.getItem().action(); // choosing it must reach the DAW's own action
                    listed = host.ran == host.asked;
                }
            offered = offered && listed;
            got.add(host.asked);
        }
        got.sort(false); want.sort(false);
        report(offered && got == want, what, got.joinIntoString(" "));
        p.editorBeingDeleted(ed.get());
    };

    expect("single, Sync", { "division", "depth", "smooth", "offset", "waveOpacity", "inGain", "outGain" });
    setParam(p, "mode", 1.f);
    expect("single, Hz", { "hz", "depth", "smooth", "offset", "waveOpacity", "inGain", "outGain" });
    setParam(p, "mb", 1.f); // multiband opens on the low band, with the rates linked to the mid band
    expect("multiband, low band, linked rate", { "divM", "depthL", "smoothL", "offsetL", "waveOpacity", "inGain", "outGain" });
    setParam(p, "mbLink", 0.f); setParam(p, "modeL", 1.f);
    expect("multiband, low band, own rate in Hz", { "hzL", "depthL", "smoothL", "offsetL", "waveOpacity", "inGain", "outGain" });
    setParam(p, "linkDepth", 1.f); setParam(p, "linkSmooth", 1.f); setParam(p, "linkOffset", 1.f);
    expect("multiband, linked knobs: the shared (mid) parameter", { "hzL", "depthM", "smoothM", "offsetM", "waveOpacity", "inGain", "outGain" });

    // a DAW with nothing to offer, or no support at all, leaves just our own choices
    std::unique_ptr<juce::AudioProcessorEditor> ed(p.createEditor());
    auto ownOnly = [&](const char* what) {
        bool good = true;
        for (auto* k : knobs(*ed))
        {
            const int own = dynamic_cast<Knob*>(k) != nullptr ? 2 : 1; // the small gain knobs have no typing box
            good = good && k->buildMenu().getNumItems() == own;
        }
        report(good, what, "own choices only");
    };
    ownOnly("DAW without right-click support");
    ed->setHostContext(&host);
    host.offer = FakeHostMenus::noMenu;    ownOnly("DAW returns no menu");
    host.offer = FakeHostMenus::emptyMenu; ownOnly("DAW returns an empty menu");
    p.editorBeingDeleted(ed.get());
    return ok;
}

// A band's line in the frequency strip is its volume: drag, reset, right-click, and a plain click changes nothing.
static bool bandVolumeRegression(const juce::File& dir)
{
    FreeLfoProcessor p;
    p.setRateAndBufferSizeDetails(48000.0, 512);
    p.prepareToPlay(48000.0, 512);
    setParam(p, "mb", 1.f);
    bool ok = true;
    auto check = [&](bool good, const char* what) { std::printf("  %-64s %s\n", what, good ? "ok" : "FAILED"); ok = ok && good; };
    std::printf("band volume lines:\n");

    struct Gestures : juce::AudioProcessorParameter::Listener
    {
        int began = 0, ended = 0;
        void parameterValueChanged(int, float) override {}
        void parameterGestureChanged(int, bool starting) override { (starting ? began : ended)++; }
    } gestures;
    auto* low = p.apvts.getParameter("gainL");
    low->addListener(&gestures);

    FreeLfoEditor ed(p);
    ed.setSize(880, 500);
    BandStrip* strip = nullptr;
    std::function<void(juce::Component&)> walk = [&](juce::Component& c) {
        for (auto* child : c.getChildren()) { if (auto* s = dynamic_cast<BandStrip*>(child)) strip = s; walk(*child); }
    };
    walk(ed);
    check(strip != nullptr, "the frequency strip is there");
    if (strip == nullptr) return false;

    auto value = [&](const char* id) { return p.apvts.getRawParameterValue(id)->load(); };
    auto zero = [&](const char* id) { return std::abs(value(id)) < 0.001f; }; // a host's 0..1 value rounds by a hair
    juce::Point<float> pressed;
    auto event = [&](juce::Point<float> at, juce::ModifierKeys mods, bool dragged) {
        const auto now = juce::Time::getCurrentTime();
        return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), at, mods, 1.f, 0.f, 0.f, 0.f, 0.f,
                                strip, strip, now, pressed, now, 1, dragged);
    };
    const juce::ModifierKeys left { juce::ModifierKeys::leftButtonModifier };
    auto drag = [&](juce::Point<float> from, float dy, juce::ModifierKeys mods) {
        pressed = from;
        strip->mouseDown(event(from, mods, false));
        strip->mouseDrag(event(from.translated(0.f, dy * 0.5f), mods, true));
        strip->mouseDrag(event(from.translated(0.f, dy), mods, true));
        strip->mouseUp(event(from.translated(0.f, dy), mods, true));
    };

    for (int band = 0; band < 3; ++band)
        check(strip->volumeLineAt(strip->volumeHandle(band)) == band, "each band's grip can be grabbed");

    const auto start = strip->volumeHandle(0);
    drag(start, 0.f, left);
    check(zero("gainL") && gestures.began == 0, "a plain click on a line changes nothing");

    drag(start, -7.f, left);
    const float raised = value("gainL");
    check(raised > 3.f && raised < 5.9f, "dragging up turns the band up");
    check(gestures.began == 1 && gestures.ended == 1, "one drag is one edit for the DAW");
    check(std::abs(strip->volumeHandle(0).y - (start.y - 7.f)) < 1.5f, "the line follows the mouse");
    check(zero("gainM") && zero("gainH"), "the other bands stay put");

    drag(strip->volumeHandle(0), -500.f, left);
    check(std::abs(value("gainL") - 6.f) < 0.01f, "it stops at +6 dB");
    drag(strip->volumeHandle(0), 500.f, left);
    check(std::abs(value("gainL") + 12.f) < 0.01f, "and at -12 dB");

    const auto at = strip->volumeHandle(0);
    pressed = at;
    strip->mouseDoubleClick(event(at, left, false));
    check(zero("gainL"), "double-click resets to 0 dB");
    for (int mod : { (int) juce::ModifierKeys::altModifier, (int) juce::ModifierKeys::ctrlModifier, (int) juce::ModifierKeys::commandModifier })
    {
        setParam(p, "gainL", -6.f);
        drag(strip->volumeHandle(0), 0.f, juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier | mod));
        check(zero("gainL"), "Alt, Ctrl and Cmd clicks reset to 0 dB");
    }

    drag(strip->volumeHandle(0), -10.f, juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier | juce::ModifierKeys::shiftModifier));
    check(value("gainL") > 0.5f && value("gainL") < raised * 0.4f, "Shift drags finer");
    setParam(p, "gainL", 0.f);

    FakeHostMenus host;
    ed.setHostContext(&host);
    host.asked.clear();
    const auto menu = strip->volumeMenu(2);
    juce::StringArray items;
    for (juce::PopupMenu::MenuItemIterator it(menu); it.next();) if (! it.getItem().isSeparator) items.add(it.getItem().text);
    check(host.asked == "gainH" && items.joinIntoString("|") == "Reset to 0 dB|Create automation clip", "right-click offers reset and the DAW's options for that band");
    ed.setHostContext(nullptr);

    // where a band line meets a split line, the split wins: dragging there moves the split, not a volume
    const float split = p.apvts.getRawParameterValue("xLow")->load();
    const float splitX = 8.f + (float) (std::log(split / 20.0) / std::log(1000.0)) * (float) (strip->getWidth() - 16); // the strip's log axis
    bool clear = true;
    for (int y = 0; y < strip->getHeight(); ++y)
        for (float dx = -7.f; dx <= 7.f; dx += 1.f) clear = clear && strip->volumeLineAt({ splitX + dx, (float) y }) < 0;
    check(clear, "no volume line can be grabbed on or right beside a split line");
    pressed = { splitX + 3.f, start.y };
    strip->mouseDown(event(pressed, left, false));
    strip->mouseDrag(event(pressed.translated(30.f, -8.f), left, true));
    strip->mouseUp(event(pressed.translated(30.f, -8.f), left, true));
    check(p.apvts.getRawParameterValue("xLow")->load() > split * 1.1f && zero("gainL") && zero("gainM"), "on a split line the split is dragged, not a volume");
    setParam(p, "xLow", split);
    low->removeListener(&gestures);

    // ---- splits: one handle from top to bottom
    std::printf("splitter handles:\n");
    auto* xLow = p.apvts.getParameter("xLow");
    xLow->addListener(&gestures);
    auto hz = [&] { return p.apvts.getRawParameterValue("xLow")->load(); };
    auto lineX = [&] { return strip->splitLineX(0); };
    auto menuWasOpen = [] { const bool open = juce::PopupMenu::dismissAllActiveMenus(); juce::MessageManager::getInstance()->runDispatchLoopUntil(60); return open; };
    menuWasOpen();
    const auto pill = strip->slopeBounds(0);
    const auto tag = strip->frequencyTag(0);
    struct Spot { const char* what; juce::Point<float> at; };
    const Spot spots[] = { { "drag by the line", { lineX(), 62.f } },
                           { "drag from 9 px beside the line", { lineX() - 9.f, 66.f } },
                           { "drag by the slope pill's edge", { pill.getX() + 3.f, pill.getCentreY() } },
                           { "drag by the slope pill's arrow", { pill.getRight() - 6.f, pill.getCentreY() } },
                           { "drag by the frequency tag", { tag.getX() + 4.f, tag.getCentreY() } } };
    for (const auto& spot : spots)
    {
        setParam(p, "xLow", 200.f);
        gestures.began = gestures.ended = 0;
        const float beforeX = lineX();
        pressed = spot.at;
        strip->mouseDown(event(spot.at, left, false));
        strip->mouseDrag(event(spot.at.translated(40.f, 6.f), left, true));
        strip->mouseUp(event(spot.at.translated(40.f, 6.f), left, true));
        const bool followed = std::abs(lineX() - (beforeX + 40.f)) < 1.5f; // by the distance moved: no jump to the pointer
        check(followed && gestures.began == 1 && gestures.ended == 1 && ! menuWasOpen() && zero("gainL") && zero("gainM"), spot.what);
    }
    for (const auto& spot : spots)
    {
        setParam(p, "xLow", 200.f);
        gestures.began = gestures.ended = 0;
        const bool onPill = pill.contains(spot.at);
        pressed = spot.at;
        strip->mouseDown(event(spot.at, left, false));
        strip->mouseDrag(event(spot.at.translated(1.f, 0.f), left, true)); // a shaky click
        strip->mouseUp(event(spot.at.translated(1.f, 0.f), left, true));
        const bool opened = menuWasOpen();
        check(std::abs(hz() - 200.f) < 0.6f && gestures.began == 0 && opened == onPill,
              onPill ? "a click on the slope pill opens its menu and moves nothing" : "a click elsewhere on the split changes nothing");
    }
    xLow->removeListener(&gestures);

    for (int bands : { 1, 0 })
    {
        setParam(p, "mbBands", (float) bands);
        for (int band = 0; band < 3; ++band)
        {
            if (bands == 0 && band == 1) continue;
            const juce::String id = juce::String("solo") + FreeLfoProcessor::bandSuffix(band);
            const auto chip = strip->soloBounds(band);
            bool clear = true;
            for (float x = chip.getX(); x < chip.getRight(); x += 1.f) clear = clear && strip->splitAt({ x, chip.getCentreY() }) < 0;
            drag(chip.getCentre(), 0.f, left);
            const bool on = value(id.toRawUTF8()) > 0.5f;
            drag(chip.getCentre(), 0.f, left);
            check(clear && on && value(id.toRawUTF8()) < 0.5f, "each solo button is clear of the splits and switches");
        }
    }
    setParam(p, "mbBands", 1.f);

    setParam(p, "gainL", 3.5f); setParam(p, "gainM", -8.f); setParam(p, "gainH", -2.f);
    for (const bool dark : { true, false })
    {
        FreeLfoEditor shot(p);
        shot.setDarkMode(dark, false);
        shot.setSize(880, 500);
        save(shot.createComponentSnapshot(shot.getLocalBounds(), true, 2.0f), dir.getChildFile(dark ? "volumes_dark.png" : "volumes_light.png"));
        shot.setDarkMode(true, false);
    }
    setParam(p, "gainL", 6.f); setParam(p, "gainM", -12.f); setParam(p, "gainH", 6.f); setParam(p, "xHigh", 600.f); setParam(p, "xLow", 60.f); setParam(p, "mbEngine", 1.f);
    FreeLfoEditor tight(p);
    tight.setSize(880, 500);
    save(tight.createComponentSnapshot(tight.getLocalBounds(), true, 2.0f), dir.getChildFile("volumes_extremes.png"));
    return ok;
}

// The level meters reach +6 dB, and the clip lamp holds a short over long enough to be seen.
static bool levelMeterRegression(const juce::File& dir)
{
    FreeLfoProcessor p;
    p.setRateAndBufferSizeDetails(48000.0, 512);
    p.prepareToPlay(48000.0, 512);
    bool ok = true;
    auto check = [&](bool good, const char* what) { std::printf("  %-64s %s\n", what, good ? "ok" : "FAILED"); ok = ok && good; };
    std::printf("level meters:\n");
    LevelMeter meter(p, true, "OUT", LevelMeter::multibandTopDb);
    meter.setBounds(0, 0, 22, 240);
    juce::Image sheet(juce::Image::ARGB, 5 * 60, 520, true);
    {
        juce::Graphics g(sheet);
        g.fillAll(theme::window);
        int column = 0;
        for (const float db : { -12.f, -1.f, 0.f, 3.f, 6.f })
        {
            p.meterOut = juce::Decibels::decibelsToGain(db);
            meter.animate();
            check(std::abs(meter.litSteps() - (int) ((db - LevelMeter::bottomDb) / LevelMeter::stepDb)) <= 1, "the bar's height follows the level up to +6 dB");
            g.drawImageAt(meter.createComponentSnapshot(meter.getLocalBounds(), true, 2.0f), 8 + 60 * column++, 20);
        }
    }
    save(sheet, dir.getChildFile("level_meter.png"));
    const int zeroSteps = (int) (-LevelMeter::bottomDb / LevelMeter::stepDb);
    p.meterOut = 1.f; meter.animate();
    check(meter.litSteps() == zeroSteps, "exactly 0 dB ends on the 0 dB line, with nothing above it");
    p.meterOut = 0.97f; meter.animate();
    check(meter.litSteps() <= zeroSteps, "just under 0 dB shows nothing above the line");
    p.meterOut = 1.03f; meter.animate();
    check(meter.litSteps() > zeroSteps, "just over 0 dB reaches into the red");
    check(!meter.isClipLampLit(), "no lamp without a counted over");
    p.oversOut++;
    p.meterOut = 0.1f; // already fallen again by the time the window looks
    meter.animate();
    check(meter.isClipLampLit(), "a short over lights the lamp although the bar has fallen");
    save(meter.createComponentSnapshot(meter.getLocalBounds(), true, 3.0f), dir.getChildFile("level_meter_lamp.png"));
    juce::Thread::sleep(1500);
    meter.animate();
    check(meter.isClipLampLit(), "it is still lit after 1.5 s");
    juce::Thread::sleep(700);
    meter.animate();
    check(!meter.isClipLampLit(), "and off after 2 s");
    {   // Full Band: the scale ends at 0 dB
        LevelMeter single(p, true, "OUT", LevelMeter::fullBandTopDb);
        single.setBounds(0, 0, 22, 240);
        const int full = (int) (-LevelMeter::bottomDb / LevelMeter::stepDb);
        juce::Image pair(juce::Image::ARGB, 120, 520, true);
        juce::Graphics g(pair);
        g.fillAll(theme::window);
        p.meterOut = 1.f; single.animate();
        check(single.litSteps() == full, "Full Band: 0 dB fills the whole bar");
        g.drawImageAt(single.createComponentSnapshot(single.getLocalBounds(), true, 2.0f), 8, 20);
        p.meterOut = 2.f; single.animate();
        check(single.litSteps() == full, "Full Band: above 0 dB the bar stays full");
        p.meterOut = juce::Decibels::decibelsToGain(-18.f); single.animate();
        check(std::abs(single.litSteps() - full / 2) <= 1, "Full Band: -18 dB is half way up");
        g.drawImageAt(single.createComponentSnapshot(single.getLocalBounds(), true, 2.0f), 68, 20);
        p.oversOut++; single.animate();
        check(single.isClipLampLit(), "Full Band: an over still lights the lamp");
        save(pair, dir.getChildFile("level_meter_fullband.png"));
    }
    for (int multi : { 0, 1 }) // in the plugin, a full bar starts and ends level with the curve's 100% and 0%
        for (int height : { 500, 610, 900 })
        {
            setParam(p, "mb", (float) multi);
            FreeLfoEditor ed(p);
            ed.setSize(960, height);
            std::vector<LevelMeter*> meters;
            EnvelopeEditor* graph = nullptr;
            std::function<void(juce::Component&)> walk = [&](juce::Component& c) {
                for (auto* child : c.getChildren())
                {
                    if (! child->isVisible()) continue;
                    if (auto* m = dynamic_cast<LevelMeter*>(child)) meters.push_back(m);
                    if (auto* e = dynamic_cast<EnvelopeEditor*>(child)) graph = e;
                    walk(*child);
                }
            };
            walk(ed);
            bool aligned = graph != nullptr && meters.size() == 2;
            if (aligned)
            {
                const auto plot = ed.getLocalArea(graph, graph->plotBounds());
                for (auto* m : meters)
                {
                    const auto bar = ed.getLocalArea(m, m->barArea());
                    aligned = aligned && std::abs(bar.getY() - plot.getY()) < 0.5f && std::abs(bar.getBottom() - plot.getBottom()) < 0.5f;
                }
            }
            check(aligned, multi ? "Multiband: the meter bars line up with the curve" : "Full Band: the meter bars line up with the curve");
        }
    setParam(p, "mb", 0.f);
    LevelMeter later(p, true, "OUT", LevelMeter::multibandTopDb);
    later.animate();
    check(!later.isClipLampLit(), "a newly opened window does not show old overs");
    return ok;
}

// Linking a Multiband control keeps its caption short; the lit chain beside it says (on hover) what linking does.
static bool linkCaptionRegression()
{
    FreeLfoProcessor p;
    p.setRateAndBufferSizeDetails(48000.0, 512);
    p.prepareToPlay(48000.0, 512);
    setParam(p, "mb", 1.f);
    bool ok = true;
    for (float linked : { 0.f, 1.f })
    {
        for (const char* id : { "mbLink", "linkDepth", "linkSmooth", "linkOffset" }) setParam(p, id, linked);
        FreeLfoEditor ed(p);
        ed.setSize(880, 500);
        juce::StringArray captions;
        int chains = 0;
        std::function<void(juce::Component&)> walk = [&](juce::Component& c) {
            for (auto* child : c.getChildren())
            {
                if (! child->isVisible()) continue;
                if (auto* l = dynamic_cast<juce::Label*>(child); l != nullptr && dynamic_cast<juce::Slider*>(l->getParentComponent()) == nullptr)
                    captions.add(l->getText());
                if (auto* chain = dynamic_cast<LinkButton*>(child)) chains += chain->getTooltip().startsWith("Use the same ") ? 1 : 0;
                walk(*child);
            }
        };
        walk(ed);
        bool good = chains == 4;
        for (const char* name : { "Rate", "Depth", "Smooth", "Offset" }) good = good && captions.contains(name);
        std::printf("  %-64s %s\n", linked > 0.5f ? "linked knobs: short captions, chains explain on hover" : "unlinked knobs: the same short captions",
                    good ? "ok" : "FAILED");
        ok = ok && good;
    }
    return ok;
}

// A press lights the kick button that was pressed, the light fades out in just over a second, and only the last one glows.
static bool kickGlowRegression(const juce::File& dir)
{
    FreeLfoProcessor p;
    p.setRateAndBufferSizeDetails(48000.0, 512);
    p.prepareToPlay(48000.0, 512);
    FreeLfoEditor ed(p);
    ed.setSize(880, 500);
    std::vector<KickButton*> b;
    for (auto* c : ed.getChildren()) if (auto* k = dynamic_cast<KickButton*>(c)) b.push_back(k);
    bool ok = true;
    auto check = [&](bool good, const char* what) { std::printf("  %-64s %s\n", what, good ? "ok" : "FAILED"); ok = ok && good; };
    std::printf("kick button glow:\n");
    check(b.size() == 3 && b[0]->getBottom() <= b[1]->getY() && b[1]->getBottom() <= b[2]->getY()
          && b[0]->getX() == b[1]->getX() && b[1]->getX() == b[2]->getX(), "Simple, Detailed and Maximize, from the top");
    if (b.size() != 3) return false;
    check(b[0]->glowAmount() == 0.f && b[1]->glowAmount() == 0.f, "both are quiet at rest");
    auto wait = [&](int ms) { juce::Thread::sleep(ms); ed.animate(); };
    auto shot = [&](const char* name) { save(ed.createComponentSnapshot({ 560, 400, 320, 100 }, true, 3.0f), dir.getChildFile(name)); };
    shot("kick_glow_0_rest.png");
    b[0]->onClick(); ed.animate();
    check(b[0]->glowAmount() > 0.95f && b[1]->glowAmount() == 0.f, "a press lights that button");
    shot("kick_glow_1_pressed.png");
    wait(700);
    const float half = b[0]->glowAmount();
    check(half > 0.15f && half < 0.85f, "part of the way through it is fading");
    shot("kick_glow_2_fading.png");
    b[1]->onClick(); ed.animate();
    check(b[0]->glowAmount() == 0.f && b[1]->glowAmount() > 0.95f, "only the last one pressed glows");
    wait(1300);
    check(b[1]->glowAmount() == 0.f && ! b[1]->getToggleState(), "after 1.3 seconds it is quiet again, and not switched on");
    return ok;
}

// The polarity switch sits under the gain knobs in both tabs, switches its setting, and covers nothing.
static bool polarityButtonRegression()
{
    FreeLfoProcessor p;
    p.setRateAndBufferSizeDetails(48000.0, 512);
    p.prepareToPlay(48000.0, 512);
    bool ok = true;
    for (float mb : { 0.f, 1.f })
    {
        setParam(p, "mb", mb); setParam(p, "polarity", 0.f);
        FreeLfoEditor ed(p);
        ed.setVisible(true);
        bool good = true;
        for (const auto size : { juce::Point<int> { 880, 500 }, juce::Point<int> { 960, 610 }, juce::Point<int> { 2000, 1300 } })
        {
            ed.setSize(size.x, size.y);
            PolarityButton* button = nullptr;
            std::vector<juce::Component*> others;
            for (auto* c : ed.getChildren())
            {
                if (auto* b = dynamic_cast<PolarityButton*>(c)) button = b;
                else if (c->isVisible() && (dynamic_cast<TrimKnob*>(c) != nullptr || dynamic_cast<ClipButton*>(c) != nullptr)) others.push_back(c);
            }
            good = good && button != nullptr && button->isVisible() && ed.getLocalBounds().contains(button->getBounds())
                   && ed.getComponentAt(button->getBounds().getCentre()) == button && others.size() == (mb > 0.5f ? 3u : 2u);
            for (auto* o : others) good = good && ! o->getBounds().intersects(button->getBounds());
            // the corner you drag to resize the window stays free
            const juce::Rectangle<int> corner(size.x - 16, size.y - 16, 16, 16);
            good = good && ! button->getBounds().intersects(corner);
            for (auto* o : others) good = good && ed.getLocalBounds().contains(o->getBounds()) && ! o->getBounds().intersects(corner);
        }
        for (auto* c : ed.getChildren())
            if (auto* b = dynamic_cast<PolarityButton*>(c))
            {
                b->setToggleState(true, juce::sendNotificationSync);
                good = good && p.apvts.getRawParameterValue("polarity")->load() > 0.5f;
                setParam(p, "polarity", 0.f);
                juce::MessageManager::getInstance()->runDispatchLoopUntil(50);
                good = good && ! b->getToggleState();
            }
        std::printf("  %-64s %s\n", mb > 0.5f ? "polarity switch, multiband: placed, clear and connected" : "polarity switch, full band: placed, clear and connected", good ? "ok" : "FAILED");
        ok = ok && good;
    }
    return ok;
}

// Double-clicking at the 64-point limit adds nothing and says why; older curves with more points stay editable.
static bool pointLimitRegression()
{
    FreeLfoProcessor p;
    p.setRateAndBufferSizeDetails(48000.0, 512);
    p.prepareToPlay(48000.0, 512);
    bool ok = true;
    std::printf("point limit:\n");
    auto check = [&](bool cond, const char* what) { std::printf("  %-60s %s\n", what, cond ? "ok" : "FAILED"); ok = ok && cond; };
    auto flat = [](int n) {   // n points along the middle line
        Envelope e; e.points.clear();
        for (int i = 0; i < n; ++i) e.points.push_back({ (float) i / (float) (n - 1), 0.5f });
        e.normalize();
        return e;
    };
    auto toScreen = [](float x, float y) { return juce::Point<float>(10.f + x * 780.f, 386.f - y * 376.f); };
    p.setEnvelope(flat(63), 0);
    EnvelopeEditor ed(p, 0);
    ed.setBounds(0, 0, 800, 400);
    MouseDriver m { ed };
    auto doubleClick = [&](juce::Point<float> at) { m.downPos = at; ed.mouseDoubleClick(m.make(at, false, juce::ModifierKeys::leftButtonModifier)); };
    auto count = [&] { return (int) p.getEnvelope(0).points.size(); };

    doubleClick(toScreen(0.508f, 0.9f));
    check(count() == 64 && !ed.isShowingLimitNote(), "the 64th point can be added");
    const auto full = p.getEnvelope(0).serialize();
    doubleClick(toScreen(0.31f, 0.15f));
    check(count() == 64 && p.getEnvelope(0).serialize() == full, "a 65th is not added");
    check(ed.isShowingLimitNote(), "and a note says why");
    save(ed.createComponentSnapshot(ed.getLocalBounds(), true, 1.0f), juce::File(g_outDir).getChildFile("point_limit.png"));
    p.undo();
    check(count() == 63, "the refused click left no undo step: undo removes the 64th");
    p.redo();
    doubleClick(toScreen(0.508f, 0.9f));
    check(count() == 63, "a point can still be deleted at the limit");

    p.setEnvelope(flat(100), 0);   // as loaded from a project made before the limit
    EnvelopeEditor old(p, 0);
    old.setBounds(0, 0, 800, 400);
    MouseDriver om { old };
    auto oldClick = [&](juce::Point<float> at) { om.downPos = at; old.mouseDoubleClick(om.make(at, false, juce::ModifierKeys::leftButtonModifier)); };
    oldClick(toScreen(0.31f, 0.15f));
    check(count() == 100 && old.isShowingLimitNote(), "over-limit older curve: unchanged, nothing can be added");
    const auto at = p.getEnvelope(0).points[50];
    oldClick(toScreen(at.x, at.y));
    check(count() == 99, "over-limit older curve: points can be deleted");

    // the preset popup says why it left a file out
    const auto file = PresetMenu::userFolder().getChildFile("zz_too_many.lfocurve");
    file.replaceWithText(presets::toText(flat(80)));
    {
        PaperLookAndFeel laf; laf.applyColours();
        auto panel = PresetMenu::createPanel(p, 0, nullptr, laf);
        save(panel->createComponentSnapshot(panel->getLocalBounds(), true, 1.0f), juce::File(g_outDir).getChildFile("point_limit_presets.png"));
    }
    file.deleteFile();
    return ok;
}

// The coloured output on the graph is input x gain, also for input over 0 dB: the gain is applied first, then the
// picture is cut off at the edge (not the other way round).
static bool loudScopeRegression()
{
    FreeLfoProcessor p;
    p.setRateAndBufferSizeDetails(48000.0, 512);
    p.prepareToPlay(48000.0, 512);
    p.editorOpen.store(true);
    Envelope half; half.points = { { 0.f, 0.5f }, { 1.f, 0.5f } };
    p.setEnvelope(half, 0);
    juce::AudioBuffer<float> buf(2, 512); juce::MidiBuffer midi;
    long t = 0;
    for (int b = 0; b < 400; ++b)
    {
        for (int i = 0; i < 512; ++i, ++t) { const float v = 1.5f * (float) std::sin(2.0 * juce::MathConstants<double>::pi * 200.0 * (double) t / 48000.0); buf.setSample(0, i, v); buf.setSample(1, i, v); }
        p.processBlock(buf, midi);
    }
    EnvelopeEditor ed(p, 0);
    ed.setBounds(0, 0, 800, 400);
    const auto img = ed.createComponentSnapshot(ed.getLocalBounds(), true, 1.0f);
    save(img, juce::File(g_outDir).getChildFile("loud_scope.png"));
    // above the middle only the waveforms have colour (the input is grey): find how high the coloured output reaches
    int top = 400;
    for (int x = 60; x < 740; ++x)
        for (int y = 12; y < top; ++y)
        {
            const auto c = img.getPixelAt(x, y);
            if (c.getSaturation() > 0.45f && c.getBrightness() > 0.35f) { top = y; break; }
        }
    const float height = (386.f - (float) top) / 376.f * 2.f - 1.f; // in the scope's -1 .. +1
    const bool ok = std::fabs(height - 0.75f) < 0.05f;
    std::printf("loud input on the graph:\n  %-52s %s  (reaches %.2f, input 1.5 x gain 0.5 = 0.75)\n", "output drawn as input x gain above 0 dB", ok ? "ok" : "FAILED", height);
    return ok;
}

// The window can be resized: every control must stay inside it, without overlapping, at the smallest and a large size.
static bool resizeRegression()
{
    FreeLfoProcessor p;
    p.setRateAndBufferSizeDetails(48000.0, 512);
    p.prepareToPlay(48000.0, 512);
    bool ok = true;
    std::printf("resizing:\n");
    for (int mb = 0; mb < 2; ++mb)
    {
        FreeLfoEditor ed(p);
        ed.setSize(960, 610);
        if (mb) { setParam(p, "mb", 1.f); juce::MessageManager::getInstance()->runDispatchLoopUntil(300); }
        const int sizes[][2] = { { 880, 500 }, { 960, 610 }, { 1500, 900 }, { 2000, 1300 } };
        for (auto& sz : sizes)
        {
            ed.setSize(sz[0], sz[1]);
            const auto b = ed.getLocalBounds();
            bool inside = true, noOverlap = true;
            std::vector<juce::Rectangle<int>> r;
            for (int i = 0; i < ed.getNumChildComponents(); ++i)
            {
                auto* c = ed.getChildComponent(i);
                if (!c->isVisible()) continue;
                inside = inside && b.contains(c->getBounds());
                if (dynamic_cast<SyncSwitch*>(c) == nullptr && (dynamic_cast<juce::Slider*>(c) || dynamic_cast<juce::ComboBox*>(c) || c->getBounds().getBottom() <= 56)) r.push_back(c->getBounds()); // knobs, dropdowns and every header control
            }
            for (size_t i = 0; i < r.size(); ++i)
                for (size_t j = i + 1; j < r.size(); ++j)
                    if (r[i].intersects(r[j])) noOverlap = false;
            const bool good = inside && noOverlap && ed.getWidth() == sz[0];
            std::printf("  %s %dx%d  %s\n", mb ? "multiband" : "single   ", sz[0], sz[1], good ? "ok" : "FAILED");
            ok = ok && good;
            if (sz[0] == 880 || sz[0] == 1500)
                save(ed.createComponentSnapshot(ed.getLocalBounds(), true, 1.0f),
                     juce::File(g_outDir).getChildFile(juce::String(mb ? "resize_mb_" : "resize_single_") + juce::String(sz[0]) + ".png"));
        }
    }
    setParam(p, "mb", 0.f);
    return ok;
}

// Undo / redo: one step per drag, redo, a new edit clears redo, reset and the Bezier switch are undoable, capped history.
static bool undoRegression()
{
    FreeLfoProcessor p;
    p.setRateAndBufferSizeDetails(48000.0, 512);
    p.prepareToPlay(48000.0, 512);
    EnvelopeEditor ed(p, 0);
    ed.setBounds(0, 0, 800, 400);
    auto toScreen = [](float x, float y) { return juce::Point<float>(10.f + x * 780.f, 386.f - y * 376.f); };
    bool ok = true;
    auto check = [&](bool cond, const char* what) { std::printf("  %-64s %s\n", what, cond ? "ok" : "FAILED"); ok = ok && cond; };
    auto ser = [&](int slot = 0) { return p.getEnvelope(slot).serialize(); };
    std::printf("undo / redo:\n");

    const auto e0 = ser();
    check(!p.canUndo() && !p.canRedo(), "nothing to undo at the start");

    MouseDriver m { ed };
    const auto pt = p.getEnvelope(0).points[2];
    const auto from = toScreen(pt.x, pt.y);
    m.down(from);
    for (int i = 1; i <= 8; ++i) m.drag(from + juce::Point<float>(3.f * (float) i, -2.f * (float) i));
    m.up(from + juce::Point<float>(24.f, -16.f));
    const auto e1 = ser();
    check(e1 != e0, "the drag changed the curve");
    check(p.undoDepth() == 1, "a whole drag is ONE undo step");

    check(p.undo() && ser() == e0, "undo restores the curve exactly");
    check(p.canRedo() && p.redo() && ser() == e1, "redo brings the drag back exactly");

    p.undo();
    const auto q = p.getEnvelope(0).points[3];
    const auto from2 = toScreen(q.x, q.y);
    m.down(from2); m.drag(from2 + juce::Point<float>(0.f, 20.f)); m.up(from2 + juce::Point<float>(0.f, 20.f));
    check(!p.canRedo(), "a new edit after undo clears the redo history");

    // keyboard shortcuts
    const auto afterEdit = ser();
    ed.keyPressed(juce::KeyPress('z', juce::ModifierKeys::commandModifier, 'z'));
    check(ser() == e0, "Cmd+Z undoes");
    ed.keyPressed(juce::KeyPress('z', juce::ModifierKeys::commandModifier | juce::ModifierKeys::shiftModifier, 'z'));
    check(ser() == afterEdit, "Shift+Cmd+Z redoes");

    // reset is one undoable step
    ed.resetCurve();
    const auto afterReset = ser();
    p.undo();
    check(ser() == afterEdit && afterReset != afterEdit, "reset can be undone");

    // the Bezier switch converts every curve; undo puts back curves AND the switch
    const auto before = ser();
    auto* bez = p.apvts.getParameter("bezier");
    bez->setValueNotifyingHost(0.f);
    p.convertCurveMode(false);
    check(ser() != before, "switching to simple mode converted the curve");
    p.undo();
    check(ser() == before && bez->getValue() > 0.5f, "undo restores the curve and the Bezier switch (no double conversion)");
    p.redo();
    check(bez->getValue() < 0.5f, "redo flips the switch back");
    p.undo();

    // capped history
    for (int i = 0; i < 120; ++i)
    {
        auto e = p.getEnvelope(0);
        e.points[2].y = 0.2f + 0.005f * (float) i;
        p.pushUndo(p.captureUndoState());
        p.setEnvelope(e, 0);
    }
    check(p.undoDepth() == FreeLfoProcessor::maxUndo, "history is capped");
    const size_t perEntry = sizeof(FreeLfoProcessor::UndoState) + 4 * p.getEnvelope(0).points.size() * sizeof(EnvPoint);
    std::printf("  about %zu bytes per entry, about %zu KB for a full history\n", perEntry, perEntry * FreeLfoProcessor::maxUndo / 1024);
    return ok;
}

// Presets and copy / paste: apply to the right curve, convert to the current style, undoable, clipboard round trip.
static bool presetRegression()
{
    FreeLfoProcessor p;
    p.setRateAndBufferSizeDetails(48000.0, 512);
    p.prepareToPlay(48000.0, 512);
    bool ok = true;
    auto check = [&](bool cond, const char* what) { std::printf("  %-64s %s\n", what, cond ? "ok" : "FAILED"); ok = ok && cond; };
    std::printf("presets:\n");

    Envelope gate4;
    for (auto& pr : presets::factory()) if (pr.name == "Hard duck") gate4 = pr.env;
    const auto single0 = p.getEnvelope(0).serialize(), mid0 = p.getEnvelope(2).serialize();
    p.applyCurve(gate4, 2);
    check(p.getEnvelope(2).serialize() != mid0, "a preset replaces the chosen band's curve");
    check(p.getEnvelope(0).serialize() == single0, "the other curves are untouched");
    check(std::fabs(p.getEnvelope(2).evaluate(0.30f) - gate4.evaluate(0.30f)) < 1e-4f, "the curve really is the preset");
    p.undo();
    check(p.getEnvelope(2).serialize() == mid0, "applying a preset can be undone");

    // simple style: the preset arrives as simple bends, and still sounds like the same shape
    auto* bez = p.apvts.getParameter("bezier");
    bez->setValueNotifyingHost(0.f);
    Envelope sine;
    for (auto& pr : presets::factory()) if (pr.name == "Sine") sine = pr.env;
    p.applyCurve(sine, 0);
    bool hasHandles = false;
    for (auto& pt : p.getEnvelope(0).points) hasHandles = hasHandles || pt.outDx != 0.f || pt.inDx != 0.f;
    float worst = 0.f;
    for (int i = 0; i <= 100; ++i) worst = std::max(worst, std::fabs(p.getEnvelope(0).evaluate(i / 100.f) - sine.evaluate(i / 100.f)));
    std::printf("  simple-mode conversion of the sine: max error %.3f\n", worst);
    check(!hasHandles && worst < 0.03f, "in simple mode a preset is converted to bends (and stays close)");
    bez->setValueNotifyingHost(1.f);

    // clipboard text
    Envelope back;
    const auto text = presets::toText(p.getEnvelope(1));
    check(presets::fromText(text, back) && back.serialize() == p.getEnvelope(1).serialize(), "copy then paste gives the same curve");
    check(!presets::fromText("not a curve", back), "pasting something else is refused");

    // multiband presets set every band and the band count, as one undo step
    {
        const auto sets = presets::factoryMultiband();
        const BandPreset *three = nullptr, *two = nullptr;
        for (const auto& s : sets) { if (s.three && three == nullptr) three = &s; if (!s.three && two == nullptr) two = &s; }
        auto bands = [&] { return p.apvts.getRawParameterValue("mbBands")->load() > 0.5f ? 3 : 2; };
        auto curves = [&] { juce::String s; for (int k = 0; k < FreeLfoProcessor::numSlots; ++k) s << p.getEnvelope(k).serialize() << "|"; return s; };
        auto follows = [&](int slot, const Envelope& want) {
            float worstGap = 0.f;
            for (int i = 0; i <= 200; ++i) worstGap = std::max(worstGap, std::fabs(p.getEnvelope(slot).evaluate(i / 200.f) - want.evaluate(i / 200.f)));
            return worstGap < 0.03f;
        };
        const auto start = curves();
        const auto singleBefore = p.getEnvelope(0).serialize(), midBefore = p.getEnvelope(2).serialize();
        p.applyBandCurves({ two->low, two->mid, two->high }, false);
        check(bands() == 2 && follows(1, two->low) && follows(3, two->high), "a 2-band preset sets low and high and switches to 2 bands");
        check(p.getEnvelope(2).serialize() == midBefore && p.getEnvelope(0).serialize() == singleBefore, "it leaves the mid and single curves alone");
        const auto afterTwo = curves();
        p.undo();
        check(bands() == 3 && curves() == start, "one undo restores the curves and the band count");
        p.redo();
        check(bands() == 2 && curves() == afterTwo, "redo brings both back");
        p.applyBandCurves({ three->low, three->mid, three->high }, true);
        check(bands() == 3 && follows(1, three->low) && follows(2, three->mid) && follows(3, three->high), "a 3-band preset sets all three and switches to 3 bands");
        p.undo(); p.undo();
        check(bands() == 3 && curves() == start, "undoing both gets back to where we started");
        // an ordinary curve edit must not drag the band count back with it
        p.applyCurve(three->low, 1);
        p.apvts.getParameter("mbBands")->setValueNotifyingHost(0.f);
        p.undo();
        check(bands() == 2, "undoing a single-curve change leaves the band count alone");
        p.apvts.getParameter("mbBands")->setValueNotifyingHost(1.f);
    }

    // user preset files
    const auto f = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("FreeLfoTestPresets");
    f.createDirectory();
    const auto file = f.getChildFile("test-curve.lfocurve");
    file.replaceWithText(text);
    Envelope loaded;
    check(presets::fromText(file.loadFileAsString().trim().toStdString(), loaded) && loaded.serialize() == back.serialize(), "a saved preset file loads back exactly");
    file.deleteFile();
    return ok;
}

// Bezier handles snap to the grid with Option/Alt or Ctrl held, and move freely without.
// Double-click removes a point (not the first / last one); right-click no longer does.
static bool deletePointRegression()
{
    FreeLfoProcessor p;
    p.setRateAndBufferSizeDetails(48000.0, 512);
    p.prepareToPlay(48000.0, 512);
    EnvelopeEditor ed(p, 0);
    ed.setBounds(0, 0, 800, 400);
    auto toScreen = [](float x, float y) { return juce::Point<float>(10.f + x * 780.f, 386.f - y * 376.f); };
    bool ok = true;
    auto check = [&](bool cond, const char* what) { std::printf("  %-64s %s\n", what, cond ? "ok" : "FAILED"); ok = ok && cond; };
    std::printf("deleting points:\n");

    p.setEnvelope(Envelope(), 0);
    p.apvts.getParameter("bezier")->setValueNotifyingHost(1.f);
    const auto before = p.getEnvelope(0);
    const size_t n = before.points.size();
    const auto pt = before.points[2];
    const auto pos = toScreen(pt.x, pt.y);

    MouseDriver m { ed };
    m.down(pos);
    m.ed.mouseUp(m.make(pos, false));
    // (a right-click: press and release with the popup modifier)
    ed.mouseDown(m.make(pos, false, juce::ModifierKeys::rightButtonModifier));
    ed.mouseUp(m.make(pos, false));
    check(p.getEnvelope(0).points.size() == n, "right-click leaves the point alone");

    ed.mouseDoubleClick(m.make(pos, false, juce::ModifierKeys::leftButtonModifier));
    check(p.getEnvelope(0).points.size() == n - 1, "double-click deletes an interior point");

    const auto first = toScreen(before.points.front().x, before.points.front().y);
    ed.mouseDoubleClick(m.make(first, false, juce::ModifierKeys::leftButtonModifier));
    check(p.getEnvelope(0).points.size() == n - 1, "double-click on the first point does not delete it");
    check(p.undo() && p.getEnvelope(0).points.size() == n, "the deletion can be undone");
    return ok;
}

static bool handleSnapRegression()
{
    FreeLfoProcessor p;
    p.setRateAndBufferSizeDetails(48000.0, 512);
    p.prepareToPlay(48000.0, 512);
    EnvelopeEditor ed(p, 0);
    ed.setBounds(0, 0, 800, 400);
    auto toScreen = [](float x, float y) { return juce::Point<float>(10.f + x * 780.f, 386.f - y * 376.f); };
    bool ok = true;
    auto check = [&](bool cond, const char* what) { std::printf("  %-64s %s\n", what, cond ? "ok" : "FAILED"); ok = ok && cond; };
    std::printf("handle snapping:\n");

    p.setEnvelope(Envelope(), 0);
    auto* bez = p.apvts.getParameter("bezier");
    bez->setValueNotifyingHost(1.f);
    const int gx = ed.gridX(), gy = ed.gridY();
    auto onGrid = [&](float x, float y) {
        const float fx = x * gx, fy = y * gy;
        return std::fabs(fx - std::round(fx)) < 1e-3f && std::fabs(fy - std::round(fy)) < 1e-3f;
    };

    MouseDriver m { ed };
    const int sel = 3;                                           // the plateau start: it has a visible out handle
    const auto top = toScreen(p.getEnvelope(0).points[(size_t) sel].x, p.getEnvelope(0).points[(size_t) sel].y);
    m.down(top); m.up(top);                                      // select it
    auto grab = [&](int kind) { const auto h = kind == 2 ? p.getEnvelope(0).outHandle((size_t) sel) : p.getEnvelope(0).inHandle((size_t) sel); return toScreen(h.first, h.second); };

    for (int mode = 0; mode < 3; ++mode)                         // 0 = Alt, 1 = Ctrl, 2 = nothing
    {
        p.setEnvelope(Envelope(), 0);
        const auto start = grab(2);
        const auto target = start + juce::Point<float>(23.7f, 31.3f);   // an off-grid place
        m.down(start);
        if (mode == 0) m.dragAlt(target); else if (mode == 1) m.dragCtrl(target); else m.drag(target);
        m.up(target);
        const auto q = p.getEnvelope(0);
        const auto h = q.outHandle((size_t) sel);
        const bool snapped = onGrid(h.first, h.second);
        std::printf("  %s: handle tip at (%.4f, %.4f)\n", mode == 0 ? "Alt " : mode == 1 ? "Ctrl" : "free", h.first, h.second);
        check(mode == 2 ? !snapped : snapped, mode == 0 ? "Alt snaps the handle tip to the grid" : mode == 1 ? "Ctrl snaps the handle tip to the grid" : "no key: the handle moves freely");
    }
    return ok;
}

// ---------------------------------------------------------------------------------------------
// The README's pictures (docs/images), at twice the size:  LfoSnap <output-dir> readme
// The test sound is made up, but busy like a real bass: a low note, a middle part that changes pitch every 1/32 (so the
// pitch colours change along the cycle) and some grit. It repeats exactly every beat, so the picture has no seam.
// ---------------------------------------------------------------------------------------------
static float readmeSound(double x) // x: position in the beat, 0..1
{
    const double twoPi = 2.0 * juce::MathConstants<double>::pi;
    // eight parts per beat, each leaning to its own pitch: how strong the low note is, the middle part's swings per beat
    // and strength, and the grit
    struct Part { double low; int swings; double mid, grit; };
    static const Part parts[8] = { { .20, 300, .17, .045 }, { .09, 760, .22, .040 }, { .13, 520, .20, .050 }, { .23, 168, .15, .040 },
                                   { .26, 108, .13, .022 }, { .33, 50, .09, .006 }, { .31, 84, .11, .012 }, { .16, 420, .19, .055 } };
    const double at = x * 8.0;
    const int now = juce::jlimit(0, 7, (int) at), next = (now + 1) % 8;
    const double into = at - now, blend = juce::jlimit(0.0, 1.0, (into - 0.88) / 0.12); // a short crossfade into the next part
    auto voice = [&](const Part& q) {
        return q.low * (std::sin(twoPi * 21.0 * x) + 0.22 * std::sin(twoPi * 42.0 * x + 1.1))
               + q.mid * (0.75 + 0.25 * std::sin(twoPi * 16.0 * x)) * std::sin(twoPi * q.swings * x);
    };
    // grit: the same "random" numbers in every beat
    const auto n = (unsigned) (x * 11000.0);
    const unsigned h = (n * 2654435761u) ^ (n >> 3) * 40503u;
    const double grit = ((double) ((h >> 8) & 1023u) / 511.5 - 1.0) * (parts[now].grit * (1.0 - blend) + parts[next].grit * blend);
    return (float) (voice(parts[now]) * (1.0 - blend) + voice(parts[next]) * blend + grit);
}

static float readmeKick(double x)
{
    const double into = x * 60.0 / kTestBpm;
    const double sweep = 48.0 * into + 100.0 * 0.025 * (1.0 - std::exp(-into / 0.025));
    return (float) (0.86 * std::sin(2.0 * juce::MathConstants<double>::pi * sweep) * juce::jmin(1.0, into / 0.002) * std::exp(-into / 0.11));
}

struct ReadmeShot
{
    FreeLfoProcessor p;
    FakeHost host;
    std::unique_ptr<juce::AudioProcessorEditor> ed;
    bool sidechain;

    explicit ReadmeShot(bool withKick) : sidechain(withKick)
    {
        if (withKick)
        {
            juce::AudioProcessor::BusesLayout layout;
            layout.inputBuses = { juce::AudioChannelSet::stereo(), juce::AudioChannelSet::stereo() };
            layout.outputBuses = { juce::AudioChannelSet::stereo() };
            p.setBusesLayout(layout);
        }
        p.setPlayHead(&host);
        p.setRateAndBufferSizeDetails(48000.0, 256);
        p.prepareToPlay(48000.0, 256);
        ed.reset(p.createEditor());
        ed->setSize(960, 610);
        static_cast<FreeLfoEditor&>(*ed).setDarkMode(true, false); // the *-dark pictures; light is the default now
    }
    void block()
    {
        juce::AudioBuffer<float> buf(sidechain ? 4 : 2, 256);
        juce::MidiBuffer midi;
        for (int i = 0; i < 256; ++i)
        {
            const double at = host.ppq + i * host.bpm / 60.0 / 48000.0, x = at - std::floor(at);
            const float v = readmeSound(x);
            buf.setSample(0, i, v); buf.setSample(1, i, v);
            if (sidechain) { const float k = readmeKick(x); buf.setSample(2, i, k); buf.setSample(3, i, k); }
        }
        p.processBlock(buf, midi);
        host.ppq += 256 * host.bpm / 60.0 / 48000.0;
    }
    void settle(int ms)
    {
        for (int done = 0; done < ms; done += 33)
        {
            juce::MessageManager::getInstance()->runDispatchLoopUntil(33);
            static_cast<FreeLfoEditor&>(*ed).animate();
        }
    }
    // play for a while with the window alive (meters, spectrum), ending with the playhead three quarters along
    void play()
    {
        settle(300);
        for (int i = 0; i < 40; ++i) { for (int b = 0; b < 12; ++b) block(); settle(34); }
        while (std::fabs((host.ppq - std::floor(host.ppq)) - 0.74) > 0.012) block();
        settle(70);
    }
    juce::Image picture() { return ed->createComponentSnapshot(ed->getLocalBounds(), true, 2.0f); }
};

static void readmeShots(const juce::File& dir)
{
    {
        ReadmeShot s(false);
        s.play();
        save(s.picture(), dir.getChildFile("single-dark.png"));
        static_cast<FreeLfoEditor&>(*s.ed).setDarkMode(false, false);
        s.play();
        save(s.picture(), dir.getChildFile("single-light.png"));
        static_cast<FreeLfoEditor&>(*s.ed).setDarkMode(true, false);
    }
    {
        ReadmeShot s(false);
        setParam(s.p, "mb", 1.f);
        s.play();
        save(s.picture(), dir.getChildFile("multiband-dark.png"));
        for (int c = 0; c < s.ed->getNumChildComponents(); ++c)
            if (auto* button = dynamic_cast<PresetButton*>(s.ed->getChildComponent(c)))
            {
                auto menu = PresetMenu::open(static_cast<FreeLfoEditor&>(*s.ed), *button, s.p, 1, nullptr, nullptr);
                save(s.picture(), dir.getChildFile("presets-dark.png"));
                break;
            }
        setParam(s.p, "mbEngine", 1.f);
        s.play();
        save(s.picture(), dir.getChildFile("multiband-dyneq-dark.png"));
    }
    for (const bool combined : { false, true })
    {
        ReadmeShot s(true);
        setParam(s.p, "depth", 0.25f); // weak ducking: the sound still sits on the kick, so there is something to show
        s.p.showCombined.store(combined);
        s.play();
        save(s.picture(), dir.getChildFile(combined ? "kick-output-dark.png" : "kick-overlap-dark.png"));
    }
}

int main(int argc, char** argv)
{
    bool buttonsOk = true;
    setenv("FREELFO_NO_PREFS", "1", 1); // never touch the user's saved light / dark preference
    juce::ScopedJuceInitialiser_GUI init;
    const juce::File dir(argc > 1 ? argv[1] : ".");
    g_outDir = dir.getFullPathName();
    if (argc > 2 && juce::String(argv[2]) == "readme") { readmeShots(dir); return 0; }
    constexpr double sr = 48000.0;
    constexpr int bs = 512;

    FreeLfoProcessor p;
    p.setRateAndBufferSizeDetails(sr, bs);
    p.prepareToPlay(sr, bs);
    std::unique_ptr<juce::AudioProcessorEditor> ed(p.createEditor()); // sets editorOpen, so the waveform gets analysed
    ed->setSize(960, 610);

    // Material to look at: a 90 Hz "kick" every half second plus short hi-hat noise bursts
    juce::AudioBuffer<float> buf(2, bs);
    juce::MidiBuffer midi;
    juce::Random rng(5);
    long t = 0;
    // Without a screen nothing drives the window's animation clock, so step it while the message loop runs
    auto settle = [](juce::AudioProcessorEditor& window, int ms) {
        for (int done = 0; done < ms; done += 33)
        {
            juce::MessageManager::getInstance()->runDispatchLoopUntil(33);
            if (auto* lfo = dynamic_cast<FreeLfoEditor*>(&window)) lfo->animate();
        }
    };
    auto run = [&](int blocks) {
        for (int b = 0; b < blocks; ++b)
        {
            for (int i = 0; i < bs; ++i, ++t)
            {
                const double sec = (double) t / sr, inBeat = std::fmod(sec, 0.5);
                float v = (float) (std::sin(2.0 * juce::MathConstants<double>::pi * 90.0 * inBeat) * std::exp(-inBeat * 10.0) * 0.8);
                if (inBeat > 0.25 && inBeat < 0.28) v += (rng.nextFloat() * 2.f - 1.f) * 0.25f;
                buf.setSample(0, i, v); buf.setSample(1, i, v);
            }
            p.processBlock(buf, midi);
        }
    };

    run(400);
    save(ed->createComponentSnapshot(ed->getLocalBounds(), true, 1.0f), dir.getChildFile("single.png"));

    { // a sub bass note that is still sounding when the curve drops: the click risk marker
        for (int b = 0; b < 400; ++b)
        {
            for (int i = 0; i < bs; ++i, ++t)
            {
                const float v = 0.8f * (float) std::cos(2.0 * juce::MathConstants<double>::pi * 50.0 * (double) t / sr);
                buf.setSample(0, i, v); buf.setSample(1, i, v);
            }
            p.processBlock(buf, midi);
        }
        settle(*ed, 500); // the meter eases toward its values
        save(ed->createComponentSnapshot(ed->getLocalBounds(), true, 1.0f), dir.getChildFile("click_risk.png"));
    }

    { // a bass note and a kick routed in through the sidechain: where they overlap in the cycle is hatched
        for (bool mbOn : { false, true })
        {
            FreeLfoProcessor q;
            q.setRateAndBufferSizeDetails(sr, bs);
            juce::AudioProcessor::BusesLayout layout;
            layout.inputBuses = { juce::AudioChannelSet::stereo(), juce::AudioChannelSet::stereo() };
            layout.outputBuses = { juce::AudioChannelSet::stereo() };
            q.setBusesLayout(layout);
            q.prepareToPlay(sr, bs);
            std::unique_ptr<juce::AudioProcessorEditor> qe(q.createEditor());
            qe->setSize(960, 610);
            if (mbOn) setParam(q, "mb", 1.f); else setParam(q, "depth", 0.25f);   // weak ducking: the bass still sits on the kick
            settle(*qe, 300);
            juce::AudioBuffer<float> b4(4, bs);
            long tq = 0;
            for (int blk = 0; blk < 500; ++blk)
            {
                for (int i = 0; i < bs; ++i, ++tq)
                {
                    const double sec = (double) tq / sr, inBeat = std::fmod(sec, 0.5);
                    const float bass = 0.6f * (float) std::sin(2.0 * juce::MathConstants<double>::pi * 55.0 * sec);
                    const float kickSig = (float) (std::sin(2.0 * juce::MathConstants<double>::pi * 60.0 * inBeat) * std::exp(-inBeat * 14.0) * 0.9);
                    b4.setSample(0, i, bass); b4.setSample(1, i, bass); b4.setSample(2, i, kickSig); b4.setSample(3, i, kickSig);
                }
                q.processBlock(b4, midi);
            }
            settle(*qe, 300);
            save(qe->createComponentSnapshot(qe->getLocalBounds(), true, 1.0f), dir.getChildFile(mbOn ? "overlap_multiband.png" : "overlap_single.png"));
            if (! mbOn) // red where the two cancel: the same signals with the input polarity as it is, then reversed
            {
                auto play = [&](const juce::String& name) {
                    for (int blk = 0; blk < 300; ++blk)
                    {
                        for (int i = 0; i < bs; ++i, ++tq)
                        {
                            const double sec = (double) tq / sr, inBeat = std::fmod(sec, 0.5);
                            // 56 Hz fits a whole number of swings into each half-second beat, so every beat meets the kick the same way
                            const float bass = 0.6f * (float) std::sin(2.0 * juce::MathConstants<double>::pi * 56.0 * sec);
                            const float kickSig = (float) (std::sin(2.0 * juce::MathConstants<double>::pi * 60.0 * inBeat) * std::exp(-inBeat * 14.0) * 0.9);
                            b4.setSample(0, i, bass); b4.setSample(1, i, bass); b4.setSample(2, i, kickSig); b4.setSample(3, i, kickSig);
                        }
                        q.processBlock(b4, midi);
                    }
                    settle(*qe, 300);
                    save(qe->createComponentSnapshot(qe->getLocalBounds(), true, 1.0f), dir.getChildFile(name));
                };
                CancelMarkButton* marks = nullptr;
                for (auto* child : qe->getChildren()) if (auto* m = dynamic_cast<CancelMarkButton*>(child)) marks = m;
                play("cancel_off.png");
                if (marks != nullptr) marks->triggerClick();
                settle(*qe, 300);
                buttonsOk = buttonsOk && marks != nullptr && q.showCancel.load();
                std::printf("phase warning button switches the marking: %s\n", marks != nullptr && q.showCancel.load() ? "ok" : "FAILED");
                play("cancel_normal.png");
                setParam(q, "polarity", 1.f);
                play("cancel_reversed.png");
                setParam(q, "polarity", 0.f);
                play("cancel_back.png");
            }
            { // the kick button in the top bar: Multiband goes whole kick -> band's part -> hidden -> whole kick; Full Band shows / hides
                KickViewButton* btn = nullptr;
                for (auto* child : qe->getChildren()) if (auto* k = dynamic_cast<KickViewButton*>(child)) btn = k;
                const juce::String tab = mbOn ? "multiband" : "single";
                if (btn != nullptr)
                {
                    auto shot = [&](const juce::String& name) {
                        settle(*qe, 300);
                        save(qe->createComponentSnapshot(qe->getLocalBounds(), true, 1.0f), dir.getChildFile("kickview_" + name + "_" + tab + ".png"));
                    };
                    using View = KickViewButton::View;
                    auto is = [&](View v, bool whole, bool hidden) { return btn->getView() == v && q.showFullKick.load() == whole && q.hideKick.load() == hidden; };
                    if (mbOn) dynamic_cast<FreeLfoEditor&>(*qe).selectBandForSnapshot(2); // the high band holds hardly any of the kick
                    bool ok = is(mbOn ? View::whole : View::shown, true, false);
                    shot("0");
                    btn->triggerClick(); settle(*qe, 150);
                    if (mbOn)
                    {
                        ok = ok && is(View::shown, false, false);
                        shot("1_band");
                        btn->triggerClick(); settle(*qe, 150);
                    }
                    ok = ok && is(View::hidden, ! mbOn, true);
                    shot("2_hidden");
                    btn->triggerClick(); settle(*qe, 150);
                    ok = ok && is(mbOn ? View::whole : View::shown, true, false);
                    if (mbOn) dynamic_cast<FreeLfoEditor&>(*qe).selectBandForSnapshot(0); // the checks below work on the low band
                    settle(*qe, 300);
                    buttonsOk = buttonsOk && ok;
                    std::printf("kick view button, %s: goes through its views %s\n", tab.toRawUTF8(), ok ? "ok" : "FAILED");
                }
                else { buttonsOk = false; std::printf("kick view button, %s: FAILED (not found)\n", tab.toRawUTF8()); }
            }
            { // kick + output, and the curve hidden, in this tab
                CombinedViewButton* combined = nullptr;
                HideCurveButton* hide = nullptr;
                for (auto* child : qe->getChildren())
                {
                    if (auto* c = dynamic_cast<CombinedViewButton*>(child)) combined = c;
                    if (auto* c = dynamic_cast<HideCurveButton*>(child)) hide = c;
                }
                const juce::String tab = mbOn ? "multiband" : "single";
                if (combined != nullptr && hide != nullptr)
                {
                    auto shot = [&](const juce::String& name) {
                        settle(*qe, 300);
                        save(qe->createComponentSnapshot(qe->getLocalBounds(), true, 1.0f), dir.getChildFile(name + "_" + tab + ".png"));
                    };
                    combined->triggerClick(); shot("combined");
                    hide->triggerClick(); shot("combined_nocurve");
                    const bool both = q.showCombined.load() && q.hideCurve.load();
                    combined->triggerClick(); shot("nocurve");
                    // clicks, drags and double-clicks on the graph must not change a hidden curve
                    EnvelopeEditor* graph = nullptr;
                    std::function<void(juce::Component&)> findGraph = [&](juce::Component& c) {
                        for (auto* child : c.getChildren())
                        {
                            if (auto* g = dynamic_cast<EnvelopeEditor*>(child)) if ((g->getParentComponent() != qe.get()) == mbOn) graph = g;
                            findGraph(*child);
                        }
                    };
                    findGraph(*qe);
                    bool untouched = graph != nullptr;
                    if (graph != nullptr)
                    {
                        const int slot = graph->getSlot();
                        const auto before = q.getEnvelope(slot).serialize();
                        const auto source = juce::Desktop::getInstance().getMainMouseSource();
                        for (float fx : { 0.0f, 0.3f, 0.6f, 1.0f })
                        {
                            const auto plot = graph->plotBounds();
                            const juce::Point<float> at(plot.getX() + fx * plot.getWidth(), plot.getCentreY());
                            auto event = [&](juce::Point<float> pos, int clicks) {
                                return juce::MouseEvent(source, pos, juce::ModifierKeys::leftButtonModifier, 0.f, 0.f, 0.f, 0.f, 0.f, graph, graph,
                                                        juce::Time::getCurrentTime(), at, juce::Time::getCurrentTime(), clicks, false);
                            };
                            graph->mouseDown(event(at, 1));
                            graph->mouseDrag(event(at.translated(30.f, 40.f), 1));
                            graph->mouseUp(event(at.translated(30.f, 40.f), 1));
                            graph->mouseDoubleClick(event(at, 2));
                        }
                        untouched = q.getEnvelope(slot).serialize() == before;
                    }
                    hide->triggerClick(); settle(*qe, 300);
                    const bool back = ! q.showCombined.load() && ! q.hideCurve.load();
                    { // the Snap and playhead buttons switch what they say, and the playhead really leaves the picture
                        SnapButton* snapBtn = nullptr;
                        PlayheadButton* head = nullptr;
                        for (auto* child : qe->getChildren())
                        {
                            if (auto* s = dynamic_cast<SnapButton*>(child)) snapBtn = s;
                            if (auto* h = dynamic_cast<PlayheadButton*>(child)) head = h;
                        }
                        bool good = snapBtn != nullptr && head != nullptr;
                        if (good)
                        {
                            settle(*qe, 200);
                            const auto with = qe->createComponentSnapshot(qe->getLocalBounds(), true, 1.0f);
                            head->triggerClick(); snapBtn->triggerClick(); settle(*qe, 200);
                            const auto without = qe->createComponentSnapshot(qe->getLocalBounds(), true, 1.0f);
                            int changed = 0; // pixels in the graph that differ with the line gone (nothing else is playing)
                            for (int y = 200; y < 460; ++y)
                                for (int x = 30; x < 850; ++x)
                                    if (with.getPixelAt(x, y) != without.getPixelAt(x, y)) ++changed;
                            good = q.hidePlayhead.load() && snapBtn->getToggleState() && changed > 100;
                            save(without, dir.getChildFile("noplayhead_snap_" + tab + ".png"));
                            head->triggerClick(); snapBtn->triggerClick(); settle(*qe, 200);
                            good = good && ! q.hidePlayhead.load() && ! snapBtn->getToggleState();
                        }
                        buttonsOk = buttonsOk && good;
                        std::printf("snap and playhead buttons, %s: %s\n", tab.toRawUTF8(), good ? "ok" : "FAILED");
                    }
                    if (mbOn) // the fullest top bar there is: Dynamic EQ in the smallest window
                    {
                        setParam(q, "mbEngine", 1.f);
                        qe->setSize(880, 500);
                        settle(*qe, 400);
                        save(qe->createComponentSnapshot(qe->getLocalBounds(), true, 1.0f), dir.getChildFile("narrow_dyneq.png"));
                        setParam(q, "mbEngine", 0.f);
                        qe->setSize(960, 610);
                        settle(*qe, 300);
                    }
                    buttonsOk = buttonsOk && both && back && untouched;
                    std::printf("view buttons, %s: switch %s, hidden curve can't be edited %s\n", tab.toRawUTF8(),
                                both && back ? "ok" : "FAILED", untouched ? "ok" : "FAILED");
                }
                else { buttonsOk = false; std::printf("view buttons, %s: FAILED (not found)\n", tab.toRawUTF8()); }
            }

            // the Safe and Precise buttons: press each with a kick on the sidechain, at full depth, and look at the result
            {
                auto* window = dynamic_cast<FreeLfoEditor*>(qe.get());
                std::vector<KickButton*> chips;
                for (auto* child : window->getChildren()) if (auto* b = dynamic_cast<KickButton*>(child)) chips.push_back(b);
                if (chips.size() != 3)
                {
                    std::printf("Auto Curve buttons: FAILED (expected three)\n");
                    buttonsOk = false;
                    continue;
                }
                bool clear = true;
                for (auto* chip : chips) // one-off actions: never a button that stays switched on
                    clear = clear && ! chip->getClickingTogglesState() && ! chip->getToggleState();
                for (const auto size : { juce::Point<int> { 880, 500 }, juce::Point<int> { 2000, 1300 }, juce::Point<int> { 960, 610 } })
                {
                    window->setSize(size.x, size.y);
                    for (auto* chip : chips)
                    {
                        // inside the window and clear of every other control that can be clicked
                        std::function<void(juce::Component&)> walk = [&](juce::Component& c) {
                            for (auto* child : c.getChildren())
                            {
                                if (!child->isVisible() || child == chip) continue;
                                const auto area = window->getLocalArea(child->getParentComponent(), child->getBounds());
                                const bool knob = dynamic_cast<juce::Slider*>(child) != nullptr;
                                // a big knob's bounds are its whole column: what matters is the round knob in the middle
                                const auto hit = knob && area.getWidth() > 70 ? area.withSizeKeepingCentre(76, area.getHeight()) : area;
                                if ((knob || dynamic_cast<juce::Button*>(child) != nullptr) && hit.intersects(chip->getBounds())) clear = false;
                                walk(*child);
                            }
                        };
                        walk(*window);
                        clear = clear && chip->isVisible() && window->getLocalBounds().contains(chip->getBounds());
                    }
                }
                const int slot = mbOn ? 1 : 0;
                setParam(q, "depth", 1.f);
                setParam(q, "depthL", 1.f);
                FakeHost host2;
                host2.bpm = 130.0;
                // a bass that is plucked on every 16th, so there is room for Precise to use
                auto feed = [&](int blocks) {
                    for (int blk = 0; blk < blocks; ++blk)
                    {
                        for (int i = 0; i < bs; ++i, ++tq)
                        {
                            const double sec = (double) tq / sr, inBeat = std::fmod(sec, 60.0 / 130.0);
                            const float bass = (float) (0.75 * std::sin(2.0 * juce::MathConstants<double>::pi * 55.0 * sec) * std::exp(-std::fmod(inBeat, 15.0 / 130.0) / 0.07));
                            const float kickSig = (float) (std::sin(2.0 * juce::MathConstants<double>::pi * 60.0 * inBeat) * std::exp(-inBeat * 9.0) * 0.9);
                            b4.setSample(0, i, bass); b4.setSample(1, i, bass); b4.setSample(2, i, kickSig); b4.setSample(3, i, kickSig);
                        }
                        q.processBlock(b4, midi);
                        host2.ppq += bs * 130.0 / 60.0 / sr;
                    }
                };
                q.setPlayHead(&host2);
                host2.ppq = (double) tq / sr * 130.0 / 60.0;
                feed(300);
                for (auto* chip : chips)
                {
                    if (chip->kind == KickButton::Kind::maximize)
                    {
                        std::printf("Maximize button, %s: %s %s\n", mbOn ? "multiband" : "single", mbOn ? "greyed out" : "available",
                                    chip->isEnabled() != mbOn ? "ok" : "FAILED");
                        buttonsOk = buttonsOk && chip->isEnabled() != mbOn;
                        if (mbOn) continue;
                    }
                    const auto beforeFit = q.getEnvelope(slot).serialize();
                    chip->onClick();
                    const bool made = q.getEnvelope(slot).serialize() != beforeFit && window->currentNote().isEmpty();
                    feed(300); // so the scope shows what the new curve does to the sound
                    settle(*qe, 300);
                    const juce::String name = juce::String("kickfit_") + (mbOn ? "multiband_" : "single_") + (chip->kind == KickButton::Kind::detailed ? "precise" : chip->kind == KickButton::Kind::simple ? "safe" : "maximize") + ".png";
                    save(qe->createComponentSnapshot(qe->getLocalBounds(), true, 1.0f), dir.getChildFile(name));
                    std::printf("%s button, %s: clear of other controls %s, makes a curve without a popup %s  (%d points)\n", chip->kind == KickButton::Kind::detailed ? "Detailed" : chip->kind == KickButton::Kind::simple ? "Simple" : "Maximize",
                                mbOn ? "multiband" : "single", clear ? "ok" : "FAILED", made ? "ok" : "FAILED", (int) q.getEnvelope(slot).points.size());
                    buttonsOk = buttonsOk && clear && made;
                }
                if (! mbOn) // Maximize's two messages, in the narrowest window: they must be readable
                {
                    const auto before = q.getEnvelope(0);
                    window->setSize(880, 500);
                    settle(*qe, 300);
                    const char* texts[] = { "Tip: your sound may fit the kick better with \xC3\x98 IN switched. Try it, play a few beats, press Maximize again.",
                                            "Maximize can't shape this kick yet (long, or several hits). This is Detailed's method." };
                    for (int k = 0; k < 2; ++k)
                    {
                        std::function<void(juce::Component&)> note = [&](juce::Component& c) {
                            for (auto* child : c.getChildren())
                            {
                                if (auto* graph = dynamic_cast<EnvelopeEditor*>(child))
                                    if (graph->getParentComponent() == window) graph->showNote(juce::String::fromUTF8(texts[k]), 8000.0);
                                note(*child);
                            }
                        };
                        note(*window);
                        settle(*qe, 200);
                        save(qe->createComponentSnapshot(qe->getLocalBounds(), true, 2.0f), dir.getChildFile("maximize_note" + juce::String(k) + ".png"));
                    }
                    window->setSize(960, 610);
                    settle(*qe, 300);
                    juce::ignoreUnused(before);
                }
                // when it cannot make a curve it still says why, or the button would seem dead; the next success clears that
                setParam(q, "division", 3.f); setParam(q, "divL", 3.f); setParam(q, "divM", 3.f);   // a bar: four kicks
                feed(1000);
                chips[0]->onClick();
                const bool explains = window->currentNote().contains("hits in one cycle");
                setParam(q, "division", 5.f); setParam(q, "divL", 5.f); setParam(q, "divM", 5.f);
                feed(300);
                chips[0]->onClick();
                const bool cleared = window->currentNote().isEmpty();
                std::printf("kick buttons, %s: a refusal says why %s, the next success clears it %s\n", mbOn ? "multiband" : "single",
                            explains ? "ok" : "FAILED", cleared ? "ok" : "FAILED");
                buttonsOk = buttonsOk && explains && cleared;
                q.setPlayHead(nullptr);
            }
        }
    }

    { // bypass switched on from the parameter side (what the host's bypass button does): the button must light up
        {   // the bypass button must be what a click on it lands on, in both tabs
            auto* fe = dynamic_cast<FreeLfoEditor*>(ed.get());
            (void) fe;
            ed->setVisible(true);   // only so getComponentAt works on this off-screen editor
            for (bool mbOn : { false, true })
            {
                setParam(p, "mb", mbOn ? 1.f : 0.f);
                settle(*ed, 300);
                juce::Component* hit = ed->getComponentAt(ed->getWidth() - 18 - 17, 18 + 18);
                std::printf("bypass click target (%s tab): %s (%s)\n", mbOn ? "multiband" : "single", hit != nullptr && dynamic_cast<juce::ToggleButton*>(hit) != nullptr ? "the bypass button" : "SOMETHING ELSE", hit != nullptr ? typeid(*hit).name() : "none");
            }
            setParam(p, "mb", 0.f);
            settle(*ed, 300);
        }
        setParam(p, "mb", 1.f);
        setParam(p, "clip", 1.f);
        settle(*ed, 300);
        save(ed->createComponentSnapshot(ed->getLocalBounds(), true, 1.0f), dir.getChildFile("clipper_soft.png"));
        setParam(p, "clip", 2.f);
        settle(*ed, 300);
        save(ed->createComponentSnapshot(ed->getLocalBounds(), true, 1.0f), dir.getChildFile("clipper_hard.png"));
        setParam(p, "clip", 0.f);
        setParam(p, "mbEngine", 1.f);
        settle(*ed, 300);
        save(ed->createComponentSnapshot(ed->getLocalBounds(), true, 1.0f), dir.getChildFile("multiband_dyneq.png"));
        setParam(p, "mbEngine", 0.f);
        setParam(p, "mb", 0.f);
        setParam(p, "bypass", 1.f);
        settle(*ed, 300);
        save(ed->createComponentSnapshot(ed->getLocalBounds(), true, 1.0f), dir.getChildFile("bypass_on.png"));
        setParam(p, "bypass", 0.f);
        settle(*ed, 200);
    }

    setParam(p, "mb", 1.f);
    settle(*ed, 300); // lets the tab switch and the band controls rebind
    std::printf("mb raw value after set: %.1f, blockCounter %u\n", p.apvts.getRawParameterValue("mb")->load(), p.blockCounter.load());
    run(400);
    settle(*ed, 100);
    save(ed->createComponentSnapshot(ed->getLocalBounds(), true, 1.0f), dir.getChildFile("multiband.png"));
    for (int i = 0; i < 12; ++i) { run(10); settle(*ed, 40); } // keeps the live spectrum fed
    save(ed->createComponentSnapshot(ed->getLocalBounds(), true, 1.0f), dir.getChildFile("multiband_spectrum.png"));

    // Dark theme: the same two tabs
    {
        auto* fe = static_cast<FreeLfoEditor*>(ed.get());
        fe->setDarkMode(true, false);
        settle(*ed, 300);
        run(30);
        settle(*ed, 100); // the meters redraw on a timer: let them catch up with this audio
        save(ed->createComponentSnapshot(ed->getLocalBounds(), true, 1.0f), dir.getChildFile("dark_multiband.png"));
        setParam(p, "mb", 0.f);
        settle(*ed, 300);
        run(200); // several whole cycles, so no part of the scope still shows earlier material
        settle(*ed, 100); // the meters redraw on a timer: let them catch up with this audio
        save(ed->createComponentSnapshot(ed->getLocalBounds(), true, 1.0f), dir.getChildFile("dark_single.png"));
        for (auto* c : ed->getChildren())   // the first knob is Rate: open its type-in box
            if (auto* k = dynamic_cast<Knob*>(c)) { k->showTextBox(); break; }
        settle(*ed, 200);
        save(ed->createComponentSnapshot(ed->getLocalBounds(), true, 1.0f), dir.getChildFile("knob_typein.png"));
        juce::Component::unfocusAllComponents();
        settle(*ed, 200);
        fe->setDarkMode(false, false);
        settle(*ed, 200);
        run(30);
        settle(*ed, 100); // the meters redraw on a timer: let them catch up with this audio
        save(ed->createComponentSnapshot(ed->getLocalBounds(), true, 1.0f), dir.getChildFile("light_single.png"));
        setParam(p, "mb", 1.f);
        settle(*ed, 300);
        run(30);
    }

    // Make the bands' curves different so the faint reference curves are easy to see, then look at the mid band
    {
        Envelope dip; dip.points = { { 0.f, 1.f }, { 0.25f, 0.2f }, { 0.5f, 1.f }, { 0.75f, 0.2f }, { 1.f, 1.f } };
        Envelope saw; saw.points = { { 0.f, 0.f }, { 0.99f, 1.f }, { 1.f, 1.f } };
        p.setEnvelope(dip, 2);
        p.setEnvelope(saw, 3);
        static_cast<FreeLfoEditor*>(ed.get())->selectBandForSnapshot(1);
        settle(*ed, 300);
        run(50);
        save(ed->createComponentSnapshot(ed->getLocalBounds(), true, 1.0f), dir.getChildFile("multiband_mid.png"));
        static_cast<FreeLfoEditor*>(ed.get())->selectBandForSnapshot(2);
        settle(*ed, 300);
        run(50);
        save(ed->createComponentSnapshot(ed->getLocalBounds(), true, 1.0f), dir.getChildFile("multiband_high.png"));
        static_cast<FreeLfoEditor*>(ed.get())->selectBandForSnapshot(0);
    }

    // Simple mode with the sharpest bends: a hard "knee" up, then a quick drop
    {
        setParam(p, "bezier", 0.f);
        Envelope sharp; sharp.points = { { 0.f, 0.f }, { 0.5f, 1.f }, { 1.f, 0.f } };
        sharp.bendSegmentThrough(0, 0.8f, 0.01f);   // slow, then abrupt rise at the end of the segment
        sharp.bendSegmentThrough(1, 0.1f, 0.01f);   // abrupt drop right after the peak
        p.setEnvelope(sharp, 1);
        // no display refresh runs headless, so hop to another band and back to make the editor reload this curve
        static_cast<FreeLfoEditor*>(ed.get())->selectBandForSnapshot(1);
        settle(*ed, 150);
        static_cast<FreeLfoEditor*>(ed.get())->selectBandForSnapshot(0);
        settle(*ed, 300);
        run(20);
        save(ed->createComponentSnapshot(ed->getLocalBounds(), true, 1.0f), dir.getChildFile("simple_sharp.png"));
        setParam(p, "bezier", 1.f);
    }

    // Flip the switch: the default Bezier pump curve is converted to a single bend and stays editable
    {
        p.setEnvelope(Envelope(), 1);                    // the default pump, shaped with Bezier handles
        setParam(p, "bezier", 0.f);
        p.convertCurveMode(false);
        static_cast<FreeLfoEditor*>(ed.get())->selectBandForSnapshot(1);
        settle(*ed, 150);
        static_cast<FreeLfoEditor*>(ed.get())->selectBandForSnapshot(0);
        settle(*ed, 300);
        run(20);
        save(ed->createComponentSnapshot(ed->getLocalBounds(), true, 1.0f), dir.getChildFile("converted_to_simple.png"));
        setParam(p, "bezier", 1.f);
        p.convertCurveMode(true);
    }

    setParam(p, "slopeLow", 5.f);  // 96 dB/oct on the low split
    setParam(p, "soloL", 1.f); setParam(p, "soloM", 1.f); // and two bands soloed at once
    setParam(p, "slopeHigh", 0.f); // 6 dB/oct on the high split
    settle(*ed, 300);
    run(100);
    save(ed->createComponentSnapshot(ed->getLocalBounds(), true, 1.0f), dir.getChildFile("multiband_slopes.png"));
    {
        // the reported case: the last edge pushed to its maximum steepness (handles straight up at the right edge)
        FreeLfoProcessor sp;
        sp.setRateAndBufferSizeDetails(48000.0, 512);
        sp.prepareToPlay(48000.0, 512);
        Envelope steep; steep.points = { { 0.f, 0.f, 0.f, 0.f, 0.1f, 0.5f },
                                        { 0.9f, 1.f, -0.2f, 0.f, 0.1f, 0.f },
                                        { 1.f, 0.f, -0.0001f, 1.f, 0.f, 0.f } };
        sp.setEnvelope(steep, 0);
        EnvelopeEditor ed2(sp, 0);
        ed2.setBounds(0, 0, 400, 300);
        save(ed2.createComponentSnapshot(ed2.getLocalBounds(), true, 2.0f), dir.getChildFile("steep_end.png"));
    }
    // Run every group even if an earlier check failed.
    bool passed = buttonsOk;
    passed &= handleNudgeRegression();
    passed &= edgeHandleRegression(dir);
    passed &= rejoinHandleRegression();
    passed &= hiddenHandleRegression();
    passed &= viewLabelRegression();
    passed &= hideShowRegression();
    passed &= newPointRegression();
    passed &= endHandleRegression();
    passed &= seamRegression();
    passed &= snapRegression();
    passed &= rateReadoutRegression();
    passed &= gridStopsRegression();
    passed &= themeRegression();
    passed &= offsetPreviewRegression(dir);
    passed &= headerRegression(dir, false);
    passed &= headerRegression(dir, true);
    passed &= gridContrastRegression();
    {   // the preset popup, rendered headless
        PaperLookAndFeel laf;
        FreeLfoProcessor pp;
        for (int dark = 0; dark < 2; ++dark)
        {
            theme::setDark(dark == 1);
            laf.applyColours();
            auto panel = PresetMenu::createPanel(pp, 0, nullptr, laf);
            save(panel->createComponentSnapshot(panel->getLocalBounds(), true, 2.0f), dir.getChildFile(dark ? "preset_popup_dark.png" : "preset_popup_light.png"));
        }
        theme::setDark(true);
    }
    {   // the popup open inside the editor: it must drop down from the button
        FreeLfoProcessor pp;
        pp.setRateAndBufferSizeDetails(48000.0, 512);
        pp.prepareToPlay(48000.0, 512);
        FreeLfoEditor fe(pp);
        fe.setSize(960, 610);
        fe.getChildComponent(0); // (layout is done by setSize)
        juce::Component* btn = nullptr;
        for (int i = 0; i < fe.getNumChildComponents(); ++i) if (dynamic_cast<PresetButton*>(fe.getChildComponent(i))) btn = fe.getChildComponent(i);
        if (btn != nullptr)
        {
            auto popup = PresetMenu::open(fe, *btn, pp, 0, nullptr, nullptr);
            save(fe.createComponentSnapshot(fe.getLocalBounds(), true, 1.0f), dir.getChildFile("preset_popup_open.png"));
            popup.reset();
            // the multiband popup, at the smallest window size, in both themes
            fe.setSize(880, 500);
            for (const bool dark : { true, false })
            {
                fe.setDarkMode(dark, false);
                auto mbPopup = PresetMenu::open(fe, *btn, pp, 1, nullptr, nullptr);
                save(fe.createComponentSnapshot(fe.getLocalBounds(), true, 2.0f), dir.getChildFile(dark ? "preset_popup_multiband.png" : "preset_popup_multiband_light.png"));
            }
        }
    }
    passed &= resizeRegression();
    passed &= labelRegression();
    passed &= resetClickRegression();
    passed &= hostMenuRegression();
    passed &= pointLimitRegression();
    passed &= loudScopeRegression();
    passed &= undoRegression();
    passed &= presetRegression();
    passed &= handleSnapRegression();
    passed &= deletePointRegression();
    designShots(dir);
    menuShots(dir);
    passed &= bandVolumeRegression(dir);
    passed &= levelMeterRegression(dir);
    passed &= linkCaptionRegression();
    passed &= kickGlowRegression(dir);
    passed &= polarityButtonRegression();
    passed &= modeSelectorRegression();
    passed &= rateControlsRegression(dir);
    passed &= frameRateRegression(dir);
    passed &= engineMenuRegression();
    passed &= triggerPanelRegression(dir);
    passed &= alignPanelRegression(dir);
    passed &= triggerMarkerRegression(dir);
    return passed ? 0 : 1;
}
