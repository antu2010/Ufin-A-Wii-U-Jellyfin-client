// Fit / Stretch: the quad VideoOutput draws, and the setting's wire format.
#include "check.h"
#include "video_scale.h"

using videoscale::Mode;
using videoscale::quadScale;

int main() {
    // Fit keeps the aspect ratio: a 4:3 picture on a 16:9 target is pillarboxed (x shrinks), a 2.39:1 one on a
    // 16:9 target letterboxed (y shrinks), a matching one fills.
    {
        auto q = quadScale(Mode::Fit, 4.0 / 3.0, 1280, 720);
        CHECK_NEAR(q.sx, (4.0 / 3.0) / (16.0 / 9.0), 1e-6);
        CHECK_NEAR(q.sy, 1.0, 1e-9);
        q = quadScale(Mode::Fit, 2.39, 1280, 720);
        CHECK_NEAR(q.sx, 1.0, 1e-9);
        CHECK_NEAR(q.sy, (16.0 / 9.0) / 2.39, 1e-6);
        q = quadScale(Mode::Fit, 16.0 / 9.0, 1920, 1080);
        CHECK_NEAR(q.sx, 1.0, 1e-9);
        CHECK_NEAR(q.sy, 1.0, 1e-9);
    }
    // ...measured against the real target, not an assumed 16:9: on a 4:3 TV buffer (640x480) 16:9 video is
    // letterboxed and 4:3 video fills.
    {
        auto q = quadScale(Mode::Fit, 16.0 / 9.0, 640, 480);
        CHECK_NEAR(q.sx, 1.0, 1e-9);
        CHECK_NEAR(q.sy, (4.0 / 3.0) / (16.0 / 9.0), 1e-6);
        q = quadScale(Mode::Fit, 4.0 / 3.0, 640, 480);
        CHECK_NEAR(q.sx, 1.0, 1e-9);
        CHECK_NEAR(q.sy, 1.0, 1e-9);
        q = quadScale(Mode::Fit, 16.0 / 9.0, 854, 480); // the GamePad's size
        CHECK_NEAR(q.sx, 1.0, 1e-2);
        CHECK_NEAR(q.sy, 1.0, 1e-2);
    }
    // Stretch always covers the whole target whatever the shapes are -- this is the point of the mode.
    {
        const double aspects[] = {4.0 / 3.0, 16.0 / 9.0, 2.39, 1.0, 0.5625, 21.0 / 9.0, 0.0, -1.0};
        const unsigned sizes[][2] = {{1280, 720}, {1920, 1080}, {640, 480}, {854, 480}, {720, 480}, {1000, 3000}};
        for (double a : aspects)
            for (auto& sz : sizes) {
                auto q = quadScale(Mode::Stretch, a, sz[0], sz[1]);
                CHECK_NEAR(q.sx, 1.0, 1e-12);
                CHECK_NEAR(q.sy, 1.0, 1e-12);
            }
    }
    // Fit never overflows the target on either axis, and one axis always touches an edge.
    {
        for (double a : {0.3, 1.0, 1.33, 1.78, 2.0, 2.39, 4.0}) {
            auto q = quadScale(Mode::Fit, a, 1280, 720);
            CHECK(q.sx <= 1.0f && q.sy <= 1.0f && q.sx > 0.0f && q.sy > 0.0f);
            CHECK(q.sx == 1.0f || q.sy == 1.0f);
            // The shown shape is the display aspect: (sx * W) / (sy * H) == a.
            CHECK_NEAR((q.sx * 1280.0) / (q.sy * 720.0), a, 1e-4);
        }
    }
    // Unknown aspect or a degenerate target: fill (nothing to preserve; never divide by zero).
    {
        auto q = quadScale(Mode::Fit, 0.0, 1280, 720);
        CHECK_NEAR(q.sx, 1.0, 1e-9); CHECK_NEAR(q.sy, 1.0, 1e-9);
        q = quadScale(Mode::Fit, 1.78, 0, 720);
        CHECK_NEAR(q.sx, 1.0, 1e-9); CHECK_NEAR(q.sy, 1.0, 1e-9);
        q = quadScale(Mode::Fit, 1.78, 1280, 0);
        CHECK_NEAR(q.sx, 1.0, 1e-9); CHECK_NEAR(q.sy, 1.0, 1e-9);
    }

    // Force 16:9 / 4:3: the shape is the forced one whatever the source's aspect is, as large as fits.
    {
        for (double src : {1.0, 4.0 / 3.0, 16.0 / 9.0, 2.39, 0.0}) {
            auto q = quadScale(Mode::Force4x3, src, 1280, 720); // 4:3 on a 16:9 target: bars left and right
            CHECK_NEAR(q.sx, (4.0 / 3.0) / (16.0 / 9.0), 1e-6);
            CHECK_NEAR(q.sy, 1.0, 1e-9);
            q = quadScale(Mode::Force16x9, src, 1280, 720); // 16:9 on 16:9: fills
            CHECK_NEAR(q.sx, 1.0, 1e-9);
            CHECK_NEAR(q.sy, 1.0, 1e-9);
            q = quadScale(Mode::Force16x9, src, 640, 480); // 16:9 on a 4:3 target: bars above and below
            CHECK_NEAR(q.sx, 1.0, 1e-9);
            CHECK_NEAR(q.sy, (4.0 / 3.0) / (16.0 / 9.0), 1e-6);
            q = quadScale(Mode::Force4x3, src, 640, 480);
            CHECK_NEAR(q.sx, 1.0, 1e-9);
            CHECK_NEAR(q.sy, 1.0, 1e-9);
        }
        // Forced shape as shown: (sx * W) / (sy * H) is the forced aspect on any target.
        for (auto& sz : {std::pair<unsigned, unsigned>{1920, 1080}, {854, 480}, {720, 480}}) {
            auto a = quadScale(Mode::Force4x3, 2.39, sz.first, sz.second);
            CHECK_NEAR((a.sx * sz.first) / (a.sy * sz.second), 4.0 / 3.0, 1e-4);
            auto b = quadScale(Mode::Force16x9, 1.0, sz.first, sz.second);
            CHECK_NEAR((b.sx * sz.first) / (b.sy * sz.second), 16.0 / 9.0, 1e-4);
        }
    }

    // Wire format: the default is Fit; unknown values never fail.
    CHECK(videoscale::kDefault == Mode::Fit);
    CHECK(videoscale::parse("fit") == Mode::Fit);
    CHECK(videoscale::parse("stretch") == Mode::Stretch);
    CHECK(videoscale::parse("") == Mode::Fit);
    CHECK(videoscale::parse(nullptr) == Mode::Fit);
    CHECK(videoscale::parse("Stretch") == Mode::Fit); // (exact spelling, like the other config strings)
    CHECK(videoscale::parse("zoom") == Mode::Fit);
    CHECK(videoscale::parse("force_16_9") == Mode::Force16x9);
    CHECK(videoscale::parse("force_4_3") == Mode::Force4x3);
    for (int i = 0; i < videoscale::kModeCount; i++) CHECK(videoscale::parse(videoscale::wireName((Mode)i)) == (Mode)i);
    // Stepping visits every mode in order and wraps both ways.
    CHECK(videoscale::step(Mode::Fit, 1) == Mode::Stretch);
    CHECK(videoscale::step(Mode::Stretch, 1) == Mode::Force16x9);
    CHECK(videoscale::step(Mode::Force16x9, 1) == Mode::Force4x3);
    CHECK(videoscale::step(Mode::Force4x3, 1) == Mode::Fit);
    CHECK(videoscale::step(Mode::Fit, -1) == Mode::Force4x3);
    CHECK(videoscale::step(Mode::Stretch, -1) == Mode::Fit);
    for (int i = 0; i < videoscale::kModeCount; i++) CHECK(videoscale::step(videoscale::step((Mode)i, 1), -1) == (Mode)i);
    CHECK_STR(videoscale::displayName(Mode::Force16x9), "Force 16:9");
    CHECK_STR(videoscale::displayName(Mode::Force4x3), "Force 4:3");
    CHECK_STR(videoscale::displayName(Mode::Fit), "Fit");
    CHECK_STR(videoscale::displayName(Mode::Stretch), "Stretch");

    return check::finish("test_video_scale");
}
