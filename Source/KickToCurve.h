#pragma once
// "Curve from kick": turns one LFO cycle of the sidechain signal into an editable starting curve.
// Three styles:
//   safe    - 3 to 6 points: fully ducked while the kick is strong, then one smooth rise. Leaves the kick plenty of room.
//   precise - up to 16 points, and it looks at both signals: at every moment it ducks your sound only as far as needed for
//             the kick and your sound to fit together. Where your sound is quiet, or the kick has faded enough, it is left
//             alone. Both are measured against their own peaks (so routing levels do not matter), i.e. as if they sit
//             equally loud in the mix: their peaks added together stay at about that level.
//   maximize - fit a smooth gain curve to measured peak and cancellation limits over recent cycles.
// Pure C++ (no JUCE) so it can be unit-tested anywhere. It runs once per button press, never on the audio thread.
//
// The input is the loudest absolute sample in each slice of the cycle (the same slices the scope draws). From that:
//   1. a loudness outline: gaps between the swings of the waveform are filled in, so a low kick reads as one shape
//   2. safe: duck = how loud the outline is, relative to its own peak (fully ducked from 70%, untouched below 10%), and
//      never less than anything later in the hit; one Bezier segment is fitted to the way it fades
//      precise: curve = (1 - kick outline) / your sound's outline, at most 1 (the lowest 5% of the kick counts as
//      silence, and its loudest moment is always fully ducked), followed with as few points as will stay close to it
//   3. as in the factory shapes, a short drop back down just before the next hit
// Where precise finds no single hit with a clear fade (a long kick, or a few hits in one cycle), it instead follows the
// room through the whole cycle (detail::wholeCycle), if that gives a curve worth having.
#include <algorithm>
#include <cmath>
#include <vector>
#include "Envelope.h"

namespace kickfit
{
    enum class Style { safe, precise, maximize }; // maximize: Full Band (like precise, but from `opening`)

    enum class Status
    {
        ok,
        noSidechain,   // nothing is connected to the sidechain input
        notReady,      // a whole cycle has not been recorded at the current rate yet
        quiet,         // silence
        bandQuiet,     // multiband: the kick has next to nothing in this band
        noGaps,        // it never fades far enough to have a shape (a bass line, noise, a very long tail)
        severalHits,   // more than one hit in a cycle
        crossesLoop    // the hit starts late in the cycle and is still ringing when it starts again
    };

    struct Result
    {
        Status status = Status::quiet;
        int hits = 0;
        bool soundHeard = false;   // precise: the sound being ducked was audible, so the curve takes it into account
        bool wholeCycle = false;   // the curve came from the whole-cycle method (long kick, several hits), which ignores `opening`
        bool flipHelps = false;    // maximize: reversing polarity would retain more sound energy
        Envelope curve;   // only meaningful when status is ok
    };

    constexpr float silence = 0.01f;          // -40 dB: anything below this is not a kick
    constexpr float duckFrom = 0.10f;         // outline (share of its peak) where ducking starts ...
    constexpr float duckFully = 0.70f;        // ... and where the curve is all the way down
    constexpr float preciseFloor = 0.05f;     // precise: outline below this share of the peak counts as silence
    constexpr int preciseKnots = 10;          // precise: the most points it adds inside the fade
    constexpr int openingKnots = 11;          // maximize: the most points it adds inside the fade
    constexpr float preciseClose = 0.015f;    // Detailed stops adding once the curve is this close
    constexpr float openingClose = 0.04f;     // Maximize: allow 4% below the target, 2% above before adding a point
    constexpr double openingHold = 0.030;     // maximize: fully ducked for this long after the hit starts (its punch) ...
    constexpr double openingRise = 0.022;     // time for a full-scale change in the gain target
    constexpr float flipWorthIt = 0.08f;      // minimum relative gain in retained sound energy for a polarity tip
    constexpr float onBeatEarly = 0.08f;      // a hit this close to the loop point (before it) ...
    constexpr float onBeatLate = 0.06f;       // ... or this close after it counts as "on the beat"
    constexpr int wholeMostHits = 4;          // precise, whole cycle: the most hits it takes on in one cycle ...
    constexpr int wholeKnots = 14;            // ... with at most this many points between the two ends (16 in all, drop included)
    constexpr float wholeRise = 0.25f;        // ... a hit starts where the loudness climbs this much within 25 ms
    constexpr float wholeDips = 0.7f;         // ... and between hits it must fall at least to here
    constexpr float wholeLeaves = 0.25f;      // ... refused if the curve never opens at least this far,
    constexpr float wholeSlack = 0.15f;       // ... or sits more than this above the room there is
    constexpr float wholeMayMiss = 0.05f;     // ... in more than this share of the cycle,
    constexpr float wholeMayMissOnKick = 0.15f; // or of the time the kick is sounding (short hits are a small part of a cycle)
    constexpr float preciseSoundWide = 2.5f;  // precise: the sound's outline bridges gaps this much wider than the kick's (~33 ms)
    constexpr double preciseBlur = 0.008;     // precise: a hit that seems this many seconds early is really on the beat

