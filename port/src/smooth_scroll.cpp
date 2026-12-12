// Smooth scrolling (the Castle of Illusion port's, with this port's estimate; see below).
//
// The game scrolls in whole pixels, so a camera moving 1.5 pixels a frame steps 1, 2, 1, 2,
// and a background layer at a quarter of a pixel a frame steps 1, 0, 0, 0: an uneven rhythm
// that shows as judder once the picture is scaled up. With this on, each line is drawn at a
// finer horizontal resolution and each plane is moved by a fraction of a pixel towards where
// its scroll value "should" be, worked out from the last 32 frames' values for that line and
// plane.
//
// The estimate (this port's; CoI fits a least-squares line through 12 frames):
// - Speeds above a pixel every 4 frames: the speed is the difference between the averages of
//   the newest 8 frames and the 8 before them, over 8, and the position is the newest 8's
//   average carried on by that speed to the newest frame. For any rhythm that repeats within 8
//   frames (1/2, 1/4, 3/4, 1.5 pixels a frame) both averages cover whole periods, so the line is
//   exact whatever frame of the rhythm is newest and the steps come out even (the least-squares
//   line's end shifted with that: at a quarter pixel a frame its steps were 0.5, 0.25, 0.25, 0).
// - Slower (the last 32 frames' changes all single pixels the same way, on average at least 4
//   frames apart): drawn moving from the previous pixel to the current one over that average
//   gap. A rhythm too slow for 16 frames (stage 4's back layer, a pixel every 16 frames) ran
//   ahead and back by up to half a pixel with the averages; this never runs ahead, so it
//   stops exactly where the game stops.
// - Never backwards: while the history moved one way, a frame is never drawn further back than
//   the one before (it waits instead), unless the game itself stepped back.
// - The shift is rounded half up (rounding ties away from zero flipped with the sign), and
//   capped at one pixel, so starts, stops and turns stay close to the game's.
// It depends only on the values, so two tracks given the same values (a plane and the level
// sprites' camera) agree. A jump of more than 32 pixels (a scene change, the camera snapping)
// starts the history afresh. Every line and plane is tracked on its own, so parallax bands
// each get their own correction. The window (the HUD) is not moved; vertical scrolling is
// unchanged. Over every stage's recorded scroll the steps come out evener than CoI's in
// stages 3, 4, 5 and 7, and about the same elsewhere.
//
// For frame interpolation the fitted line also gives where a plane was part of a frame
// earlier (line_at, camera_at): the correction minus the line's slope times that fraction.

#include "smooth_scroll.h"

#include <algorithm>
#include <cmath>

void ScrollSmoother::reset()
{
    for (auto& line : tracks)
        for (Track& t : line)
            t = Track();
    camera_track = Track();
    camera_a_track = Track();
}

void ScrollSmoother::line(int line, int hs_a, int hs_b, int scale, int& sub_a, int& sub_b)
{
    if (line < 0 || line >= Vdp::kScreenHeight)
        return;
    sub_a = shift(tracks[line][0], hs_a, scale);
    sub_b = shift(tracks[line][1], hs_b, scale);
}

bool ScrollSmoother::at(const Track& t, double back, double& offset) const
{
    if (!t.fitted || t.last_frame != frame)
        return false;
    offset = t.d - t.slope * back;
    return true;
}

bool ScrollSmoother::line_at(int line, int plane, double back, double& offset) const
{
    return line >= 0 && line < Vdp::kScreenHeight && at(tracks[line][plane], back, offset);
}

int ScrollSmoother::shift(Track& t, int value, int scale)
{
    // Scroll values are 10 bits; keep a continuous (unwrapped) history.
    bool fresh = t.count == 0 || t.last_frame != frame - 1;
    int unwrapped = value;
    if (!fresh) {
        const int last = t.values[kHistory - 1];
        int d = ((value - last) % 1024 + 1024) % 1024;
        if (d >= 512)
            d -= 1024;
        if (d > 32 || d < -32)
            fresh = true;
        else
            unwrapped = last + d;
    }
    t.last_frame = frame;
    if (fresh) {
        t.count = 0;
        t.has_drawn = false;
    }
    for (int i = 0; i < kHistory - 1; i++)
        t.values[i] = t.values[i + 1];
    t.values[kHistory - 1] = unwrapped;
    if (t.count < kHistory)
        t.count++;
    t.fitted = t.count >= kFit;
    if (!t.fitted) {
        t.has_drawn = false;
        return 0;
    }

    // The two halves' averages of the newest kFit frames: the speed, and the newest frame's
    // position on that line.
    const int* v = t.values + kHistory - kFit;
    double early = 0, late = 0;
    for (int i = 0; i < kHalf; i++) {
        early += v[i];
        late += v[kHalf + i];
    }
    early /= kHalf;
    late /= kHalf;
    const double slope = (late - early) / kHalf;
    double fit = late + slope * (kHalf - 1) / 2.0;
    slow_target(t, fit);                            // (slow: from the last pixel to this one)
    // Tracked: carried on from the last frame's place by the speed, a quarter of the way
    // towards the estimate, so a changing speed ramps instead of hopping.
    double p = t.has_drawn ? t.tracked + slope : fit;
    if (t.has_drawn)
        p += (fit - p) * kPull;
    p = std::clamp(p, unwrapped - 1.0, unwrapped + 1.0);
    t.tracked = p;
    // A scroll value is minus the camera position, so the plane is drawn d pixels right.
    const double d = p - unwrapped;
    int sub = (int)std::floor(d * scale + 0.5 + 1e-9);   // (half up: ties all one way)

    // Never backwards while the history moved one way: wait at the last frame's place.
    const int trend = unwrapped - t.values[kHistory - t.count];
    if (t.has_drawn && trend != 0) {
        const double drawn = unwrapped + (double)sub / scale;
        if ((trend > 0 && drawn < t.drawn) || (trend < 0 && drawn > t.drawn))
            sub = std::clamp((int)std::lround((t.drawn - unwrapped) * scale), -scale, scale);
    }
    t.drawn = unwrapped + (double)sub / scale;
    t.has_drawn = true;
    t.d = (double)sub / scale;
    t.slope = slope;
    return sub;
}

// The slow rule: when the history's changes (at least two) are all single pixels the same way,
// on average at least 4 frames apart, `target` is the previous pixel moved towards the current
// one by the frames since the last step over that average gap. With a full history and one
// step or none, it is the current value (as the game drew it). Returns whether it applied.
bool ScrollSmoother::slow_target(const Track& t, double& target)
{
    const int n = t.count;
    const int* v = t.values + kHistory - n;
    int steps = 0, first = -1, last = -1, dir = 0;
    for (int i = 1; i < n; i++) {
        const int c = v[i] - v[i - 1];
        if (c == 0)
            continue;
        if ((c != 1 && c != -1) || (dir != 0 && c != dir))
            return false;
        dir = c;
        if (first < 0)
            first = i;
        last = i;
        steps++;
    }
    if (steps < 2) {
        if (n < kHistory)
            return false;                           // (not enough seen to call it slow)
        target = v[n - 1];
        return true;
    }
    const double gap = double(last - first) / (steps - 1);
    if (gap < 4)
        return false;
    const double age = n - 1 - last;
    target = v[n - 1] - dir * (1 - std::min(1.0, age / gap));
    return true;
}
