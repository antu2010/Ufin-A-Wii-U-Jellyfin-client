// Translating Wii Remote / Nunchuk / Classic Controller / Pro Controller
// buttons into the GamePad's button bits, so the whole app keeps
// thinking in one button set (VPAD_BUTTON_*). Pure: no wut includes, the
// values are copied from wut's vpad/input.h and padscore/wpad.h (and
// checked against them with static_asserts in input.cpp), so the host
// tests can run these tables.
#pragma once
#include <cstdint>

namespace pad {

// GamePad (VPAD) bits
static const uint32_t A = 0x8000, B = 0x4000, X = 0x2000, Y = 0x1000;
static const uint32_t LEFT = 0x0800, RIGHT = 0x0400, UP = 0x0200, DOWN = 0x0100;
static const uint32_t ZL = 0x0080, ZR = 0x0040, L = 0x0020, R = 0x0010;
static const uint32_t PLUS = 0x0008, MINUS = 0x0004, HOME = 0x0002;
static const uint32_t STICK_R_LEFT = 0x04000000, STICK_R_RIGHT = 0x02000000;
static const uint32_t STICK_R_UP = 0x01000000, STICK_R_DOWN = 0x00800000;
static const uint32_t STICK_L_LEFT = 0x40000000, STICK_L_RIGHT = 0x20000000;
static const uint32_t STICK_L_UP = 0x10000000, STICK_L_DOWN = 0x08000000;
static const uint32_t STICK_R_CLICK = 0x00020000; // pressing the right stick in (GamePad, Pro Controller)

// "Add the selected song to a playlist" while browsing: the right stick pushed up (GamePad, Pro Controller,
// Classic Controller) or 1 and 2 pressed together (Wii Remote, with or without a Nunchuk). Nothing else in the
// app reads the right stick, so it collides with no other action; the Wii Remote has no free button, hence the
// chord.
static const uint32_t ADD_TO_PLAYLIST = STICK_R_UP;

namespace wiimote {
static const uint32_t CHORD_ONE_TWO = 0x00010000; // synthetic: made by ChordFilter below, never sent by the remote
static const uint32_t LEFT = 0x0001, RIGHT = 0x0002, DOWN = 0x0004, UP = 0x0008, PLUS = 0x0010;
static const uint32_t TWO = 0x0100, ONE = 0x0200, B = 0x0400, A = 0x0800, MINUS = 0x1000;
static const uint32_t Z = 0x2000, C = 0x4000, HOME = 0x8000;
}
namespace nunchuk {
static const uint32_t STICK_LEFT = 0x0001, STICK_RIGHT = 0x0002, STICK_DOWN = 0x0004, STICK_UP = 0x0008;
static const uint32_t Z = 0x2000, C = 0x4000;
}
namespace classic {
static const uint32_t UP = 0x00000001, LEFT = 0x00000002, ZR = 0x00000004, X = 0x00000008, A = 0x00000010;
static const uint32_t Y = 0x00000020, B = 0x00000040, ZL = 0x00000080, R = 0x00000200, PLUS = 0x00000400;
static const uint32_t HOME = 0x00000800, MINUS = 0x00001000, L = 0x00002000, DOWN = 0x00004000;
static const uint32_t RIGHT = 0x00008000;
static const uint32_t STICK_L_LEFT = 0x00010000, STICK_L_RIGHT = 0x00020000, STICK_L_DOWN = 0x00040000;
static const uint32_t STICK_L_UP = 0x00080000, STICK_R_LEFT = 0x00100000, STICK_R_RIGHT = 0x00200000;
static const uint32_t STICK_R_DOWN = 0x00400000, STICK_R_UP = 0x00800000;
}
namespace pro {
static const uint32_t UP = 0x00000001, LEFT = 0x00000002, ZR = 0x00000004, X = 0x00000008, A = 0x00000010;
static const uint32_t Y = 0x00000020, B = 0x00000040, ZL = 0x00000080, R = 0x00000200, PLUS = 0x00000400;
static const uint32_t HOME = 0x00000800, MINUS = 0x00001000, L = 0x00002000, DOWN = 0x00004000;
static const uint32_t RIGHT = 0x00008000;
static const uint32_t STICK_L_UP = 0x00200000, STICK_L_DOWN = 0x00100000, STICK_L_LEFT = 0x00040000;
static const uint32_t STICK_L_RIGHT = 0x00080000, STICK_R_UP = 0x02000000, STICK_R_DOWN = 0x01000000;
static const uint32_t STICK_R_LEFT = 0x00400000, STICK_R_RIGHT = 0x00800000;
static const uint32_t STICK_R_CLICK = 0x00010000;
}

struct BitMap {
    uint32_t from, to;
};

template <int N>
inline uint32_t mapBits(uint32_t in, const BitMap (&table)[N]) {
    uint32_t out = 0;
    for (int i = 0; i < N; i++) {
        if (in & table[i].from) out |= table[i].to;
    }
    return out;
}

// Wii Remote held upright (pointing at the TV): D-pad, A, B (trigger);
// 1 and 2 stand in for X (search) and Y (favourite / tracks).
inline uint32_t fromWiimote(uint32_t b) {
    static const BitMap t[] = {
        {wiimote::UP, UP}, {wiimote::DOWN, DOWN}, {wiimote::LEFT, LEFT}, {wiimote::RIGHT, RIGHT},
        {wiimote::A, A}, {wiimote::B, B}, {wiimote::ONE, X}, {wiimote::TWO, Y},
        {wiimote::PLUS, PLUS}, {wiimote::MINUS, MINUS}, {wiimote::HOME, HOME},
        {wiimote::CHORD_ONE_TWO, ADD_TO_PLAYLIST},
    };
    return mapBits(b, t);
}

// Turns "1 and 2 pressed together" into one chord press. A lone press of 1 or 2 is held back for a short
// grace period (CHORD_WINDOW_MS) in case the other follows; when it does not, the press goes through as usual,
// a few frames late. Everything else passes untouched. One filter per Wii Remote.
class ChordFilter {
public:
    static const uint32_t CHORD_WINDOW_MS = 40;