    // precise: the room a kick at this level (share of its peak) leaves. Under the floor it is silence; from twice the
    // floor up it is exactly what is left; in between the two join without a step.
    inline float freeBeside(float kick)
    {
        if (kick <= preciseFloor) return 1.f;
        if (kick >= 2.f * preciseFloor) return std::max(0.f, 1.f - kick);
        return 1.f - 2.f * (kick - preciseFloor);
    }

    namespace detail
    {
        // circular running maximum / minimum / average over +-radius slices
        template <class Op>
        std::vector<float> window(const std::vector<float>& in, int radius, Op op)
        {
            const int n = (int) in.size();
            std::vector<float> out((size_t) n);
            for (int i = 0; i < n; ++i)
            {
                float v = in[(size_t) i];
                for (int k = -radius; k <= radius; ++k)
                    if (k != 0) v = op(v, in[(size_t) (((i + k) % n + n) % n)]);
                out[(size_t) i] = v;
            }
            return out;
        }

        // Fills the gaps between a waveform's swings (down to about 20 Hz with a 13 ms radius), then takes the corners off
        inline std::vector<float> outline(const std::vector<float>& raw, int radius)
        {
            const int n = (int) raw.size();
            auto filled = window(raw, radius, [](float a, float b) { return std::max(a, b); });
            filled = window(filled, radius, [](float a, float b) { return std::min(a, b); });
            const int r = std::max(1, radius / 3);
            std::vector<float> smooth((size_t) n);
            for (int i = 0; i < n; ++i)
            {
                float sum = 0.f;
                for (int k = -r; k <= r; ++k) sum += filled[(size_t) (((i + k) % n + n) % n)];
                smooth[(size_t) i] = sum / (float) (2 * r + 1);
            }
            return smooth;
        }

        inline float cubic(float a, float b, float c, float d, float t)
        {
            const float u = 1.f - t;
            return u * u * u * a + 3.f * u * u * t * b + 3.f * u * t * t * c + t * t * t * d;
        }

        struct Handles { float x1, y1, x2, y2; };   // a unit Bezier from (0, 0) to (1, 1)

        // The handles whose curve follows `target` (evenly spaced over the segment) most closely
        inline Handles fit(const std::vector<float>& target)
        {
            constexpr int samples = 48, steps = 64;
            float want[samples + 1];
            const int last = (int) target.size() - 1;
            for (int i = 0; i <= samples; ++i)
            {
                const float f = (float) i / samples * (float) last;
                const int a = (int) f, b = std::min(last, a + 1);
                want[i] = target[(size_t) a] + (target[(size_t) b] - target[(size_t) a]) * (f - (float) a);
            }
            const float xs[] = { 0.f, 0.15f, 0.3f, 0.45f, 0.6f, 0.8f };
            const float ys[] = { 0.f, 0.2f, 0.4f, 0.6f, 0.8f, 1.f };
            Handles best { 1.f / 3.f, 1.f / 3.f, 2.f / 3.f, 2.f / 3.f };
            float bestError = 1e9f;
            for (float x1 : xs) for (float y1 : ys) for (float dx2 : xs) for (float y2 : ys)
            {
                const float x2 = 1.f - dx2;
                float error = 0.f, px = 0.f, py = 0.f;
                int next = 0;
                for (int s = 1; s <= steps && error < bestError; ++s)
                {
                    const float t = (float) s / steps;
                    const float x = cubic(0.f, x1, x2, 1.f, t), y = cubic(0.f, y1, y2, 1.f, t);
                    while (next <= samples && (float) next / samples <= x + 1e-6f)
                    {
                        const float at = (float) next / samples;
                        const float v = x - px > 1e-6f ? py + (y - py) * (at - px) / (x - px) : y;
                        error += (v - want[next]) * (v - want[next]);
                        ++next;
                    }
                    px = x; py = y;
                }
                if (error < bestError) { bestError = error; best = { x1, y1, x2, y2 }; }
            }
            return best;
        }

