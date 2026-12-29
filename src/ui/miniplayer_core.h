// Mini player core -- the little player bar at the bottom of the menus while music plays in them. Pure geometry and rules (no
// ImGui, no wut), host-tested: where the bar and its buttons are, what a touch on it means, how the space it takes is given
// back to the lists, and what the B button does while music is playing.
#pragma once
#include "layout.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <string>

namespace ui {
namespace miniplayer {

// The bar sits just above the footer hints, across the content area; the lists lose RESERVE pixels at the bottom.
static const float BAR_H = 68.0f;
static const float RESERVE = 78.0f;

struct Box {
    float x = 0, y = 0, w = 0, h = 0;
    bool contains(float px, float py) const { return px >= x && px < x + w && py >= y && py < y + h; }
};

// The bar. `reserve` is layout::bottomReserve() (non-zero exactly while the bar is shown); the bar always sits at the same
// place, so the geometry does not depend on it.
inline Box bar() { return Box{layout::CONTENT_X, layout::LIST_BOTTOM - BAR_H + 8.0f, layout::CONTENT_W, BAR_H}; }

// Buttons, left to right.
enum class Button { Prev = 0, PlayPause, Next, Stop, Volume, Maximize };
static const int BUTTON_COUNT = 6;
static const float BUTTON = 46.0f, BUTTON_GAP = 6.0f;

inline Box button(Button b) {
    const Box r = bar();
    const float totalW = BUTTON_COUNT * BUTTON + (BUTTON_COUNT - 1) * BUTTON_GAP;
    const float x0 = r.x + r.w - 14.0f - totalW;
    const int i = (int)b;
    return Box{x0 + (float)i * (BUTTON + BUTTON_GAP), r.y + (r.h - BUTTON) * 0.5f - 2.0f, BUTTON, BUTTON};
}

// The little waveform, left of the buttons, level with the text.
static const int WAVE_BARS = 5;

// The waveform's bar heights from the loudness of each bar's frequencies. Bass is always the loudest part of music, so
// each bar is measured against its own recent average: all of them move alike instead of leaning to the left.
struct WaveShaper {
    float average[WAVE_BARS] = {};
    void step(const float* raw, float dt, float* out) {
        float mean = 0.0f;
        for (int i = 0; i < WAVE_BARS; i++) mean += raw[i] / (float)WAVE_BARS;
        const float loud = mean * 3.0f < 1.0f ? mean * 3.0f : 1.0f; // (quiet and silent stay low)
        const float k = dt / (dt + 1.2f);
        for (int i = 0; i < WAVE_BARS; i++) {
            if (average[i] <= 0.0f) average[i] = raw[i];
            average[i] += (raw[i] - average[i]) * k;
            const float v = 0.5f + (raw[i] - average[i]) * 3.5f;
            out[i] = loud * (v < 0.08f ? 0.08f : v > 1.0f ? 1.0f : v);
        }
    }
};
static const float WAVE_W = 34.0f, WAVE_H = 26.0f;
inline Box wave() {
    const Box r = bar(), prev = button(Button::Prev);
    return Box{prev.x - 14.0f - WAVE_W, r.y + 12.0f, WAVE_W, WAVE_H};
}

// The volume flyout: a vertical slider above the volume button.
inline Box volumePanel() {
    const Box r = bar(), b = button(Button::Volume);
    const float w = 64.0f, h = 210.0f;
    return Box{b.x + b.w * 0.5f - w * 0.5f, r.y - 8.0f - h, w, h};
}
inline Box volumeTrack() {
    const Box p = volumePanel();
    return Box{p.x + p.w * 0.5f - 5.0f, p.y + 44.0f, 10.0f, p.h - 62.0f};
}
// Volume (0..1) for a finger at height y: the top of the track is full.
inline float volumeFraction(float y) {
    const Box t = volumeTrack();
    return std::max(0.0f, std::min(1.0f, (t.y + t.h - y) / t.h));
}

inline Box art() { const Box r = bar(); return Box{r.x + 10.0f, r.y + 8.0f, r.h - 16.0f, r.h - 16.0f}; }

// The progress bar: along the bottom of the card, from the artwork to the buttons. A touch on it seeks.
inline Box progress() {
    const Box r = bar(), a = art(), prev = button(Button::Prev);
    const float x0 = a.x + a.w + 14.0f, x1 = prev.x - 14.0f;
    return Box{x0, r.y + r.h - 17.0f, x1 - x0, 12.0f};
}
// The text (title and artist) area: between the artwork and the buttons.
inline Box textArea() {
    const Box r = bar(), a = art();
    const float x0 = a.x + a.w + 14.0f, x1 = wave().x - 12.0f;
    return Box{x0, r.y + 6.0f, x1 - x0, r.h - 26.0f};
}

enum class Hit { None, Prev, PlayPause, Next, Stop, Volume, Maximize, Seek, Body };

// What a touch at (x, y) lands on. `seekFraction` (0..1) is set for Seek. The artwork and the text are "Body" (a tap opens the
// full player, like the maximize button). A touch outside the bar is None.
inline Hit hit(float x, float y, float* seekFraction = nullptr) {
    if (!bar().contains(x, y)) return Hit::None;
    static const Button all[BUTTON_COUNT] = {Button::Prev, Button::PlayPause, Button::Next, Button::Stop, Button::Volume, Button::Maximize};
    static const Hit hits[BUTTON_COUNT] = {Hit::Prev, Hit::PlayPause, Hit::Next, Hit::Stop, Hit::Volume, Hit::Maximize};
    for (int i = 0; i < BUTTON_COUNT; i++) {
        const Box b = button(all[i]);
        // (a forgiving target: the gap between two buttons belongs to the nearer one)
        if (Box{b.x - BUTTON_GAP * 0.5f, b.y - 4.0f, b.w + BUTTON_GAP, b.h + 8.0f}.contains(x, y)) return hits[i];
    }
    const Box p = progress();
    if (Box{p.x - 6.0f, p.y - 10.0f, p.w + 12.0f, p.h + 18.0f}.contains(x, y)) {
        if (seekFraction) *seekFraction = p.w > 0.0f ? std::max(0.0f, std::min(1.0f, (x - p.x) / p.w)) : 0.0f;
        return Hit::Seek;
    }
    return Hit::Body;
}

// Seek target for a fraction of a track of `duration` seconds (never the very end: that would just skip the track).
inline double seekTarget(float fraction, double duration) {
    if (duration <= 0.0) return 0.0;
    const double t = (double)std::max(0.0f, std::min(1.0f, fraction)) * duration;
    return std::min(t, std::max(0.0, duration - 1.0));
}

// What B does in a menu. While music plays in the menus, B on the top-level list (nowhere further back to go) stops it;
// everywhere else B goes back as it always did, and with nothing playing at the top level it is the usual "Menu".
enum class BackAction { Back, StopMusic, Menu };
inline BackAction onBack(size_t stackSize, bool musicInMenu) {
    if (stackSize > 1) return BackAction::Back;
    return musicInMenu ? BackAction::StopMusic : BackAction::Menu;
}

// The room the bar takes at the bottom of the lists: nothing while it is not shown.
inline float reserveFor(bool shown) { return shown ? RESERVE : 0.0f; }

// Elapsed / total, "1:05 / 3:42" (hours only when needed).
inline std::string timeText(double position, double duration) {
    auto one = [](double s) {
        if (s < 0.0) s = 0.0;
        const long total = (long)s;
        char buf[24];
        if (total >= 3600) snprintf(buf, sizeof(buf), "%ld:%02ld:%02ld", total / 3600, (total / 60) % 60, total % 60);
        else snprintf(buf, sizeof(buf), "%ld:%02ld", total / 60, total % 60);
        return std::string(buf);
    };
    return duration > 0.0 ? one(position) + " / " + one(duration) : one(position);
}

} // namespace miniplayer
} // namespace ui