    // core: the remote's trigger / hold bits as read; nowMs: any monotonic millisecond clock.
    void step(uint32_t& trigger, uint32_t& hold, uint32_t nowMs) {
        const uint32_t both = wiimote::ONE | wiimote::TWO;
        const uint32_t pressedNow = trigger & both; // (before a held-back press is let through below)
        // Both newly pressed in one read, or the second arrives while the first is still held back.
        const bool chord = ((trigger & both) == both) ||
                           (pending_ && (trigger & (both & ~pending_)) && (hold & pending_));
        if (chord) {
            trigger &= ~both;
            hold &= ~both;
            trigger |= wiimote::CHORD_ONE_TWO;
            hold |= wiimote::CHORD_ONE_TWO;
            pending_ = 0;
            held_ = both; // both stay quiet until released
            return;
        }
        if (held_) { // part of a chord (or a chord that has not been let go of yet): swallow until released
            held_ &= hold & both;
            trigger &= ~both;
            hold &= ~both;
            if (held_) hold |= wiimote::CHORD_ONE_TWO;
            return;
        }
        if (pending_) {
            if (nowMs - since_ >= CHORD_WINDOW_MS || !(hold & pending_)) {
                // Waited long enough (or it was let go): the press is a real one.
                trigger |= pending_;
                pending_ = 0;
            } else {
                hold &= ~pending_;
            }
        }
        const uint32_t lone = pressedNow;
        if (lone && !pending_ && !(hold & both & ~lone)) {
            pending_ = lone; // exactly one of them, the other not down: wait a moment
            since_ = nowMs;
            trigger &= ~lone;
            hold &= ~lone;
        }
    }

private:
    uint32_t pending_ = 0; // ONE or TWO, held back
    uint32_t held_ = 0;    // the chord's buttons, still down
    uint32_t since_ = 0;
};

// The Wii Remote's hand cursor: when it shows, and when A is a click where it points (like a finger on the touch
// screen) and when it is the ordinary A button. It shows once the remote is moved while pointing at the screen, and
// goes away when the d-pad is used or the remote points elsewhere, so button-only use is as it was.
class PointerFilter {
public:
    static const uint32_t LOST_MS = 600; // the sensor bar drops out for a moment now and then: the hand stays

