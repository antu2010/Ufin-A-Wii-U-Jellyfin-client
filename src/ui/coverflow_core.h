// Cover Flow core -- everything about the Cover Flow browser that needs neither ImGui nor GX2, so it is
// host-testable: where each cover stands (position, turn, depth, brightness), how a point on a cover is
// projected onto the 1280x720 canvas, which cover a touch lands on, and the spring that scrolls the row.
//
// The picture: a row of cases standing on a floor, the one in the middle facing you, the others turned towards
// it like a fan (the classic iTunes look). Albums / artists / playlists are vinyl sleeves (square), movies /
// shows / seasons / collections are DVD cases (portrait). Both are drawn by coverflow_draw.inc from these numbers.
//
// Nothing here allocates; every function is a pure function of its arguments (the scroll state is a small
// struct the caller owns).
#pragma once
#include "layout.h"
#include "m3e_core.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace ui {
namespace coverflow {

// What kind of case an item is shown in.
enum class Shape : uint8_t { Dvd, Vinyl };

// ---- the stage (virtual 1280 x 720 canvas, see layout.h) ------------------------------------------------------
static const float STAGE_CX = 760.0f;   // middle of the area right of the sidebar
static const float BASE_Y = 452.0f;     // the floor line the cases stand on (for the cover in the middle)
static const float EYE = 150.0f;        // the eye is this far above the floor, at the same height as the horizon line
static const float FOCAL = 820.0f;      // perspective strength: screen scale = FOCAL / (FOCAL + depth)
static const float YAW_MAX = 1.08f;     // how far the covers beside the middle one are turned (radians, ~62 degrees)
static const int REACH = 6;             // covers drawn on each side of the middle one (artwork is loaded for these)
static const float REFLECT = 0.46f;     // how much of a case's height is mirrored in the floor
static const float DVD_OPEN_ANGLE = 0.90f; // how far the selected DVD case's cover swings open: just a little (~52 degrees)

// The album panel: a record sleeve flipped over in the middle of the row shows the album's tracks on its back.
static const float PANEL_X = 470.0f, PANEL_Y = 150.0f, PANEL_W = 470.0f, PANEL_H = 420.0f;
static const float PANEL_HEAD = 80.0f, PANEL_ROW_H = 54.0f;
inline int panelRows() { return (int)((PANEL_H - PANEL_HEAD - 12.0f) / PANEL_ROW_H); }
// Row `slot` (0 = the first visible one) of the panel, top edge y.
inline float panelRowY(int slot) { return PANEL_Y + PANEL_HEAD + (float)slot * PANEL_ROW_H; }

// The info capsule under the row (title, details) and the position bar under that.
static const float INFO_X = 450.0f, INFO_Y = 512.0f, INFO_W = 620.0f, INFO_H = 80.0f;
static const float SCRUB_X = 480.0f, SCRUB_W = 560.0f, SCRUB_Y = 606.0f, SCRUB_H = 26.0f;

// How Cover Flow looks and feels (Settings > Cover Flow). One process-wide set, because the look is a global preference:
// the defaults are the look it shipped with; ui::setCoverFlowLook() fills it from the settings.
struct Tuning {
    float sizeScale = 1.0f;     // case size
    float yawMax = YAW_MAX;     // how far the covers beside the middle one are turned
    float gapScale = 1.0f;      // spacing between the covers behind the first neighbour
    float reflectScale = 1.0f;  // floor reflections: 0 = none
    float speed = 1.0f;         // animation speed (scroll, open, turn)
    bool dvdOpens = true;       // the selected DVD case opens
    bool recordOut = true;      // the selected sleeve's record slides out
    bool spin = true;           // the disc and the record turn
    bool info = true;           // the info capsule under the row
    bool bar = true;            // the position bar
};
inline Tuning& tuning() { static Tuning t; return t; }

// Case sizes (before the middle cover's small "pop").
struct Size { float w, h; };
inline Size caseSize(Shape s) {
    const float k = tuning().sizeScale;
    return s == Shape::Vinyl ? Size{268.0f * k, 268.0f * k} : Size{204.0f * k, 296.0f * k};
}

// While the mini player bar is up (layout::bottomReserve() > 0) it covers the bottom of the screen: the info capsule shrinks to a
// one-line pill above it and the position bar is not shown.
inline bool miniShown() { return layout::bottomReserve() > 0.0f; }
inline float infoHeight() { return miniShown() ? 44.0f : INFO_H; }

inline float clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }
inline float smooth(float t) { t = clamp01(t); return t * t * (3.0f - 2.0f * t); }

