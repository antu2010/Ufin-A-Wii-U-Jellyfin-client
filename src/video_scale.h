// video_scale.h -- how the decoded picture is mapped onto a render target.
//
// Pure maths with no wut/GX2 includes, so VideoOutput (the only caller on
// the console), the config loader (Settings > Video scaling) and the host
// tests all share one definition -- same split as video_size.h.
//
//   Fit      Keep the picture's display aspect ratio: shrink it until it fits
//            inside the target and leave black bars on the other axis. The
//            long-standing behaviour and the default.
//   Stretch  Ignore the aspect ratio and fill the whole target. The picture is
//            deliberately distorted when its shape differs from the target's --
//            what a user wants when the TV has its own 4:3 / 16:9 switch.
//   Force16x9 / Force4x3
//            Show the picture as 16:9 / 4:3 whatever its own shape is, as large
//            as fits (bars on the other axis). For a file whose stored aspect is
//            wrong, or a TV that squeezes one shape: the same maths as Fit with
//            the aspect replaced, so the picture is still distorted if the source
//            is not that shape -- that is what "force" means.
//
// Why this is only a vertex-buffer change: VideoOutput draws one quad in clip
// space (-1..1 on both axes = the whole viewport) and the viewport is the real
// colour buffer of the target being drawn, so "scale" here means how much of
// the clip square the quad covers. Stretch covers all of it; no extra pass, no
// extra texture, no shader change.
#pragma once
#include <cstring>

namespace videoscale {

// The numbers are only ever used in memory (g_sessionScale); config.json stores the wireName.
enum class Mode { Fit = 0, Stretch = 1, Force16x9 = 2, Force4x3 = 3 };
constexpr int kModeCount = 4;

constexpr Mode kDefault = Mode::Fit;

// The value used for "video_scaling" in config.json.
inline const char* wireName(Mode m) {
    switch (m) {
        case Mode::Stretch: return "stretch";
        case Mode::Force16x9: return "force_16_9";
        case Mode::Force4x3: return "force_4_3";
        default: return "fit";
    }
}

// Settings row / flyout text.
inline const char* displayName(Mode m) {
    switch (m) {
        case Mode::Stretch: return "Stretch";
        case Mode::Force16x9: return "Force 16:9";
        case Mode::Force4x3: return "Force 4:3";
        default: return "Fit";
    }
}

// One line saying what the mode does, for the Settings row.
inline const char* description(Mode m) {
    switch (m) {
        case Mode::Stretch: return "Stretch: the picture fills the whole screen, distorted if its shape differs (for a TV with its own 4:3 / 16:9 switch)";
        case Mode::Force16x9: return "Force 16:9: shown as 16:9 whatever the file says, as large as fits (bars above and below on a 4:3 screen)";
        case Mode::Force4x3: return "Force 4:3: shown as 4:3 whatever the file says, as large as fits (bars left and right on a 16:9 screen)";
        default: return "Fit: the picture keeps its shape, with black bars where it does not fill the screen";
    }
}

// config.json value -> mode. Anything unrecognised (a typo, a value from a
// newer Ufin, null) is Fit, the default, rather than an error: the setting is
// cosmetic and must never stop a config from loading.
inline Mode parse(const char* name) {
    if (name) {
        for (int i = 0; i < kModeCount; i++)
            if (std::strcmp(name, wireName((Mode)i)) == 0) return (Mode)i;
    }
    return kDefault;
}

// The next (dir > 0) or previous mode, wrapping round: Fit, Stretch, Force 16:9, Force 4:3.
inline Mode step(Mode m, int dir) { return (Mode)((((int)m + (dir < 0 ? -1 : 1)) % kModeCount + kModeCount) % kModeCount); }

// Half-extent of the quad in clip space, per axis (1.0 = touches that edge of
// the target).
struct QuadScale {
    float sx;
    float sy;
};

// `displayAspect` is the width/height the picture should be *shown* at (see
// VideoOutput::init); <= 0 means unknown, which Fit treats as "fill" because
// there is nothing to preserve. targetWidth/targetHeight are the real size of
// the colour buffer being drawn into, not an assumed 1280x720: a 480p TV
// buffer is 640x480 or 854x480 and a 1080p TV's is 1920x1080.
inline QuadScale quadScale(Mode mode, double displayAspect, unsigned targetWidth, unsigned targetHeight) {
    QuadScale s{1.0f, 1.0f};
    if (mode == Mode::Force16x9) displayAspect = 16.0 / 9.0;
    else if (mode == Mode::Force4x3) displayAspect = 4.0 / 3.0;
    if (mode == Mode::Stretch || displayAspect <= 0.0 || targetWidth == 0 || targetHeight == 0) return s;

    const double targetAspect = (double)targetWidth / (double)targetHeight;
    if (displayAspect > targetAspect) {
        s.sy = (float)(targetAspect / displayAspect); // wider than the target: bars above and below
    } else {
        s.sx = (float)(displayAspect / targetAspect); // narrower: bars left and right
    }
    return s;
}

} // namespace videoscale