    // valid: the remote sees the sensor bar. x, y: where it points (1280x720). aTrigger / aHold: its A button.
    // dpad: any d-pad press this read.
    void step(bool valid, float x, float y, bool aTrigger, bool aHold, bool dpad, uint32_t nowMs) {
        if (pressing_ && !aHold) pressing_ = false;
        if (valid) {
            validAt_ = nowMs;
            if (!anchored_) { anchored_ = true; anchorX_ = x; anchorY_ = y; x_ = x; y_ = y; }
            const float ax = x - anchorX_, ay = y - anchorY_;
            const float need = dismissed_ ? 90.0f : 14.0f; // (after the d-pad it takes a real movement to come back)
            if (ax * ax + ay * ay > need * need) {
                anchorX_ = x; anchorY_ = y;
                visible_ = true;
                dismissed_ = false;
            }
            // While A is held the hand stays where it clicked, so a shaky click is not taken for a drag; a real
            // movement lets go of it. Otherwise: steadied when moving a little, immediate when moving a lot.
            const float px = x - pressX_, py = y - pressY_;
            if (pressing_ && !dragging_ && px * px + py * py > 40.0f * 40.0f) dragging_ = true;
            if (!pressing_ || dragging_) {
                const float dx = x - x_, dy = y - y_;
                const float k = dx * dx + dy * dy > 60.0f * 60.0f ? 1.0f : 0.4f;
                x_ += dx * k; y_ += dy * k;
            }
        } else if (anchored_ && nowMs - validAt_ > LOST_MS) {
            visible_ = false;
            anchored_ = false;
            pressing_ = false;
        }
        if (dpad) { visible_ = false; dismissed_ = true; pressing_ = false; anchorX_ = x_; anchorY_ = y_; }
        if (visible_ && aTrigger) { // only a new press: a held A from before is not a click
            pressing_ = true;
            dragging_ = false;
            pressX_ = x_; pressY_ = y_;
        }
    }
    bool visible() const { return visible_; }
    bool pressing() const { return pressing_; }
    float x() const { return x_; }
    float y() const { return y_; }

private:
    bool visible_ = false, pressing_ = false, dragging_ = false, dismissed_ = false, anchored_ = false;
    float x_ = 0, y_ = 0, anchorX_ = 0, anchorY_ = 0, pressX_ = 0, pressY_ = 0;
    uint32_t validAt_ = 0;
};

// Nunchuk: stick moves like the left stick; C and Z are L and R (page up
// / down in lists, previous / next track in music).
inline uint32_t fromNunchuk(uint32_t b) {
    static const BitMap t[] = {
        {nunchuk::STICK_UP, STICK_L_UP}, {nunchuk::STICK_DOWN, STICK_L_DOWN},
        {nunchuk::STICK_LEFT, STICK_L_LEFT}, {nunchuk::STICK_RIGHT, STICK_L_RIGHT},
        {nunchuk::C, L}, {nunchuk::Z, R},
    };
    return mapBits(b, t);
}

// Classic Controller: same layout and names as the GamePad.
inline uint32_t fromClassic(uint32_t b) {
    static const BitMap t[] = {
        {classic::UP, UP}, {classic::DOWN, DOWN}, {classic::LEFT, LEFT}, {classic::RIGHT, RIGHT},
        {classic::A, A}, {classic::B, B}, {classic::X, X}, {classic::Y, Y},
        {classic::L, L}, {classic::R, R}, {classic::ZL, ZL}, {classic::ZR, ZR},
        {classic::PLUS, PLUS}, {classic::MINUS, MINUS}, {classic::HOME, HOME},
        {classic::STICK_L_UP, STICK_L_UP}, {classic::STICK_L_DOWN, STICK_L_DOWN},
        {classic::STICK_L_LEFT, STICK_L_LEFT}, {classic::STICK_L_RIGHT, STICK_L_RIGHT},
        {classic::STICK_R_UP, STICK_R_UP}, {classic::STICK_R_DOWN, STICK_R_DOWN},
        {classic::STICK_R_LEFT, STICK_R_LEFT}, {classic::STICK_R_RIGHT, STICK_R_RIGHT},
    };
    return mapBits(b, t);
}

// Wii U Pro Controller: same layout as the GamePad (its stick bits differ).
inline uint32_t fromPro(uint32_t b) {
    static const BitMap t[] = {
        {pro::UP, UP}, {pro::DOWN, DOWN}, {pro::LEFT, LEFT}, {pro::RIGHT, RIGHT},
        {pro::A, A}, {pro::B, B}, {pro::X, X}, {pro::Y, Y},
        {pro::L, L}, {pro::R, R}, {pro::ZL, ZL}, {pro::ZR, ZR},
        {pro::PLUS, PLUS}, {pro::MINUS, MINUS}, {pro::HOME, HOME},
        {pro::STICK_L_UP, STICK_L_UP}, {pro::STICK_L_DOWN, STICK_L_DOWN},
        {pro::STICK_L_LEFT, STICK_L_LEFT}, {pro::STICK_L_RIGHT, STICK_L_RIGHT},
        {pro::STICK_R_UP, STICK_R_UP}, {pro::STICK_R_DOWN, STICK_R_DOWN},
        {pro::STICK_R_LEFT, STICK_R_LEFT}, {pro::STICK_R_RIGHT, STICK_R_RIGHT},
        {pro::STICK_R_CLICK, STICK_R_CLICK},
    };
    return mapBits(b, t);
}

// Extension types (padscore WPAD_EXT_*).
static const uint8_t EXT_CORE = 0x00, EXT_NUNCHUK = 0x01, EXT_CLASSIC = 0x02, EXT_MPLUS_NUNCHUK = 0x06,
                     EXT_MPLUS_CLASSIC = 0x07, EXT_PRO = 0x1f;

// One controller's reading -> GamePad bits. `core` is the Wii Remote's own
// buttons (unused for the Pro Controller, which has none), `ext` the
// extension's.
inline uint32_t fromKpad(uint8_t extensionType, uint32_t core, uint32_t ext) {
    switch (extensionType) {
        case EXT_PRO: return fromPro(ext);
        case EXT_CLASSIC:
        case EXT_MPLUS_CLASSIC: return fromWiimote(core) | fromClassic(ext);
        case EXT_NUNCHUK:
        case EXT_MPLUS_NUNCHUK: return fromWiimote(core) | fromNunchuk(ext);
        default: return fromWiimote(core);
    }
}

} // namespace pad