        inline EnvPoint at(float x, float y) { EnvPoint p; p.x = x; p.y = y; return p; }

        // Precise: a smooth curve through a few points of `target` (one value per slice, from 0 up to 1), adding a point
        // wherever it is furthest off. Tangents are chosen so that it never overshoots between two points.
        inline std::vector<EnvPoint> follow(const std::vector<float>& target, int firstSlice, int slices,
                                            const std::vector<int>& must = {}, int budget = preciseKnots, int openingGuard = 0)
        {
            const int last = (int) target.size() - 1;
            // Maximize uses the time span of its local minimum, and prioritises
            // points where the approximation would let too much sound through.
            const bool maximize = openingGuard > 0;
            const int apart = maximize ? std::clamp(openingGuard, 2, std::max(2, slices / 50)) : std::max(3, slices / 50);
            std::vector<int> knots { 0, last };
            for (int k : must) // knots it has to have (sorted), where they keep their distance
                if (k - knots[knots.size() - 2] >= apart && last - k >= apart) knots.insert(knots.end() - 1, k);
            std::vector<float> slope;   // per slice, at each knot
            auto tangents = [&] {
                const size_t count = knots.size();
                std::vector<float> d(count - 1);
                for (size_t i = 0; i + 1 < count; ++i)
                    d[i] = (target[(size_t) knots[i + 1]] - target[(size_t) knots[i]]) / (float) (knots[i + 1] - knots[i]);
                slope.assign(count, 0.f);
                if (! maximize) slope[0] = d[0]; // Maximize eases out of the silent hold
                for (size_t i = 1; i + 1 < count; ++i)
                    if (d[i - 1] * d[i] > 0.f) slope[i] = 2.f * d[i - 1] * d[i] / (d[i - 1] + d[i]);
            };
            auto valueAt = [&](size_t seg, int i) {
                const int a = knots[seg], b = knots[seg + 1];
                const float w = (float) (b - a), t = (float) (i - a) / w;
                const float y0 = target[(size_t) a], y1 = target[(size_t) b];
                return cubic(y0, y0 + slope[seg] * w / 3.f, y1 - slope[seg + 1] * w / 3.f, y1, t);
            };
            for (;;)
            {
                tangents();
                if ((int) knots.size() >= budget + 2) break;
                float worst = maximize ? openingClose : preciseClose;
                int where = -1;
                size_t seg = 0;
                for (size_t s = 0; s + 1 < knots.size(); ++s)
                    for (int i = knots[s] + apart; i <= knots[s + 1] - apart; ++i)
                    {
                        const float delta = valueAt(s, i) - target[(size_t) i];
                        const float error = maximize && delta > 0.f ? 2.f * delta : std::fabs(delta);
                        if (error > worst) { worst = error; where = i; seg = s; }
                    }
                if (where < 0) break;
                knots.insert(knots.begin() + (long) seg + 1, where);
            }

            std::vector<EnvPoint> points;
            for (int i : knots) points.push_back(at((float) (firstSlice + i) / (float) slices, std::clamp(target[(size_t) i], 0.f, 1.f)));
            for (size_t s = 0; s + 1 < knots.size(); ++s)
            {
                const float third = (float) (knots[s + 1] - knots[s]) / 3.f, dx = third / (float) slices;
                points[s].outDx = dx;
                points[s].outDy = std::clamp(slope[s] * third, -points[s].y, 1.f - points[s].y);
                points[s + 1].inDx = -dx;
                points[s + 1].inDy = std::clamp(-slope[s + 1] * third, -points[s + 1].y, 1.f - points[s + 1].y);
            }
            return points;
        }

