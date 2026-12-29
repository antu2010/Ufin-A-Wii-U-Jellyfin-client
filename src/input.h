// All controllers as one: the GamePad plus up to four Wii Remotes (alone,
// with a Nunchuk, a Classic Controller) or Wii U Pro Controllers, merged
// into GamePad button bits (VPAD_BUTTON_*) -- see input_map.h. Menus and
// playback read this instead of the GamePad directly, so everything works
// with the GamePad put away.
#pragma once
#include <cstdint>

struct KPADStatus;

namespace input {

struct State {
    uint32_t hold = 0;     // buttons down now (any controller)
    uint32_t trigger = 0;  // pressed since the last read
    bool touched = false;  // GamePad touch screen, in the UI's 1280x720 space
    float touchX = 0, touchY = 0;
    bool pointer = false;  // the Wii Remote's hand cursor is showing (its A then counts as a touch there)
    float pointerX = 0, pointerY = 0;
    int pointerPlayer = 0;     // which remote (0-3)
    bool pointerDown = false;  // its A is held
};

void init();      // KPAD + Pro Controller support; call once at start-up
void shutdown();

// Reads every controller once. Call once per loop iteration.
// hand: let a pointing Wii Remote drive a cursor (only for screens that handle touch everywhere A works).
State read(bool hand = true);

// The hand as of the last read(), for the frame's overlay (ui::Gfx draws it on every screen).
struct Pointer {
    bool shown = false, down = false;
    float x = 0, y = 0;
    int player = 0;
};
Pointer pointer();

// Which controller was used last: 0-3 = Wii Remote / Pro Controller
// channel, 4 = GamePad (where the keyboard should appear).
int lastController();

// True when the controller used last is a Wii Remote (alone or with a Nunchuk): it has no right stick, so
// "add to playlist" is 1 + 2 there (see pad::ADD_TO_PLAYLIST). False for the GamePad, Pro and Classic Controllers.
bool lastIsWiiRemote();

// The last raw reading of a Wii Remote channel, or nullptr if nothing is
// connected there (the software keyboard wants these for pointing).
const KPADStatus* kpad(int channel);

} // namespace input