// Where one cover stands. `rel` = the cover's index minus the (animated) position of the row: 0 is the cover in the
// middle, -1 the one to its left, 0.4 a cover on its way in from the right.
struct Pose {
    float rel = 0.0f;
    float x = 0.0f;      // centre, across the stage (0 = stage middle)
    float z = 0.0f;      // depth: 0 = nearest (the middle cover), larger = further away
    float yaw = 0.0f;    // turn about the vertical axis, radians: + turns the face to the right (covers on the left)
    float grow = 1.0f;   // size multiplier (the middle cover is a little larger)
    float tint = 1.0f;   // brightness 0..1 (the covers at the sides are dimmer)
    float alpha = 1.0f;  // 0..1: covers fade away at the ends of the row
    float lift = 0.0f;   // how "selected" it is, 1 = in the middle, 0 = at the side (drives the sliding record, the pop)
    float hinge = 0.0f;  // a DVD case's front cover swung open about the spine, radians (0 = closed): see project()
    float sw = 1.0f, sh = 1.0f; // extra width / height factors (the sleeve growing into the album panel while it flips)
    float rise = 0.0f;   // extra height of the bottom edge above the floor (negative: below it)
    bool visible = true;
};

inline Pose poseFor(float rel, Shape shape) {
    Pose p;
    p.rel = rel;
    const float a = std::fabs(rel);
    const float sign = rel < 0.0f ? -1.0f : 1.0f;
    const float t = smooth(a < 1.0f ? a : 1.0f);   // 0 in the middle .. 1 at the first neighbour and beyond
    const float w = caseSize(shape).w;
    const float gap0 = 0.84f * w, gap1 = 0.21f * w * tuning().gapScale; // middle -> first neighbour, then neighbour -> neighbour
    p.x = a <= 1.0f ? rel * gap0 : sign * (gap0 + (a - 1.0f) * gap1);
    p.yaw = -sign * tuning().yawMax * t;
    p.z = 150.0f * t + std::max(0.0f, a - 1.0f) * 14.0f;
    p.grow = 1.0f + 0.06f * (1.0f - t);
    p.tint = std::max(0.25f, 1.0f - 0.30f * t - 0.02f * std::max(0.0f, a - 1.0f));
    p.alpha = clamp01(((float)REACH + 0.6f - a) / 1.4f);
    p.lift = 1.0f - t;
    if (shape == Shape::Dvd && tuning().dvdOpens) {
        // The selected case opens a little: its cover swings towards you on the spine and the disc shows in the case.
        const float o = smooth(p.lift * 1.25f - 0.15f);
        p.hinge = DVD_OPEN_ANGLE * o;
    }
    p.visible = p.alpha > 0.001f;
    return p;
}

// A point on a cover's front face -> the canvas. u: 0 left edge .. 1 right edge (values outside reach past the
// edges: the record sliding out of its sleeve), v: 0 bottom .. 1 top. `reflect` mirrors the point in the floor.
inline void project(const Pose& p, Shape shape, float u, float v, bool reflect, float& sx, float& sy) {
    const Size sz = caseSize(shape);
    const float w = sz.w * p.grow * p.sw, h = sz.h * p.grow * p.sh;
    // Where the point is in the case's own frame, measured from the case's left edge: along it (lx) and away from the
    // viewer (lz). A closed case is flat (lz = 0). An open front cover is hinged on the spine at the left edge and swings
    // towards the viewer by `hinge` radians: its free (right) edge comes forward, so it is taller and narrower, and the
    // inside of the case shows beside and behind it.
    float lx = u * w, lz = 0.0f;
    if (p.hinge != 0.0f) { lx = u * w * std::cos(p.hinge); lz = -u * w * std::sin(p.hinge); }
    const float cy = std::cos(p.yaw), sy_ = std::sin(p.yaw);
    const float X = p.x - 0.5f * w * cy + lx * cy - lz * sy_;
    const float Z = p.z - 0.5f * w * sy_ + lx * sy_ + lz * cy;
    const float s = FOCAL / std::max(60.0f, FOCAL + Z);
    const float y3 = (reflect ? -v : v) * h + (reflect ? -p.rise : p.rise); // height above the floor
    sx = STAGE_CX + X * s;
    sy = (BASE_Y - EYE) + (EYE - y3) * s;
}

// The four corners of a cover on the canvas, clockwise from the top left: x[0..3], y[0..3].
inline void corners(const Pose& closed, Shape shape, float* x, float* y) {
    Pose p = closed;
    p.hinge = 0.0f; // (touch targets are the closed case, wherever the cover has swung to)
    project(p, shape, 0.0f, 1.0f, false, x[0], y[0]);
    project(p, shape, 1.0f, 1.0f, false, x[1], y[1]);
    project(p, shape, 1.0f, 0.0f, false, x[2], y[2]);
    project(p, shape, 0.0f, 0.0f, false, x[3], y[3]);
}

// How many vertical strips a cover is cut into: a closed cover facing the front is one flat rectangle, a turned one (or
// one swung open) needs
// strips so the perspective (the far edge is shorter) shows without the texture shearing.
inline int stripsFor(const Pose& p) { return std::fabs(p.yaw) < 0.02f && std::fabs(p.hinge) < 0.02f ? 1 : 10; }