        // Where kicks start: the loudness climbs by a quarter of the peak or more within 25 ms, to at least half of it.
        // A steady bass note or a slow swell has no such place.
        inline std::vector<int> attacks(const std::vector<float>& outline, double sliceSeconds)
        {
            const int n = (int) outline.size();
            const int within = std::clamp((int) std::lround(0.025 / sliceSeconds), 2, n / 8);
            auto climbs = [&](int i) { const float to = outline[(size_t) ((i + within) % n)]; return to >= 0.5f && to - outline[(size_t) i] >= wholeRise; };
            int start = 0;
            while (start < n && climbs(start)) ++start;   // begin outside a climb, so none is counted twice
            std::vector<int> found;
            if (start == n) return found;
            for (int k = 1; k <= n; ++k)
            {
                const int i = (start + k) % n;
                if (! climbs(i) || climbs((i + n - 1) % n)) continue;
                // the hit starts at the foot of the climb's steepest part (not at the quietest slice before it: in the tail of
                // the hit before, that can be well ahead of this one)
                auto step = [&](int j) { return outline[(size_t) ((j + 1) % n)] - outline[(size_t) (j % n)]; };
                int steepest = i;
                for (int j = i; j < i + 2 * within; ++j) if (step(j % n) > step(steepest)) steepest = j % n;
                const float slope = step(steepest);
                int low = steepest;
                for (int j = 0; j < within && step((low + n - 1) % n) > 0.15f * slope; ++j) low = (low + n - 1) % n;
                bool near = false;
                for (int f : found) near = near || std::min((low - f + n) % n, (f - low + n) % n) < 2 * within;
                if (! near) found.push_back(low);
            }
            std::sort(found.begin(), found.end());
            return found;
        }

        // precise only, for what one-hit-and-a-fade cannot describe: a kick that is still loud when the next one starts,
        // or a few hits in one cycle. The curve follows the room the kick leaves right through the cycle. It is only
        // offered when that works: something real to shape (kicks with a sharp start, which die down to some degree), room
        // actually left for the sound, and a curve that stays close to that room. Otherwise it returns false.
        inline bool wholeCycle(const std::vector<float>& outline, const std::vector<float>& busy, double cycleSeconds, Envelope& out, int& hits)
        {
            const int n = (int) outline.size();
            const double sliceSeconds = cycleSeconds / n;
            if (*std::min_element(outline.begin(), outline.end()) > wholeDips) return false;   // never dies down: a bass line, noise
            const auto starts = attacks(outline, sliceSeconds);
            hits = (int) starts.size();
            if (hits < 1 || hits > wholeMostHits) return false;

            const int soften = std::max(1, (int) std::lround(0.0065 / sliceSeconds));
            std::vector<float> room((size_t) n);
            for (int i = 0; i < n; ++i)
            {
                float loud = 0.f;
                for (int j = -soften; j <= soften; ++j) loud = std::max(loud, outline[(size_t) (((i + j) % n + n) % n)]);
                const float spare = freeBeside(loud);
                room[(size_t) i] = spare >= 1.f ? 1.f : std::clamp(spare / std::max(busy[(size_t) i], 0.001f), 0.f, 1.f);
            }

            // is one of the hits on the beat (just before or after the loop point)?
            int beatHit = -1;
            for (int h : starts)
                if ((float) h / n <= onBeatLate || (float) h / n >= 1.f - onBeatEarly) beatHit = h;
            const float dropLength = std::clamp((float) (0.012 / cycleSeconds), 0.015f, 0.035f);
            float dropAt = 1.f - dropLength;
            bool reallyEarly = false;
            if (beatHit >= n / 2)
            {
                const float onset = (float) beatHit / n;
                reallyEarly = (double) (1.f - onset) * cycleSeconds > preciseBlur;
                if (reallyEarly) dropAt = onset - dropLength;
            }

            // what to follow: the whole circle, or (a hit on the beat) up to the drop that leads back into it
            const int last = beatHit >= 0 ? std::clamp((int) (dropAt * (float) n), 8, n - 1) : n;
            std::vector<float> target((size_t) last + 1);
            for (int i = 0; i <= last; ++i) target[(size_t) i] = room[(size_t) (i % n)];
            if (beatHit >= 0) // the cycle starts on a hit: as low as the room is while that hit sets in
            {
                float low = 1.f;
                for (int i = 0; i <= std::min(last, 2 * soften + 2); ++i) low = std::min(low, room[(size_t) i]);
                target[0] = low;
            }

            // each later hit needs a point where the curve starts down and one where it has arrived
            const int apart = std::max(3, n / 50), dropSlices = std::max(apart, (int) std::lround(0.012 / sliceSeconds));
            std::vector<int> must;
            for (int h : starts)
            {
                if (h == beatHit || h < apart || h > last - apart) continue;
                const int from = std::max(0, h - soften - 2), to = std::min(last, h + (int) std::lround(0.03 / sliceSeconds));
                float low = 1.f;
                for (int i = from; i <= to; ++i) low = std::min(low, target[(size_t) i]);
                int arrived = from;
                while (arrived < to && target[(size_t) arrived] > low + 0.05f) ++arrived;
                if (arrived - dropSlices > 0) must.push_back(arrived - dropSlices);
                must.push_back(arrived);
            }

            // (a hit on the beat needs up to two more points for its drop and the way back, so those are kept aside)
            auto points = follow(target, 0, n, must, beatHit >= 0 ? wholeKnots - 2 : wholeKnots);
            if (beatHit >= 0)
            {
                const float level = points.back().y, back = points.front().y;
                points.back().x = std::min(points.back().x, dropAt);
                if (dropAt - points.back().x > 0.012f) points.push_back(at(dropAt, level));
                else points.back().x = std::max(points.back().x, dropAt);
                if (reallyEarly) points.push_back(at((float) beatHit / n, back));
                points.push_back(at(1.f, back));
            }
            else
            {
                points.back().x = 1.f;
                points.back().y = points.front().y;
            }
            Envelope curve;
            curve.points = std::move(points);
            curve.normalize();
            if (curve.points.size() > (size_t) wholeKnots + 2) return false;

            // worth having? it must leave the sound something, and stay close to the room there is (checked on every slice
            // outside the final drop, which like all drops reaches into the very end of the cycle)
            float most = 0.f;
            int over = 0, checked = 0, overKick = 0, kickTime = 0;
            for (int i = 0; i < n; ++i)
            {
                const float x = ((float) i + 0.5f) / (float) n, v = curve.evaluate(x);
                most = std::max(most, v);
                if (beatHit >= 0 && x >= dropAt) continue;
                ++checked;
                const bool tooFar = v > room[(size_t) i] + wholeSlack;
                over += tooFar;
                if (outline[(size_t) i] > 0.3f) { ++kickTime; overKick += tooFar; }
            }
            if (most < wholeLeaves || over > (int) (wholeMayMiss * (float) checked) || overKick > (int) (wholeMayMissOnKick * (float) kickTime)) return false;
            out = std::move(curve);
            return true;
        }
    }

