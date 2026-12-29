#include <cmath>
// The mini player's geometry, touch tests and back-button rule (ui/miniplayer_core.h).
#include "check.h"
#include "ui/miniplayer_core.h"

namespace mp = ui::miniplayer;
namespace layout = ui::layout;

int main() {
    { // a bass-heavy sound: the bars still come out level, and silence is flat
        ui::miniplayer::WaveShaper w;
        const float raw[5] = {0.9f, 0.7f, 0.5f, 0.35f, 0.2f}, none[5] = {};
        float out[5];
        for (int i = 0; i < 60; i++) w.step(raw, 1.0f / 60.0f, out);
        for (int i = 1; i < 5; i++) CHECK(std::fabs(out[i] - out[0]) < 0.01f);
        w.step(none, 1.0f / 60.0f, out);
        for (int i = 0; i < 5; i++) CHECK(out[i] == 0.0f);
    }
    // The bar is inside the content area, above the footer hints, and inside what the lists give up.
    const mp::Box bar = mp::bar();
    CHECK(bar.x >= layout::CONTENT_X && bar.x + bar.w <= layout::CONTENT_RIGHT + 0.5f);
    CHECK(bar.y + bar.h <= layout::FOOTER_Y);
    CHECK(bar.y >= layout::LIST_BOTTOM - mp::RESERVE);       // it lies within the reserved strip
    CHECK(layout::LIST_BOTTOM - mp::RESERVE < bar.y);         // ... with a gap above it

    // Six buttons, left to right, inside the bar, not overlapping, the art and text to their left.
    float prevRight = -1.0f;
    for (int i = 0; i < mp::BUTTON_COUNT; i++) {
        const mp::Box b = mp::button((mp::Button)i);
        CHECK(b.x > prevRight);
        prevRight = b.x + b.w;
        CHECK(b.x >= bar.x && b.x + b.w <= bar.x + bar.w && b.y >= bar.y && b.y + b.h <= bar.y + bar.h);
    }
    const mp::Box art = mp::art(), text = mp::textArea(), prog = mp::progress(), first = mp::button(mp::Button::Prev);
    CHECK(art.x + art.w < text.x && text.x + text.w < first.x);
    CHECK(prog.x >= text.x - 0.5f && prog.x + prog.w < first.x && prog.w > 200.0f);
    CHECK(prog.y > text.y + 20.0f && prog.y + prog.h <= bar.y + bar.h);   // the progress line is under the text

    // Touches: the middle of each button is that button; the progress line seeks (0 at its left end .. 1 at its right end);
    // the art and the text are the body; outside the bar is nothing.
    const mp::Hit expect[mp::BUTTON_COUNT] = {mp::Hit::Prev, mp::Hit::PlayPause, mp::Hit::Next, mp::Hit::Stop, mp::Hit::Volume, mp::Hit::Maximize};
    for (int i = 0; i < mp::BUTTON_COUNT; i++) {
        const mp::Box b = mp::button((mp::Button)i);
        CHECK(mp::hit(b.x + b.w * 0.5f, b.y + b.h * 0.5f) == expect[i]);
    }
    float f = -1.0f;
    CHECK(mp::hit(prog.x, prog.y + prog.h * 0.5f, &f) == mp::Hit::Seek && f < 0.01f);
    CHECK(mp::hit(prog.x + prog.w * 0.5f, prog.y + prog.h * 0.5f, &f) == mp::Hit::Seek && std::fabs(f - 0.5f) < 0.01f);
    CHECK(mp::hit(prog.x + prog.w, prog.y + prog.h * 0.5f, &f) == mp::Hit::Seek && f > 0.99f);
    CHECK(mp::hit(prog.x - 4.0f, prog.y + prog.h * 0.5f, &f) == mp::Hit::Seek && f == 0.0f);   // (forgiving at the ends, clamped)
    CHECK(mp::hit(art.x + art.w * 0.5f, art.y + art.h * 0.5f) == mp::Hit::Body);
    CHECK(mp::hit(text.x + 40.0f, text.y + 8.0f) == mp::Hit::Body);
    CHECK(mp::hit(bar.x + 3.0f, bar.y - 20.0f) == mp::Hit::None);
    CHECK(mp::hit(bar.x + 3.0f, bar.y + bar.h + 2.0f) == mp::Hit::None);
    CHECK(mp::hit(10.0f, bar.y + 20.0f) == mp::Hit::None);                                      // (the sidebar)
    // The gap between two neighbouring buttons belongs to the nearer one.
    const mp::Box a = mp::button(mp::Button::Prev), b = mp::button(mp::Button::PlayPause);
    CHECK(mp::hit(a.x + a.w + 1.0f, a.y + a.h * 0.5f) == mp::Hit::Prev);
    CHECK(mp::hit(b.x - 1.0f, b.y + b.h * 0.5f) == mp::Hit::PlayPause);

    // The waveform sits between the text and the buttons; the volume flyout is above the bar, top of its track = full.
    const mp::Box wave = mp::wave(), panel = mp::volumePanel(), track = mp::volumeTrack();
    CHECK(wave.x >= text.x + text.w && wave.x + wave.w < first.x && wave.y >= bar.y && wave.y + wave.h <= prog.y);
    CHECK(panel.y + panel.h < bar.y && panel.x >= layout::CONTENT_X && panel.x + panel.w <= bar.x + bar.w);
    CHECK(mp::volumeFraction(track.y) == 1.0f && mp::volumeFraction(track.y + track.h) == 0.0f);
    CHECK(mp::volumeFraction(0.0f) == 1.0f && mp::volumeFraction(bar.y) == 0.0f);

    // Seeking: a fraction of the track, never the very end.
    CHECK(mp::seekTarget(0.0f, 200.0) == 0.0);
    CHECK(std::fabs(mp::seekTarget(0.5f, 200.0) - 100.0) < 1e-9);
    CHECK(mp::seekTarget(1.0f, 200.0) <= 199.0 && mp::seekTarget(1.0f, 200.0) > 150.0);
    CHECK(mp::seekTarget(2.0f, 200.0) <= 199.0 && mp::seekTarget(-1.0f, 200.0) == 0.0);          // (clamped)
    CHECK(mp::seekTarget(0.5f, 0.0) == 0.0 && mp::seekTarget(0.5f, 0.5) == 0.0);                  // (no duration / a tiny one)

    // B: back in any sub-menu; at the top level it stops music playing in the menus, otherwise it is the usual "Menu".
    CHECK(mp::onBack(3, true) == mp::BackAction::Back && mp::onBack(2, false) == mp::BackAction::Back && mp::onBack(2, true) == mp::BackAction::Back);
    CHECK(mp::onBack(1, true) == mp::BackAction::StopMusic);
    CHECK(mp::onBack(1, false) == mp::BackAction::Menu);
    CHECK(mp::onBack(0, true) == mp::BackAction::StopMusic);

    // The room the bar takes, and how the lists give it back.
    CHECK(mp::reserveFor(false) == 0.0f && mp::reserveFor(true) == mp::RESERVE);
    layout::bottomReserve() = 0.0f;
    const int rowsFull = layout::visibleRows();
    const ui::Rect fabFull = layout::fabRect(0, 1);
    layout::bottomReserve() = mp::reserveFor(true);
    const int rowsMini = layout::visibleRows();
    const ui::Rect fabMini = layout::fabRect(0, 1);
    CHECK(rowsMini == rowsFull - 1);                                    // one row less
    CHECK(fabMini.y < fabFull.y - 70.0f && fabMini.y + fabMini.h < bar.y); // the floating buttons move up, clear of the bar
    layout::bottomReserve() = 0.0f;
    CHECK_EQ(layout::visibleRows(), rowsFull);

    // Time text.
    CHECK(mp::timeText(65.0, 222.0) == "1:05 / 3:42");
    CHECK(mp::timeText(3725.0, 7200.0) == "1:02:05 / 2:00:00");
    CHECK(mp::timeText(7.9, 0.0) == "0:07");
    CHECK(mp::timeText(-3.0, 60.0) == "0:00 / 1:00");
    return check::finish("test_miniplayer");
}