// Is (px, py) inside the (convex) quad (x[0..3], y[0..3])?
inline bool inQuad(const float* x, const float* y, float px, float py) {
    float sign = 0.0f;
    for (int i = 0; i < 4; i++) {
        const int j = (i + 1) & 3;
        const float cross = (x[j] - x[i]) * (py - y[i]) - (y[j] - y[i]) * (px - x[i]);
        if (cross == 0.0f) continue;
        if (sign == 0.0f) sign = cross;
        else if ((cross > 0.0f) != (sign > 0.0f)) return false;
    }
    return true;
}

// The item a touch at (px, py) lands on, or -1. The nearest covers win where they overlap. `shapeOf(i)` says what
// case item i is in (a callable taking an index).
template <class ShapeOf>
inline int hitCover(float px, float py, float pos, int total, ShapeOf shapeOf) {
    if (total <= 0) return -1;
    const int lo = std::max(0, (int)std::floor(pos) - REACH), hi = std::min(total - 1, (int)std::ceil(pos) + REACH);
    int best = -1;
    float bestDist = 1e9f;
    for (int i = lo; i <= hi; i++) {
        const Shape sh = shapeOf(i);
        const Pose p = poseFor((float)i - pos, sh);
        if (!p.visible) continue;
        float x[4], y[4];
        corners(p, sh, x, y);
        // (the quad is a little taller than a turned cover looks: a forgiving target on the GamePad)
        if (!inQuad(x, y, px, py)) continue;
        const float d = std::fabs((float)i - pos);
        if (d < bestDist) { bestDist = d; best = i; }
    }
    return best;
}

// The position bar under the row: a touch on it jumps to that fraction of the list (-1 = not on the bar).
inline float scrubFraction(float px, float py) {
    if (!tuning().bar || miniShown()) return -1.0f;
    if (py < SCRUB_Y - 10.0f || py > SCRUB_Y + SCRUB_H + 10.0f) return -1.0f;
    if (px < SCRUB_X - 14.0f || px > SCRUB_X + SCRUB_W + 14.0f) return -1.0f;
    return clamp01((px - SCRUB_X) / SCRUB_W);
}
inline int scrubIndex(float frac, int total) {
    if (total <= 0) return 0;
    return std::max(0, std::min(total - 1, (int)std::lround(clamp01(frac) * (float)(total - 1))));
}

// ---- the scrolling row -----------------------------------------------------------------------------------------
// The row follows the selected index with a spring: critically damped in Plain and Liquid Glass (a smooth glide),
// slightly under-damped in Material 3 Expressive (a springy settle, like every other M3E motion). Fixed 1/120 s
// steps inside m3e::Spring make it frame-rate independent.
struct Motion {
    m3e::Spring pos;
    bool valid = false;
    uint32_t key = 0;        // identifies the list shown: a different list starts from its selection, no sweep
    uint64_t lastTick = ~0ull;
};

// Call once per drawn frame. `tick` counts UI ticks, not render passes (the TV and GamePad passes of one tick share
// it), so the row does not run at double speed while both screens are drawn.
inline void advance(Motion& m, uint32_t key, int selected, float dt, uint64_t tick, bool springy) {
    const float target = (float)selected;
    if (!m.valid || m.key != key) { m.pos.reset(target); m.valid = true; m.key = key; m.lastTick = tick; return; }
    if (tick == m.lastTick) return;
    m.lastTick = tick;
    // A long jump (a touch on the position bar, a page of 100 films): do not sweep through all of it, only the last few.
    const float d = target - m.pos.x;
    const float MAXSWEEP = 7.0f;
    dt *= tuning().speed;
    if (d > MAXSWEEP) m.pos.x = target - MAXSWEEP;
    else if (d < -MAXSWEEP) m.pos.x = target + MAXSWEEP;
    const float k = 300.0f, critical = 2.0f * std::sqrt(k);
    m.pos.step(dt, target, k, springy ? critical * 0.62f : critical);
}

inline float settledPosition(const Motion& m, int selected) { return m.valid ? m.pos.x : (float)selected; }
inline bool moving(const Motion& m, int selected) { return m.valid && !m.pos.settled((float)selected); }

// The selected cover's own "open" animation (a DVD case swinging open, a record sliding out): 0 right after the selection
// changes, then 1 once the row has settled. `v` is the linear progress 0..1; M3E gets a little overshoot (a spring).
inline float openCurve(float v, bool springy) {
    v = clamp01(v);
    if (!springy) return smooth(v);
    const float c1 = 1.2f, c3 = c1 + 1.0f, t = v - 1.0f; // "ease out back"
    return 1.0f + c3 * t * t * t + c1 * t * t;
}

// How far a record has slid out of its sleeve (0 = hidden, 1 = out): follows how "selected" the cover is.
// (the same curve opens a DVD case)
inline float recordOut(const Pose& p) { return smooth(p.lift * 1.25f - 0.15f); }

// A hash for "which list is this" (title text + size), so the row can tell a new list from the same one growing.
inline uint32_t listKey(const char* s, int tab) {
    uint32_t h = 2166136261u ^ (uint32_t)tab * 16777619u;
    for (; s && *s; s++) h = (h ^ (uint8_t)*s) * 16777619u;
    return h ? h : 1u;
}

} // namespace coverflow
} // namespace ui