    namespace detail
    {
        // one hit and its fade (both styles)
        inline Result oneHit(const std::vector<float>& peaks, double cycleSeconds, Style style, const std::vector<float>& sound,
                             const std::vector<float>& opening);

        // how loud the sound being ducked is in each slice, against its own peak (all 1 without an audible sound)
        inline std::vector<float> busyness(const std::vector<float>& sound, int n, int radius, bool& heard)
        {
            std::vector<float> busy((size_t) n, 1.f);
            heard = false;
            if ((int) sound.size() != n) return busy;
            std::vector<float> level((size_t) n);
            for (int i = 0; i < n; ++i) { const float v = std::fabs(sound[(size_t) i]); level[(size_t) i] = std::isfinite(v) ? v : 0.f; }
            // wider than the kick's: a low note's quiet moments fall somewhere else on every beat, and a curve that
            // opens in one beat's gap would open on top of the next beat's note
            level = outline(level, std::min(n / 8, (int) std::lround(radius * preciseSoundWide)));
            const float top = *std::max_element(level.begin(), level.end());
            heard = top >= silence;
            if (heard)
                for (int i = 0; i < n; ++i) busy[(size_t) i] = level[(size_t) i] / top;
            return busy;
        }
    }

    // `peaks`: the loudest |sample| of the kick in each of the cycle's slices. `cycleSeconds`: how long the cycle lasts.
    // `sound` (used by precise only): the same for the signal being ducked; the plugin passes the loudest of the last few
    // cycles, so the curve also fits beats that differ from the last one. Without it, or when it is silent, precise
    // assumes the sound is at full level all the way through.
    // `opening` (maximize only): how far the curve may open in each slice, worked out from how the two signals
    // really add up (Headroom.h). When given, it replaces the estimate from the two loudness outlines for a single hit.
    inline Result analyse(const std::vector<float>& peaks, double cycleSeconds, Style style = Style::safe,
                          const std::vector<float>& sound = {}, const std::vector<float>& opening = {})
    {
        Result res = detail::oneHit(peaks, cycleSeconds, style, sound, opening);
        if (style == Style::safe || (res.status != Status::noGaps && res.status != Status::severalHits)) return res;

        // precise has a second way for long kicks and for several hits in a cycle; if that will not do either, the
        // first answer (why it cannot) stands
        const int n = (int) peaks.size();
        std::vector<float> raw((size_t) n);
        for (int i = 0; i < n; ++i) { const float v = std::fabs(peaks[(size_t) i]); raw[(size_t) i] = std::isfinite(v) ? v : 0.f; }
        const int radius = std::clamp((int) std::lround(0.013 / (cycleSeconds / n)), 1, n / 16);
        auto outline = detail::outline(raw, radius);
        const float peak = *std::max_element(outline.begin(), outline.end());
        for (auto& v : outline) v /= peak;
        bool heard = false;
        const auto busy = detail::busyness(sound, n, radius, heard);
        Envelope curve;
        int hits = 0;
        if (detail::wholeCycle(outline, busy, cycleSeconds, curve, hits))
        {
            res.status = Status::ok;
            res.wholeCycle = true;
            res.hits = hits;
            res.soundHeard = heard;
            res.curve = std::move(curve);
        }
        return res;
    }

    inline Result detail::oneHit(const std::vector<float>& peaks, double cycleSeconds, Style style, const std::vector<float>& sound,
                                 const std::vector<float>& opening)
    {
        Result res;
        const int n = (int) peaks.size();
        if (n < 64 || ! (cycleSeconds > 0.0)) return res;

        std::vector<float> raw((size_t) n);
        for (int i = 0; i < n; ++i) { const float v = std::fabs(peaks[(size_t) i]); raw[(size_t) i] = std::isfinite(v) ? v : 0.f; }

        // 1. loudness outline
        const double sliceSeconds = cycleSeconds / n;
        const int radius = std::clamp((int) std::lround(0.013 / sliceSeconds), 1, n / 16);
        auto outline = detail::outline(raw, radius);
        const float peak = *std::max_element(outline.begin(), outline.end());
        if (peak < silence) return res;
        for (auto& v : outline) v /= peak;

        // how many separate hits: rises above half the peak, each after having fallen below a fifth of it
        int quietAt = -1;
        for (int i = 0; i < n && quietAt < 0; ++i) if (outline[(size_t) i] < 0.2f) quietAt = i;
        if (quietAt < 0) { res.status = Status::noGaps; return res; }
        int rise = -1;
        bool armed = true;
        for (int k = 1; k <= n; ++k)
        {
            const int i = (quietAt + k) % n;
            const float v = outline[(size_t) i];
            if (armed && v >= 0.5f) { ++res.hits; armed = false; if (rise < 0) rise = i; }
            else if (v < 0.2f) armed = true;
        }
        if (res.hits > 1) { res.status = Status::severalHits; return res; }
        if (rise < 0) return res;

        int start = rise; // walk back to where the hit begins
        for (int k = 0; k < n && outline[(size_t) ((start - 1 + n) % n)] > 0.15f; ++k) start = (start - 1 + n) % n;
        const float onset = (float) start / (float) n;
        bool early = onset >= 1.f - onBeatEarly;
        const bool onBeat = early || onset <= onBeatLate;
        // The outline's smoothing makes a sharp attack (clicks, so mostly the mid and high bands) seem to start a few
        // milliseconds before it does: a kick right on the beat then looks early. safe plays it safe and holds silence from
        // there to the loop point; precise takes it as on the beat, so its drop simply ends at the loop point.
        if (style != Style::safe && early && (double) (1.f - onset) * cycleSeconds <= preciseBlur) early = false;

        std::vector<float> duck((size_t) n);
        for (int i = 0; i < n; ++i) duck[(size_t) i] = std::clamp((outline[(size_t) i] - duckFrom) / (duckFully - duckFrom), 0.f, 1.f);
        if (! onBeat && duck[0] > 0.5f && duck[(size_t) n - 1] > 0.5f) { res.status = Status::crossesLoop; return res; }

        // 2. the stretch of the cycle that belongs to this hit's fade
        const float dropLength = std::clamp((float) (0.012 / cycleSeconds), 0.015f, 0.035f);
        const float dropAt = early ? std::min(1.f - dropLength, onset - dropLength) : 1.f - dropLength;
        const int first = onBeat ? 0 : start;
        const int end = onBeat ? std::clamp((int) (dropAt * (float) n), 8, n) : n;

        // from the back: each slice is ducked at least as much as anything after it, so the fade only ever rises
        std::vector<float> held((size_t) n, 0.f);
        float running = 0.f;
        for (int i = end - 1; i >= first; --i) { running = std::max(running, duck[(size_t) i]); held[(size_t) i] = running; }

        int holdEnd = first;
        for (int i = first; i < end; ++i) if (held[(size_t) i] >= 0.9f) holdEnd = i;
        int back = end - 1;
        for (int i = holdEnd + 1; i < end; ++i) if (held[(size_t) i] <= 0.05f) { back = i; break; }
        if (holdEnd >= end - n / 20) { res.status = Status::noGaps; return res; }
        back = std::max(back, holdEnd + 3);

        // 3. the fade: from the end of the fully ducked stretch ({ x, 0 }) back to full level ({ x, 1 })
        std::vector<EnvPoint> fadePoints;
        if (style == Style::safe)
        {
            std::vector<float> fade;
            for (int i = holdEnd; i <= back; ++i) fade.push_back(1.f - held[(size_t) std::min(i, end - 1)]);
            fade.front() = 0.f;
            fade.back() = 1.f;
            const auto h = detail::fit(fade);

            const float xHold = (float) holdEnd / (float) n;
            const float xBack = std::min((float) back / (float) n, onBeat ? dropAt : 1.f);
            const float span = xBack - xHold;
            auto from = detail::at(xHold, 0.f), top = detail::at(xBack, 1.f);
            from.outDx = std::max(h.x1 * span, span * 0.001f);
            from.outDy = h.y1;
            top.inDx = std::min((h.x2 - 1.f) * span, -span * 0.001f);
            top.inDy = h.y2 - 1.f;
            fadePoints = { from, top };
        }
        else if ((int) opening.size() == n)
        {
            // A later clash should only start pulling the curve down when it needs
            // time to get there. Keep useful gaps between clashes, even on one hit.
            res.soundHeard = true;
            const int attack = onBeat && start > n / 2 ? 0 : start;
            const int from = attack + (int) std::ceil(openingHold / sliceSeconds);
            if (from + 2 >= end) { res.status = Status::noGaps; return res; }
            const int guard = std::max(1, radius / 2);
            const float step = (float) (sliceSeconds / openingRise);
            std::vector<float> room((size_t) (end - from), 1.f);
            room.front() = 0.f;
            for (int i = from + 1; i < end; ++i)
            {
                float low = room[(size_t) (i - from - 1)] + step;
                // Near the closing ramp, include its slices too.
                const int until = i + guard >= end ? n - 1 : i + guard;
                for (int j = std::max(first, i - guard); j <= until; ++j)
                    low = std::min(low, opening[(size_t) j]);
                room[(size_t) (i - from)] = std::clamp(low, 0.f, 1.f);
            }
            for (size_t i = room.size() - 1; i > 0; --i)
                room[i - 1] = std::min(room[i - 1], room[i] + step);

            // Average inside the guard. Every sample in the average has seen
            // the limit at i, so rounding the corners can't exceed that limit.
            auto target = room;
            const int blur = std::max(0, guard - 1), last = (int) target.size() - 1;
            for (int i = 1; i <= last; ++i)
            {
                float sum = 0.f;
                for (int j = i - blur; j <= i + blur; ++j)
                    sum += room[(size_t) std::clamp(j, 0, last)];
                target[(size_t) i] = sum / (float) (2 * blur + 1);
            }
            while (target.size() > 3 && target[target.size() - 2] >= 0.999f && target.back() >= 0.999f)
                target.pop_back();
            if (! onBeat) target.back() = 1.f;
            // Reserve a point for the extra drop when a hit is off the grid.
            const int budget = onBeat && !early ? openingKnots : openingKnots - 1;
            fadePoints = detail::follow(target, from, n, {}, budget, guard);
        }
        else
        {
            // down until the kick's loudest moment is over, then exactly what it leaves free
            int loudest = first;
            for (int i = first; i < end; ++i) if (outline[(size_t) i] >= 0.95f) loudest = i;
            const auto busy = detail::busyness(sound, n, radius, res.soundHeard);
            std::vector<float> room((size_t) n, 1.f);
            const int soften = std::max(1, radius / 2);
            for (int i = first; i < end; ++i)
            {
                // The loudest the kick gets close by, not its average: an average reads a short, sharp kick (most of what
                // the mid and high bands hold) as quieter than it is, and the sound came back on top of it
                float loud = 0.f;
                for (int j = std::max(first, i - soften); j <= std::min(end - 1, i + soften); ++j) loud = std::max(loud, outline[(size_t) j]);
                const float spare = freeBeside(loud);
                // what the kick leaves free, against what the sound needs there
                room[(size_t) i] = spare >= 1.f ? 1.f : std::clamp(spare / std::max(busy[(size_t) i], 0.001f), 0.f, 1.f);
            }
            loudest = std::min(loudest, end - 6);
            int full = end - 1;   // the first slice from which it stays free
            while (full - 1 > loudest + 4 && room[(size_t) (full - 1)] >= 0.97f) --full;
            std::vector<float> target(room.begin() + loudest, room.begin() + full + 1);
            target.front() = 0.f;
            // End at full level once the sound is free. A kick on the beat that is still ringing when the cycle ends leaves
            // less than that: end at what it leaves, instead of jumping up just before the drop. (A hit in mid-cycle must
            // end at full level, where the cycle starts again.)
            if (! onBeat || room[(size_t) full] >= 0.97f) target.back() = 1.f;
            fadePoints = detail::follow(target, loudest, n);
            if (onBeat) fadePoints.back().x = std::min(fadePoints.back().x, dropAt);
        }

        // ... and the rest of the cycle around it
        std::vector<EnvPoint> pts;
        if (! onBeat)
        {
            // full level until just before the hit, then straight down onto it
            pts.push_back(detail::at(0.f, 1.f));
            pts.push_back(detail::at(std::max(0.005f, onset - dropLength), 1.f));
            pts.push_back(detail::at(onset, 0.f));
        }
        else pts.push_back(detail::at(0.f, 0.f));

        if (fadePoints.front().x - pts.back().x > (style == Style::maximize ? 0.f : 0.01f)) pts.push_back(fadePoints.front());
        else { pts.back().outDx = fadePoints.front().outDx; pts.back().outDy = fadePoints.front().outDy; }
        pts.insert(pts.end(), fadePoints.begin() + 1, fadePoints.end());

        if (onBeat)
        {
            // stay up, then drop for the next hit (a hit that comes early gets its drop early too)
            if (dropAt - pts.back().x > 0.012f) pts.push_back(detail::at(dropAt, pts.back().y));
            else pts.back().x = std::max(pts.back().x, dropAt);
            if (early) pts.push_back(detail::at(onset, 0.f));
            pts.push_back(detail::at(1.f, 0.f));
        }
        else if (1.f - pts.back().x > 0.005f) pts.push_back(detail::at(1.f, 1.f));
        else pts.back().x = 1.f;

        res.curve.points = std::move(pts);
        res.curve.normalize();
        res.status = Status::ok;
        return res;
    }

    // For the sidechain trigger. There every kick restarts the curve and the sound keeps playing after it, so the curve should begin and
    // end at full level (the two ends share one height), with its way down to 0% finishing on the kick line (markerX = Pre-duck over
    // the cycle). A fitted curve normally starts ducked and ends with a closing drop, which is right for a loop locked to the song but
    // not here. The way down is a straight ramp from the start to the kick line, and the point at 0% there is pinned to it (it follows
    // the line when Pre-duck or the Rate change). Without a Pre-duck (the line at the very start) the ramp is a few ms long and nothing
    // is pinned: there is no room to pin a point on the first one.
    inline void forTrigger(Envelope& e, float markerX)
    {
        if (e.points.size() < 2) return;
        const bool pin = markerX >= 0.002f && markerX <= 0.998f;
        const float down = pin ? markerX : 0.004f;
        std::vector<EnvPoint> out;
        EnvPoint start; start.x = 0.f; start.y = 1.f;
        EnvPoint low; low.x = down; low.y = 0.f; low.kick = pin;
        if (down > 0.01f) { start.outDx = low.inDx = 0.f; start.outDx = 0.4f * down; low.inDx = -0.4f * down; }   // an S, not a straight ramp: eases out of full level and into 0%
        out.push_back(start);
        out.push_back(low);
        for (size_t i = 1; i + 1 < e.points.size(); ++i)   // everything between the old ends, except what the new ramp replaces
        {
            EnvPoint p = e.points[i];
            p.kick = false;
            if (p.x <= down + 0.003f) continue;
            out.push_back(p);
        }
        EnvPoint end; end.x = 1.f; end.y = 1.f;
        out.push_back(end);
        e.points = std::move(out);
        e.normalize();
    }
}
