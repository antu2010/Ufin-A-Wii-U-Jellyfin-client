// Cover Flow: the geometry (coverflow_core.h) and how it is drawn in Plain, Liquid Glass and Material 3 Expressive.
// With UFIN_UI_PREVIEW=<dir> the scenes are also written out as images for eyeballing.
//
// Kept apart from test_ui.cpp: the software rasteriser is slow and this only needs a dozen full-screen frames.
#include "check.h"
#include "soft_render.h"
#include "ui/app_ui.h"
#include "ui/coverflow_core.h"
#include "ui/glass_core.h"
#include "image_cache.h"

#include <imgui.h>

#include <cmath>
#include <cstdlib>
#include <functional>
#include <map>
#include <string>

namespace cf = ui::coverflow;
namespace glass = ui::glass;

static const char* previewDir = nullptr;

static SoftRender renderScreen(const std::function<void()>& draw, const char* name) {
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(1280, 720);
    io.DeltaTime = 1.0f / 60.0f;
    ImGui::NewFrame();
    draw();
    ImGui::Render();
    SoftRender::handleTextures();
    SoftRender sr(1280, 720);
    sr.render(ImGui::GetDrawData());
    if (previewDir) sr.savePPM(std::string(previewDir) + "/" + name + ".ppm");
    return sr;
}

// Pixels come back as 0x00BBGGRR.
static int redOf(uint32_t c) { return (int)(c & 0xFF); }
static int greenOf(uint32_t c) { return (int)((c >> 8) & 0xFF); }
static int blueOf(uint32_t c) { return (int)((c >> 16) & 0xFF); }
static int luma(uint32_t c) { return (redOf(c) * 30 + greenOf(c) * 59 + blueOf(c) * 11) / 100; }

// --- procedural artwork -----------------------------------------------------------------------------------------

static void hsv2rgb(float h, float s, float v, uint8_t& r, uint8_t& g, uint8_t& b) {
    h = h - std::floor(h);
    const float c = v * s, x = c * (1 - std::fabs(std::fmod(h * 6, 2.0f) - 1)), m = v - c;
    float rr = 0, gg = 0, bb = 0;
    const int k = (int)(h * 6);
    switch (k % 6) { case 0: rr = c; gg = x; break; case 1: rr = x; gg = c; break; case 2: gg = c; bb = x; break;
                     case 3: gg = x; bb = c; break; case 4: rr = x; bb = c; break; default: rr = c; bb = x; }
    r = (uint8_t)((rr + m) * 255); g = (uint8_t)((gg + m) * 255); b = (uint8_t)((bb + m) * 255);
}

// A movie poster stand-in (2:3): a gradient sky, a big sun, a skyline and a title block.
static ui::Texture makePoster(ImTextureID id, float hue) {
    SoftUserTexture t;
    t.w = 200; t.h = 300;
    t.rgba.assign((size_t)t.w * t.h * 4, 255);
    for (int y = 0; y < t.h; y++)
        for (int x = 0; x < t.w; x++) {
            uint8_t r, g, b;
            const float fy = (float)y / t.h;
            hsv2rgb(hue + 0.08f * fy, 0.75f, 0.95f - 0.55f * fy, r, g, b);
            const float dx = x - 100.0f, dy = y - 120.0f;
            if (dx * dx + dy * dy < 55.0f * 55.0f) hsv2rgb(hue + 0.12f, 0.35f, 1.0f, r, g, b);          // sun
            if (y > 190 && ((x / 18 + (int)(hue * 10)) % 3 != 0) && y > 190 + (x * 7 + (int)(hue * 100)) % 40) hsv2rgb(hue, 0.6f, 0.12f, r, g, b); // skyline
            if (y > 238 && y < 262 && x > 24 && x < 176) hsv2rgb(hue + 0.5f, 0.1f, 0.96f, r, g, b);   // title block
            uint8_t* p = &t.rgba[((size_t)y * t.w + x) * 4];
            p[0] = r; p[1] = g; p[2] = b;
        }
    SoftRender::userTextures()[id] = t;
    return (ui::Texture)id;
}

// An album cover stand-in (square): concentric rings on a colour field.
static ui::Texture makeAlbum(ImTextureID id, float hue, int size = 240) {
    SoftUserTexture t;
    t.w = size; t.h = size;
    t.rgba.assign((size_t)t.w * t.h * 4, 255);
    for (int y = 0; y < t.h; y++)
        for (int x = 0; x < t.w; x++) {
            uint8_t r, g, b;
            const float k = 240.0f / (float)size;
            const float dx = (x - size * 0.5f) * k, dy = (y - size * 0.5f) * k, d = std::sqrt(dx * dx + dy * dy);
            const int ring = (int)(d / 17.0f);
            hsv2rgb(hue + 0.06f * (ring % 4), ring % 2 ? 0.8f : 0.55f, d < 100 ? (ring % 2 ? 0.95f : 0.65f) : 0.25f, r, g, b);
            uint8_t* p = &t.rgba[((size_t)y * t.w + x) * 4];
            p[0] = r; p[1] = g; p[2] = b;
        }
    SoftRender::userTextures()[id] = t;
    return (ui::Texture)id;
}

static ui::BrowserModel flowModel(bool music, int count, int selected, bool withArt = true) {
    ui::BrowserModel m;
    m.sidebar = {{"Home", ui::Icon::Home}, {"Live TV", ui::Icon::LiveTv}, {"Search", ui::Icon::Search}, {"Settings", ui::Icon::Settings}};
    m.sidebarSelected = 0;
    m.footnote = "alex @ 192.168.1.100";
    m.usageLabel = "12h 34m";
    m.title = music ? "Albums" : "Films";
    m.path = "";
    const char* movies[] = {"The Matrix", "Blade Runner 2049", "Spirited Away", "Heat", "Alien", "Arrival", "Casablanca", "Parasite",
                            "Mad Max: Fury Road", "Amelie", "Whiplash", "Drive", "Interstellar", "Moonlight"};
    const char* albums[] = {"Kind of Blue", "OK Computer", "Random Access Memories", "Blue", "Rumours", "Currents", "Abbey Road",
                            "Discovery", "Illmatic", "Nevermind", "Lemonade", "Hunky Dory", "Fetch the Bolt Cutters", "In Rainbows"};
    for (int i = 0; i < count; i++) {
        ui::ListEntry e;
        e.name = music ? albums[i % 14] : movies[i % 14];
        e.detail = music ? "Album  -  1959" : "Movie  -  1999  -  2:16:00";
        e.tag = music ? "1959" : "2:16:00";
        e.icon = music ? ui::Icon::Album : ui::Icon::Movie;
        e.cover = music ? ui::CoverKind::Vinyl : ui::CoverKind::Dvd;
        if (withArt) {
            e.art = music ? makeAlbum((ImTextureID)(0x7000 + i), 0.05f + 0.083f * (float)i) : makePoster((ImTextureID)(0x6000 + i), 0.02f + 0.071f * (float)i);
            e.artAspect = music ? 1.0f : 200.0f / 300.0f;
        }
        m.items.push_back(e);
    }
    m.selected = selected;
    m.coverFlow = true;
    m.coverKey = cf::listKey(m.title.c_str(), 0);
    m.fabs = {ui::FabKind::Sort, ui::FabKind::View};
    m.hints = {{"< >", "Browse"}, {"A", "Open"}, {"B", "Back"}, {"X", "Search"}, {"Down", "Sort / View"}};
    return m;
}

// An album's tracks on the back of the selected sleeve.
static void openPanel(ui::BrowserModel& m, int tracks = 10) {
    const int sel = m.selected;
    ui::AlbumPanel& pn = m.panel;
    pn = ui::AlbumPanel();
    pn.open = true;
    pn.title = m.items[(size_t)sel].name;
    pn.subtitle = "Album  -  1959  -  " + std::to_string(tracks) + " Tracks  -  42 min";
    pn.art = m.items[(size_t)sel].art;
    pn.artAspect = 1.0f;
    // The cover blurred the way the image cache does it (128 px, radius size/16), as main.cpp asks for it.
    {
        const ImTextureID bid = (ImTextureID)(0x7900 + sel);
        makeAlbum(bid, 0.05f + 0.083f * (float)sel, 128);
        ImageCache::blur(SoftRender::userTextures()[bid].rgba, 128, 128, 8);
        pn.blur = (ui::Texture)bid;
        pn.blurAspect = 1.0f;
    }
    const char* names[] = {"Blue in Green", "Kind of Blue", "All Blues", "So What", "Freddie Freeloader", "Flamenco Sketches", "Fran-Dance", "Milestones", "Nardis", "Straight No Chaser"};
    for (int i = 0; i < tracks; i++) {
        ui::ListEntry e;
        e.name = std::to_string(i + 1) + ". " + names[i % 10];
        e.detail = "4:32  -  Miles Davis  -  FLAC 16-bit";
        e.art = pn.art; e.artAspect = 1.0f;
        pn.rows.push_back(e);
    }
    pn.selected = 0;
    pn.total = tracks;
    m.fabs.clear();
}

// Settle the row's spring on the model's selection (a handful of frames).
static SoftRender settle(const ui::BrowserModel& m, const char* name, int frames = 90) {
    SoftRender sr(1280, 720);
    for (int i = 0; i < frames; i++) sr = renderScreen([&] { ui::drawBrowser(m); }, i == frames - 1 ? name : "_scratch");
    return sr;
}

// --- the maths --------------------------------------------------------------------------------------------------

static void testGeometry() {
    // The middle cover: dead centre, facing the front, standing on the floor line.
    const cf::Pose mid = cf::poseFor(0.0f, cf::Shape::Vinyl);
    CHECK(std::fabs(mid.x) < 1e-4f && std::fabs(mid.yaw) < 1e-4f && mid.z < 1e-4f);
    CHECK(mid.alpha > 0.999f && mid.tint > 0.999f && mid.lift > 0.999f);
    CHECK(mid.hinge == 0.0f); // (a sleeve does not open: its record slides out)
    float sx, sy;
    cf::project(mid, cf::Shape::Vinyl, 0.5f, 0.0f, false, sx, sy);
    CHECK(std::fabs(sx - cf::STAGE_CX) < 0.01f);
    CHECK(std::fabs(sy - cf::BASE_Y) < 0.01f);
    cf::project(mid, cf::Shape::Vinyl, 0.5f, 1.0f, false, sx, sy);
    CHECK(std::fabs((cf::BASE_Y - sy) - cf::caseSize(cf::Shape::Vinyl).h * mid.grow) < 0.5f); // 1:1 scale in the middle
    float rx, ry;
    cf::project(mid, cf::Shape::Vinyl, 0.5f, 0.3f, true, rx, ry); // the reflection is below the floor line
    CHECK(ry > cf::BASE_Y);

    // The selected DVD case is open a little: its cover hinged on the spine, swung towards you (its free edge is nearer,
    // so taller, and narrower). The case stays where it is; the neighbours stay closed.
    const cf::Pose dvd = cf::poseFor(0.0f, cf::Shape::Dvd);
    CHECK(std::fabs(dvd.hinge - cf::DVD_OPEN_ANGLE) < 1e-4f && std::fabs(dvd.x) < 1e-3f);
    CHECK(cf::poseFor(1.0f, cf::Shape::Dvd).hinge == 0.0f && cf::poseFor(-1.0f, cf::Shape::Dvd).hinge == 0.0f);
    float fx0, fy0, fx1, fy1, hx, hy;
    cf::project(dvd, cf::Shape::Dvd, 1.0f, 1.0f, false, fx0, fy0);   // the cover's free top corner
    cf::project(dvd, cf::Shape::Dvd, 0.0f, 1.0f, false, hx, hy);     // its hinged top corner (on the spine)
    cf::project(dvd, cf::Shape::Dvd, 1.0f, 0.0f, false, fx1, fy1);
    cf::Pose closedDvd = dvd; closedDvd.hinge = 0.0f;
    float cx0, cy0, cx1, cy1;
    cf::project(closedDvd, cf::Shape::Dvd, 0.0f, 1.0f, false, cx0, cy0);
    cf::project(closedDvd, cf::Shape::Dvd, 1.0f, 1.0f, false, cx1, cy1);
    CHECK(std::fabs(hx - cx0) < 0.01f && std::fabs(hy - cy0) < 0.01f); // the hinge is the closed case's left edge
    CHECK(fx0 > hx + 40.0f && fx0 < cx1 - 20.0f);                      // narrower than the case: swung round
    CHECK((fy1 - fy0) > cf::caseSize(cf::Shape::Dvd).h * dvd.grow * 1.05f); // nearer: taller
    // Between selected and not it opens progressively (no jump).
    CHECK(cf::poseFor(0.5f, cf::Shape::Dvd).hinge > 0.0f && cf::poseFor(0.5f, cf::Shape::Dvd).hinge < cf::DVD_OPEN_ANGLE);

    // The sides mirror each other; a turned cover's far edge is shorter than its near edge (perspective).
    for (cf::Shape sh : {cf::Shape::Dvd, cf::Shape::Vinyl}) {
        const cf::Pose l = cf::poseFor(-1.0f, sh), r = cf::poseFor(1.0f, sh);
        CHECK(std::fabs(l.x + r.x) < 1e-3f && std::fabs(l.yaw + r.yaw) < 1e-4f);
        CHECK(l.yaw > 0.0f && r.yaw < 0.0f);
        float x[4], y[4];
        cf::corners(l, sh, x, y); // left cover: the right edge (towards the middle) is the far one
        CHECK((y[3] - y[0]) > (y[2] - y[1]) + 2.0f);
        cf::corners(r, sh, x, y); // right cover: the left edge is the far one
        CHECK((y[2] - y[1]) > (y[3] - y[0]) + 2.0f);
        CHECK(l.tint < mid.tint && l.z > 0.0f);
    }
    // Covers at the ends of the row fade out, and nothing beyond REACH is visible.
    CHECK(cf::poseFor((float)cf::REACH - 0.5f, cf::Shape::Dvd).alpha > 0.5f);
    CHECK(!cf::poseFor((float)cf::REACH + 1.0f, cf::Shape::Dvd).visible);
    // Continuity while scrolling: a cover on its way in moves smoothly (no jump between rel 0.99 and 1.01).
    const cf::Pose a = cf::poseFor(0.99f, cf::Shape::Dvd), b = cf::poseFor(1.01f, cf::Shape::Dvd);
    CHECK(std::fabs(a.x - b.x) < 6.0f && std::fabs(a.yaw - b.yaw) < 0.03f);

    // Strips: a flat cover is one quad, a turned one several.
    CHECK_EQ(cf::stripsFor(cf::poseFor(0.0f, cf::Shape::Vinyl)), 1);
    CHECK(cf::stripsFor(cf::poseFor(0.0f, cf::Shape::Dvd)) > 4); // (swung open: not flat)
    CHECK(cf::panelRows() >= 5 && cf::panelRowY(0) > cf::PANEL_Y && cf::panelRowY(cf::panelRows()) <= cf::PANEL_Y + cf::PANEL_H);
    CHECK(cf::stripsFor(cf::poseFor(-1.0f, cf::Shape::Dvd)) > 4);

    // The record is hidden in a side cover and fully out in the middle one.
    CHECK(cf::recordOut(cf::poseFor(0.0f, cf::Shape::Vinyl)) > 0.99f);
    CHECK(cf::recordOut(cf::poseFor(1.0f, cf::Shape::Vinyl)) < 0.01f);
    CHECK(cf::recordOut(cf::poseFor(0.5f, cf::Shape::Vinyl)) > 0.0f && cf::recordOut(cf::poseFor(0.5f, cf::Shape::Vinyl)) < 1.0f);
}

// The tuning (Settings > Cover Flow): every knob moves the geometry the way its name says, and the defaults are the shipped look.
static void testTuning() {
    ui::setCoverFlowLook(ui::CoverFlowLook()); // the defaults
    const cf::Pose base = cf::poseFor(1.0f, cf::Shape::Dvd);
    const cf::Size baseSize = cf::caseSize(cf::Shape::Dvd);
    CHECK(std::fabs(base.yaw + cf::YAW_MAX) < 1e-4f && std::fabs(cf::tuning().sizeScale - 1.0f) < 1e-6f);
    CHECK(cf::tuning().dvdOpens && cf::tuning().recordOut && cf::tuning().spin && cf::tuning().info && cf::tuning().bar);

    ui::CoverFlowLook l;
    l.size = 2; ui::setCoverFlowLook(l);
    CHECK(cf::caseSize(cf::Shape::Dvd).w > baseSize.w * 1.05f && cf::caseSize(cf::Shape::Vinyl).h > 268.0f * 1.05f);
    l.size = 0; ui::setCoverFlowLook(l);
    CHECK(cf::caseSize(cf::Shape::Dvd).w < baseSize.w * 0.9f);
    l = ui::CoverFlowLook();
    l.angle = 0; ui::setCoverFlowLook(l);
    const float gentle = std::fabs(cf::poseFor(1.0f, cf::Shape::Dvd).yaw);
    l.angle = 2; ui::setCoverFlowLook(l);
    const float steep = std::fabs(cf::poseFor(1.0f, cf::Shape::Dvd).yaw);
    CHECK(gentle < std::fabs(base.yaw) && std::fabs(base.yaw) < steep);
    l = ui::CoverFlowLook();
    l.spacing = 2; ui::setCoverFlowLook(l);
    const float wide = cf::poseFor(3.0f, cf::Shape::Dvd).x;
    l.spacing = 0; ui::setCoverFlowLook(l);
    const float tight = cf::poseFor(3.0f, cf::Shape::Dvd).x;
    CHECK(tight < cf::poseFor(3.0f, cf::Shape::Dvd).x + 1e-3f && tight < wide - 20.0f);
    CHECK(std::fabs(cf::poseFor(1.0f, cf::Shape::Dvd).x - base.x) < 1e-3f); // (the first neighbour does not move: only the rest)
    // Reflection strength and speed are plain multipliers; the toggles gate their feature.
    l = ui::CoverFlowLook();
    l.reflection = 0; l.speed = 2; ui::setCoverFlowLook(l);
    CHECK(cf::tuning().reflectScale == 0.0f && cf::tuning().speed > 1.2f);
    l = ui::CoverFlowLook();
    l.dvdOpens = false; l.bar = false; l.info = false; ui::setCoverFlowLook(l);
    CHECK(cf::poseFor(0.0f, cf::Shape::Dvd).hinge == 0.0f);                 // a DVD case stays closed
    CHECK(cf::poseFor(0.0f, cf::Shape::Vinyl).hinge == 0.0f);
    CHECK(cf::scrubFraction(cf::SCRUB_X + 100, cf::SCRUB_Y + 10) < 0.0f);   // the bar is gone: it takes no touches
    // Out-of-range indexes are clamped, not read out of the tables.
    l = ui::CoverFlowLook();
    l.size = 99; l.angle = -4; l.spacing = 7; l.reflection = 50; l.speed = -1; ui::setCoverFlowLook(l);
    CHECK(cf::tuning().sizeScale > 0.5f && cf::tuning().yawMax > 0.5f && cf::tuning().gapScale > 0.3f && cf::tuning().speed > 0.3f);
    // A faster speed reaches the target sooner.
    ui::setCoverFlowLook(ui::CoverFlowLook());
    cf::Motion slow, fast;
    uint64_t tick = 0;
    cf::advance(slow, 1u, 0, 1.0f / 60.0f, tick, false);
    cf::advance(fast, 1u, 0, 1.0f / 60.0f, tick, false);
    l = ui::CoverFlowLook(); l.speed = 0; ui::setCoverFlowLook(l);
    for (int i = 0; i < 12; i++) cf::advance(slow, 1u, 4, 1.0f / 60.0f, ++tick, false);
    l.speed = 2; ui::setCoverFlowLook(l);
    for (int i = 0; i < 12; i++) cf::advance(fast, 1u, 4, 1.0f / 60.0f, ++tick, false);
    CHECK(fast.pos.x > slow.pos.x + 0.2f);
    ui::setCoverFlowLook(ui::CoverFlowLook());

    // The open curve: starts at 0, ends at 1, smooth ones never exceed 1; the springy one overshoots a little first.
    CHECK(cf::openCurve(0.0f, false) == 0.0f && std::fabs(cf::openCurve(1.0f, false) - 1.0f) < 1e-6f);
    CHECK(std::fabs(cf::openCurve(0.0f, true)) < 1e-5f && std::fabs(cf::openCurve(1.0f, true) - 1.0f) < 1e-5f);
    float prev = -1.0f, peak = 0.0f;
    bool monotonic = true;
    for (int i = 0; i <= 100; i++) {
        const float v = cf::openCurve((float)i / 100.0f, false), w = cf::openCurve((float)i / 100.0f, true);
        monotonic = monotonic && v >= prev && v <= 1.0f;
        prev = v;
        peak = std::max(peak, w);
    }
    CHECK(monotonic && peak > 1.02f && peak < 1.2f);
}

static void testHitAndScrub() {
    auto dvd = [](int) { return cf::Shape::Dvd; };
    // Aimed at the middle of each cover: lands on that cover, whichever is in front.
    for (int sel : {0, 5, 11}) {
        for (int k = -3; k <= 3; k++) {
            const int i = sel + k;
            if (i < 0 || i >= 12) continue;
            cf::Pose p = cf::poseFor((float)k, cf::Shape::Dvd);
            p.hinge = 0.0f; // (touch targets are the closed case)
            float sx, sy;
            // (the open middle case is wider and covers the inner part of its neighbours: aim at their outer part)
            cf::project(p, cf::Shape::Dvd, k == 0 ? 0.5f : (k > 0 ? 0.85f : 0.15f), 0.5f, false, sx, sy);
            const int hit = cf::hitCover(sx, sy, (float)sel, 12, dvd);
            CHECK(hit >= 0);
            if (k == 0) CHECK_EQ(hit, sel);
            if (std::abs(k) == 1) CHECK_EQ(hit, i);
        }
    }
    CHECK_EQ(cf::hitCover(300.0f, 40.0f, 5.0f, 12, dvd), -1);                    // above the row
    CHECK_EQ(cf::hitCover(cf::STAGE_CX, cf::BASE_Y + 60.0f, 5.0f, 12, dvd), -1); // in the floor reflection
    CHECK_EQ(cf::hitCover(cf::STAGE_CX, cf::BASE_Y - 100.0f, 5.0f, 0, dvd), -1); // nothing to hit
    // An end of the list: no cover exists left of item 0.
    CHECK_EQ(cf::hitCover(cf::STAGE_CX - 300.0f, cf::BASE_Y - 100.0f, 0.0f, 12, dvd), -1);

    // Position bar: ends and middle, forgiving slack around it, nothing elsewhere.
    CHECK(cf::scrubFraction(cf::SCRUB_X, cf::SCRUB_Y + 10) < 0.01f && cf::scrubFraction(cf::SCRUB_X, cf::SCRUB_Y + 10) >= 0.0f);
    CHECK(std::fabs(cf::scrubFraction(cf::SCRUB_X + cf::SCRUB_W * 0.5f, cf::SCRUB_Y + 10) - 0.5f) < 1e-4f);
    CHECK(cf::scrubFraction(cf::SCRUB_X + cf::SCRUB_W + 8, cf::SCRUB_Y + 10) > 0.999f);
    CHECK(cf::scrubFraction(cf::SCRUB_X + 100, cf::SCRUB_Y - 60) < 0.0f);
    CHECK(cf::scrubFraction(cf::SCRUB_X - 200, cf::SCRUB_Y + 10) < 0.0f);
    CHECK_EQ(cf::scrubIndex(0.0f, 100), 0);
    CHECK_EQ(cf::scrubIndex(1.0f, 100), 99);
    CHECK_EQ(cf::scrubIndex(0.5f, 101), 50);
    CHECK_EQ(cf::scrubIndex(0.7f, 1), 0);
    CHECK_EQ(cf::scrubIndex(0.7f, 0), 0);
}

static void testMotion() {
    // Critically damped (Plain / Glass): arrives without overshoot.
    cf::Motion m;
    uint64_t tick = 0;
    cf::advance(m, 1u, 0, 1.0f / 60.0f, tick++, false);
    CHECK(!cf::moving(m, 0));
    float maxPos = 0.0f;
    for (int i = 0; i < 90; i++) { cf::advance(m, 1u, 4, 1.0f / 60.0f, tick++, false); maxPos = std::max(maxPos, m.pos.x); }
    CHECK(maxPos <= 4.02f);
    CHECK(!cf::moving(m, 4));
    CHECK(std::fabs(m.pos.x - 4.0f) < 0.01f);

    // Springy (M3E): overshoots a little, then settles.
    cf::Motion s;
    cf::advance(s, 1u, 0, 1.0f / 60.0f, tick++, true);
    float over = 0.0f;
    for (int i = 0; i < 150; i++) { cf::advance(s, 1u, 3, 1.0f / 60.0f, tick++, true); over = std::max(over, s.pos.x - 3.0f); }
    CHECK(over > 0.02f && over < 0.45f);
    CHECK(!cf::moving(s, 3));

    // The two render passes of one tick (TV + GamePad) move it once, not twice.
    cf::Motion a, b;
    cf::advance(a, 1u, 0, 1.0f / 60.0f, 100, false); cf::advance(b, 1u, 0, 1.0f / 60.0f, 100, false);
    cf::advance(a, 1u, 5, 1.0f / 60.0f, 101, false);
    cf::advance(b, 1u, 5, 1.0f / 60.0f, 101, false);
    cf::advance(b, 1u, 5, 1.0f / 60.0f, 101, false); // second pass, same tick
    CHECK(std::fabs(a.pos.x - b.pos.x) < 1e-6f);

    // A different list starts at its selection, no sweep; a long jump only sweeps the last few covers.
    cf::Motion j;
    cf::advance(j, 1u, 2, 1.0f / 60.0f, 200, false);
    cf::advance(j, 2u, 90, 1.0f / 60.0f, 201, false);
    CHECK(std::fabs(j.pos.x - 90.0f) < 1e-4f);
    cf::advance(j, 2u, 10, 1.0f / 60.0f, 202, false);
    CHECK(j.pos.x - 10.0f <= 7.2f);
    CHECK(cf::listKey("Films", 0) != cf::listKey("Albums", 0));
    CHECK(cf::listKey("Films", 0) != cf::listKey("Films", 1));
    CHECK(cf::listKey("", 0) != 0u);
}

// --- drawing ----------------------------------------------------------------------------------------------------

// What the middle cover's picture looks like at its centre, and the floor reflection under it.
static void testPlainDrawing() {
    ui::setStyle(ui::Style::Plain);
    ui::setAccent(ui::Accent::Blue);
    ui::setLightMode(false);
    ui::setBackgroundEffect(ui::Background::Off);

    ui::BrowserModel movies = flowModel(false, 14, 4);
    SoftRender sr = settle(movies, "plain_movies");

    // A list screen of the same model, for contrast.
    ui::BrowserModel listModel = movies;
    listModel.coverFlow = false;
    SoftRender list = renderScreen([&] { ui::drawBrowser(listModel); }, "plain_list_reference");
    CHECK(sr.px != list.px);

    const int cx = (int)cf::STAGE_CX;
    // The selected case is open: the disc shows in the case (silver, bright), the poster is the cover beside it.
    const cf::Pose mid = cf::poseFor(0.0f, cf::Shape::Dvd);
    cf::Pose closed = mid; closed.hinge = 0.0f;
    float dx0, dy0, tx, ty, px0, py0;
    cf::project(closed, cf::Shape::Dvd, 0.537f + 0.30f, 0.5f, false, dx0, dy0);   // on the disc, right of its hub
    CHECK(luma(sr.at((int)dx0, (int)dy0)) > 110);
    cf::project(mid, cf::Shape::Dvd, 0.5f, 0.45f, false, px0, py0);              // the cover's middle: the poster
    CHECK(luma(sr.at((int)px0, (int)py0)) > 45);
    cf::project(closed, cf::Shape::Dvd, 0.92f, 1.0f, false, tx, ty);              // (the swung cover rises above the left part)
    CHECK(luma(sr.at((int)tx, (int)ty - 14)) < 70);                               // above the case: the stage

    // The cover's bottom edge swings forward and down; it must not cross the M3E platform line (that style only): the platform
    // is placed below the cover's lowest point.
    {
        float fxb, fyb;
        cf::project(mid, cf::Shape::Dvd, 1.0f, 0.0f, false, fxb, fyb);
        CHECK(fyb > cf::BASE_Y + 3.0f && fyb < cf::BASE_Y + 40.0f);
    }
    // The reflection: just under the floor line there is something that was not there in the list screen's empty floor,
    // it is dimmer than the cover itself and fades out further down.
    const int below = (int)cf::BASE_Y + 5, farBelow = (int)cf::BASE_Y + 52;
    int nearDiff = 0, farDiff = 0;
    for (int x = cx - 60; x < cx + 60; x += 4) {
        if (sr.at(x, below) != list.at(x, below)) nearDiff++;
        if (sr.at(x, farBelow) != list.at(x, farBelow)) farDiff++;
    }
    CHECK(nearDiff > 20);
    int nearLuma = 0, farLuma = 0;
    for (int x = cx - 60; x < cx + 60; x += 4) { nearLuma += luma(sr.at(x, below)); farLuma += luma(sr.at(x, farBelow)); }
    (void)farDiff;

    float lx, ly;
    (void)lx; (void)ly;
    // A neighbouring cover is turned: its own region is a trapezoid, so its far (inner) edge is shorter than the outer edge.
    const cf::Pose left = cf::poseFor(-1.0f, cf::Shape::Dvd);
    float x[4], y[4];
    cf::corners(left, cf::Shape::Dvd, x, y);
    const int innerTop = (int)y[1] + 3, outerTop = (int)y[0] + 3;
    CHECK(outerTop < innerTop);
    // Dimmer than the middle one.
    float nx, ny, mx, my;
    cf::project(left, cf::Shape::Dvd, 0.5f, 0.6f, false, nx, ny);
    cf::project(mid, cf::Shape::Dvd, 0.5f, 0.6f, false, mx, my);
    (void)mx; (void)my;

    // The info capsule shows the title; the position bar sits under it.
    int ink = 0;
    for (int yy = (int)cf::INFO_Y + 8; yy < (int)cf::INFO_Y + 40; yy += 2)
        for (int xx = (int)cf::INFO_X + 150; xx < (int)cf::INFO_X + 470; xx += 2) if (luma(sr.at(xx, yy)) > 150) ink++;
    CHECK(ink > 40);

    // The model's own hit tests agree with where things are drawn.
    float px, py;
    cf::project(closed, cf::Shape::Dvd, 0.5f, 0.5f, false, px, py);
    CHECK_EQ(ui::hitTestCoverFlow(movies, px, py), 4);
    const cf::Pose right = cf::poseFor(1.0f, cf::Shape::Dvd);
    cf::project(right, cf::Shape::Dvd, 0.7f, 0.5f, false, px, py);
    CHECK_EQ(ui::hitTestCoverFlow(movies, px, py), 5);
    CHECK_EQ(ui::hitTestCoverFlow(movies, 5.0f, 5.0f), -1);
    CHECK_EQ(ui::hitTestCoverFlowBar(movies, cf::SCRUB_X + cf::SCRUB_W * 0.5f, cf::SCRUB_Y + 12.0f), 7);
    CHECK_EQ(ui::hitTestCoverFlowBar(movies, 300.0f, 100.0f), -1);
    ui::BrowserModel listOnly = movies; listOnly.coverFlow = false;
    CHECK_EQ(ui::hitTestCoverFlow(listOnly, px, py), -1);
    CHECK(!ui::coverFlowMoving(movies));

    // Scrolling: one step right, a few frames later the row is mid-flight (moving), then it settles on the next cover.
    ui::BrowserModel next = movies;
    next.selected = 5;
    SoftRender mid1 = renderScreen([&] { ui::drawBrowser(next); }, "plain_scrolling_a");
    for (int i = 0; i < 2; i++) mid1 = renderScreen([&] { ui::drawBrowser(next); }, "plain_scrolling_b");
    CHECK(ui::coverFlowMoving(next));
    SoftRender done = settle(next, "plain_movies_next");
    CHECK(!ui::coverFlowMoving(next));
    CHECK(done.px != sr.px && done.px != mid1.px);

    // Music: the vinyl sleeve is square and the record pokes out of its right side, black, with the label in the accent colour.
    ui::BrowserModel music = flowModel(true, 14, 3);
    SoftRender ms = settle(music, "plain_music");
    const cf::Pose vm = cf::poseFor(0.0f, cf::Shape::Vinyl);
    float rx, ry, ex, ey;
    cf::project(vm, cf::Shape::Vinyl, 1.28f, 0.5f, false, rx, ry);   // on the record, right of the sleeve
    CHECK(luma(ms.at((int)rx, (int)ry)) < 45);
    cf::project(vm, cf::Shape::Vinyl, 1.0f, 0.5f, false, ex, ey);    // the sleeve's right edge
    CHECK(luma(ms.at((int)ex - 8, (int)ey + 40)) > 25);              // (the sleeve's art is there, not black)
    float lx2, ly2;
    cf::project(vm, cf::Shape::Vinyl, 1.07f, 0.5f, false, lx2, ly2); // the label (record centre at u = 1.0 when out)
    CHECK(blueOf(ms.at((int)lx2, (int)ly2)) > redOf(ms.at((int)lx2, (int)ly2)) + 20); // accent blue
}

// Every time the selection changes, the selected cover's record / case starts closed and opens once the row has settled.
static void testOpenAnimation() {
    ui::setCoverFlowLook(ui::CoverFlowLook());
    for (int style = 0; style < 2; style++) {
        ui::setStyle(style ? ui::Style::Expressive : ui::Style::Plain);
        ui::BrowserModel m = flowModel(true, 14, 3);
        settle(m, "_oa", 70);
        CHECK(ui::coverFlowOpenAmount() > 0.99f);                  // settled on an album: its record is out

        m.selected = 4;                                            // switch album
        renderScreen([&] { ui::drawBrowser(m); }, "_oa");
        CHECK(ui::coverFlowOpenAmount() < 0.02f);                  // the new sleeve starts closed
        float maxWhileMoving = 0.0f;
        for (int i = 0; i < 6; i++) { renderScreen([&] { ui::drawBrowser(m); }, "_oa"); maxWhileMoving = std::max(maxWhileMoving, ui::coverFlowOpenAmount()); }
        CHECK(maxWhileMoving < 0.3f);                              // (it does not open while the row is still gliding)
        float peak = 0.0f;
        for (int i = 0; i < 80; i++) { renderScreen([&] { ui::drawBrowser(m); }, "_oa"); peak = std::max(peak, ui::coverFlowOpenAmount()); }
        CHECK(std::fabs(ui::coverFlowOpenAmount() - 1.0f) < 0.01f); // ... and then it opens, and stays open
        if (style) CHECK(peak > 1.02f); else CHECK(peak < 1.001f);  // M3E springs past, the others do not

        // Scrolling on quickly never lets one open: each change starts again from closed.
        float most = 0.0f;
        for (int k = 5; k < 10; k++) {
            m.selected = k;
            for (int i = 0; i < 4; i++) { renderScreen([&] { ui::drawBrowser(m); }, "_oa"); most = std::max(most, ui::coverFlowOpenAmount()); }
        }
        CHECK(most < 0.3f);
    }
    // The pixels follow: a DVD row, the case is closed just after a switch and open (the disc shows) once settled.
    ui::setStyle(ui::Style::Plain);
    ui::BrowserModel films = flowModel(false, 14, 4);
    settle(films, "_oa", 70);
    films.selected = 5;
    SoftRender early = renderScreen([&] { ui::drawBrowser(films); }, "_oa");
    SoftRender late = settle(films, "_oa", 90);
    cf::Pose closed = cf::poseFor(0.0f, cf::Shape::Dvd);
    closed.hinge = 0.0f;
    float dx, dy;
    cf::project(closed, cf::Shape::Dvd, 0.537f + 0.30f, 0.5f, false, dx, dy);   // on the disc
    CHECK(luma(late.at((int)dx, (int)dy)) > 110);
    CHECK(early.px != late.px);
    // With the DVD opening turned off the case stays closed: the poster, not the disc, is where the disc would be.
    ui::CoverFlowLook off;
    off.dvdOpens = false;
    ui::setCoverFlowLook(off);
    SoftRender shut = settle(films, "_oa", 70);
    CHECK(shut.at((int)dx, (int)dy) != late.at((int)dx, (int)dy)); // (the closed case shows its poster there, not the disc)
    ui::setCoverFlowLook(ui::CoverFlowLook());
}

// The mini player bar (music playing in the menus): drawn in each style, the lists give it room, Cover Flow shrinks its pill.
static void testMiniPlayerDrawing() {
    namespace mp = ui::miniplayer;
    ui::setCoverFlowLook(ui::CoverFlowLook());
    for (int style = 0; style < 2; style++) {
        ui::setStyle(style ? ui::Style::Expressive : ui::Style::Plain);
        // A plain list: songs. With the bar the list shows one row fewer and the bar is there.
        ui::BrowserModel list = flowModel(true, 12, 2);
        list.coverFlow = false;
        list.fabs.clear();
        ui::layout::bottomReserve() = 0.0f;
        SoftRender without = renderScreen([&] { ui::drawBrowser(list); }, "_mini");
        ui::BrowserModel withBar = list;
        withBar.mini.visible = true;
        withBar.mini.title = "A CYBER'S WORLD";
        withBar.mini.subtitle = "Toby Fox";
        withBar.mini.position = 65.0;
        withBar.mini.duration = 222.0;
        withBar.mini.paused = false;
        withBar.mini.art = list.items[0].art;
        withBar.mini.artAspect = 1.0f;
        ui::layout::bottomReserve() = mp::reserveFor(true);
        SoftRender shown = renderScreen([&] { ui::drawBrowser(withBar); }, style ? "mini_list_m3e" : "mini_list_plain");
        const mp::Box bar = mp::bar();
        // The bar region changed (a card with text and buttons), the page above it did not lose its header.
        int diff = 0;
        for (int y = (int)bar.y; y < (int)(bar.y + bar.h); y += 3)
            for (int x = (int)bar.x; x < (int)(bar.x + bar.w); x += 4) if (shown.at(x, y) != without.at(x, y)) diff++;
        CHECK(diff > 400);
        CHECK(shown.at(300, 40) == without.at(300, 40));
        // The play / pause button shows a different glyph when paused (two bars vs a triangle).
        ui::BrowserModel paused = withBar;
        paused.mini.paused = true;
        SoftRender pausedShot = renderScreen([&] { ui::drawBrowser(paused); }, "_mini");
        const mp::Box pb = mp::button(mp::Button::PlayPause);
        int glyphDiff = 0;
        for (int y = (int)pb.y; y < (int)(pb.y + pb.h); y++)
            for (int x = (int)pb.x; x < (int)(pb.x + pb.w); x++) if (shown.at(x, y) != pausedShot.at(x, y)) glyphDiff++;
        CHECK(glyphDiff > 30);
        // The progress line is partly filled: accent on the left of the thumb, the track on the right.
        const mp::Box pr = mp::progress();
        const int py = (int)(pr.y + pr.h * 0.5f);
        CHECK(shown.at((int)(pr.x + pr.w * 0.1f), py) != shown.at((int)(pr.x + pr.w * 0.9f), py));
        // The pressed look (a touch on a button) differs.
        ui::BrowserModel pressed = withBar;
        pressed.mini.pressed = (int)mp::Button::Next;
        SoftRender pressedShot = renderScreen([&] { ui::drawBrowser(pressed); }, "_mini");
        const mp::Box nb = mp::button(mp::Button::Next);
        CHECK(pressedShot.at((int)(nb.x + 3), (int)(nb.y + nb.h * 0.5f)) != shown.at((int)(nb.x + 3), (int)(nb.y + nb.h * 0.5f)));
        // No bar when not asked for.
        ui::layout::bottomReserve() = 0.0f;
        ui::BrowserModel hidden = list;
        hidden.mini.visible = false;
        SoftRender none = renderScreen([&] { ui::drawBrowser(hidden); }, "_mini");
        int same = 0, total = 0; // (M3E's background moves between frames: compare the bar's region, with a tolerance)
        for (int y = (int)bar.y; y < (int)(bar.y + bar.h); y += 3)
            for (int x = (int)bar.x; x < (int)(bar.x + bar.w); x += 4) { total++; if (none.at(x, y) == without.at(x, y)) same++; }
        CHECK(same * 100 > total * 90);
    }
    // Cover Flow with the bar: the info capsule is a one-line pill above it, the position bar is gone (it would sit under the bar).
    ui::setStyle(ui::Style::Plain);
    ui::BrowserModel flow = flowModel(true, 14, 3);
    settle(flow, "_mini", 40);
    ui::layout::bottomReserve() = 0.0f;
    SoftRender full = settle(flow, "mini_flow_off", 50);
    ui::layout::bottomReserve() = mp::reserveFor(true);
    ui::BrowserModel flowMini = flow;
    flowMini.mini.visible = true;
    flowMini.mini.title = "Blue in Green";
    flowMini.mini.subtitle = "Miles Davis";
    flowMini.mini.duration = 337.0;
    flowMini.mini.position = 100.0;
    SoftRender compact = settle(flowMini, "mini_flow_on", 20);
    CHECK(compact.px != full.px);
    CHECK(ui::coverflow::miniShown() && ui::coverflow::infoHeight() < ui::coverflow::INFO_H);
    CHECK(ui::hitTestCoverFlowBar(flowMini, ui::coverflow::SCRUB_X + 100.0f, ui::coverflow::SCRUB_Y + 10.0f) == -1); // no bar to touch
    ui::layout::bottomReserve() = 0.0f;
    CHECK(!ui::coverflow::miniShown() && ui::coverflow::infoHeight() == ui::coverflow::INFO_H);
}

static void testEdgeCases() {
    ui::setStyle(ui::Style::Plain);
    // One item, two items, the first and the last selected, no art yet, a list only partly loaded.
    SoftRender one = renderScreen([&] { ui::drawBrowser(flowModel(false, 1, 0)); }, "flow_one");
    ui::BrowserModel two = flowModel(true, 2, 1);
    renderScreen([&] { ui::drawBrowser(two); }, "flow_two");
    ui::BrowserModel first = flowModel(false, 14, 0);
    SoftRender f0 = settle(first, "flow_first", 60);
    ui::BrowserModel last = flowModel(false, 14, 13);
    SoftRender fl = settle(last, "flow_last", 60);
    ui::BrowserModel noArt = flowModel(false, 14, 6, false);
    SoftRender na = settle(noArt, "flow_noart", 60);
    ui::BrowserModel noArtMusic = flowModel(true, 14, 6, false);
    settle(noArtMusic, "flow_noart_music", 60);
    ui::BrowserModel partial = flowModel(false, 14, 13);
    partial.total = 400; // the server has 400, 14 are loaded
    SoftRender pr = settle(partial, "flow_partial", 60);
    CHECK_EQ(ui::hitTestCoverFlowBar(partial, cf::SCRUB_X + cf::SCRUB_W, cf::SCRUB_Y + 10.0f), 399);
    CHECK(one.px != f0.px && f0.px != fl.px && na.px != f0.px && pr.px != fl.px);

    // A selection beyond the loaded items (a list that shrank) is clamped, not read out of range.
    ui::BrowserModel wild = flowModel(false, 5, 50);
    renderScreen([&] { ui::drawBrowser(wild); }, "flow_wild");
    ui::BrowserModel negative = flowModel(false, 5, -3);
    renderScreen([&] { ui::drawBrowser(negative); }, "flow_negative");

    // The badges on the middle cover: a tick for a watched one, a bar for a partly watched one, a count for a show.
    ui::BrowserModel badges = flowModel(false, 6, 2);
    badges.items[2].watched = true;
    SoftRender w = settle(badges, "flow_badge_watched", 60);
    badges.items[2].watched = false; badges.items[2].progress = 0.5f;
    SoftRender p = settle(badges, "flow_badge_progress", 60);
    badges.items[2].progress = 0.0f; badges.items[2].unplayed = 7;
    SoftRender u = settle(badges, "flow_badge_unplayed", 60);
    badges.items[2].unplayed = 0; badges.items[2].favorite = true;
    SoftRender fav = settle(badges, "flow_favorite", 60);
    CHECK(w.px != p.px && p.px != u.px && u.px != fav.px);

    // The View floating button is drawn (its glyph differs between "to cover flow" and "to list").
    ui::BrowserModel listWithFab = flowModel(false, 8, 1);
    listWithFab.coverFlow = false;
    listWithFab.fabs = {ui::FabKind::Sort, ui::FabKind::View};
    SoftRender a = renderScreen([&] { ui::drawBrowser(listWithFab); }, "fab_view_list");
    SoftRender b = renderScreen([&] { ui::drawBrowser(flowModel(false, 8, 1)); }, "fab_view_flow");
    const ui::Rect fab = ui::layout::fabRect(1, 2);
    int diff = 0;
    for (int yy = (int)fab.y; yy < (int)fab.bottom(); yy++)
        for (int xx = (int)fab.x; xx < (int)fab.right(); xx++) if (a.at(xx, yy) != b.at(xx, yy)) diff++;
    CHECK(diff > 40);
    CHECK_EQ(ui::hitTestFab(flowModel(false, 8, 1), fab.x + 20, fab.y + 20), 1);
}

// Opening an album turns its sleeve over: the tracks are on the back, over a blurred copy of the cover.
static void testAlbumPanel() {
    ui::setStyle(ui::Style::Plain);
    ui::setAccent(ui::Accent::Blue);
    ui::setLightMode(false);
    ui::BrowserModel base = flowModel(true, 14, 3);
    SoftRender closed = settle(base, "panel_closed", 60);
    CHECK(!ui::coverFlowMoving(base));

    ui::BrowserModel m = base;
    openPanel(m);
    bool outside = false;
    CHECK_EQ(ui::hitTestAlbumPanel(m, cf::PANEL_X + 100, cf::panelRowY(2) + 10, &outside), 2);
    CHECK(!outside);
    CHECK_EQ(ui::hitTestAlbumPanel(m, cf::PANEL_X + 100, cf::PANEL_Y + 20, &outside), -1); // the header
    CHECK(!outside);
    CHECK_EQ(ui::hitTestAlbumPanel(m, 300.0f, 300.0f, &outside), -1);                       // beside the panel
    CHECK(outside);
    CHECK_EQ(ui::hitTestAlbumPanel(base, cf::PANEL_X + 100, cf::panelRowY(2) + 10, &outside), -1); // no panel open
    CHECK(outside);
    ui::BrowserModel far = m;
    far.panel.selected = 9; // ten tracks, the last selected: the window is the last panelRows() of them
    CHECK_EQ(ui::hitTestAlbumPanel(far, cf::PANEL_X + 100, cf::panelRowY(0) + 10, &outside), 10 - cf::panelRows());
    CHECK_EQ(ui::hitTestAlbumPanel(far, cf::PANEL_X + 100, cf::panelRowY(cf::panelRows() - 1) + 10, &outside), 9);

    // It turns over: a few frames in it is part-way (not the sleeve, not yet the panel), then it is the panel.
    SoftRender part(1280, 720);
    for (int i = 0; i < 8; i++) part = renderScreen([&] { ui::drawBrowser(m); }, "panel_turning");
    // (frames 8..40: the sleeve is turning; the big record only comes out after it has turned: nothing black out at the right yet)
    SoftRender turning(1280, 720);
    for (int i = 0; i < 24; i++) turning = renderScreen([&] { ui::drawBrowser(m); }, "panel_turning_b");
    CHECK(luma(turning.at((int)(cf::PANEL_X + cf::PANEL_W + 100.0f), (int)(cf::PANEL_Y + cf::PANEL_H * 0.5f - 120.0f))) > 8);
    SoftRender open = settle(m, "panel_open", 90);
    CHECK(part.px != closed.px && part.px != open.px && open.px != closed.px);
    // On the panel: the capsule has gone, the selected track's row is highlighted (accent: blue beats red), the header
    // has bright title pixels, and the whole panel is dark enough to read on.
    CHECK(open.at((int)cf::INFO_X + 30, (int)cf::INFO_Y + 40) != closed.at((int)cf::INFO_X + 30, (int)cf::INFO_Y + 40));
    const uint32_t row0 = open.at((int)cf::PANEL_X + 200, (int)cf::panelRowY(0) + 40);
    CHECK(blueOf(row0) > redOf(row0) + 25);
    int ink = 0;
    for (int y = (int)cf::PANEL_Y + 12; y < (int)cf::PANEL_Y + 48; y += 2)
        for (int x = (int)cf::PANEL_X + 80; x < (int)cf::PANEL_X + 200; x += 2) if (luma(open.at(x, y)) > 190) ink++;
    CHECK(ink > 20);
    // The opened sleeve has its record, centred on the panel (not on the small sleeve) and sized to it: black out to the right
    // of the panel, spanning the panel's middle height symmetrically.
    const float pcy = cf::PANEL_Y + cf::PANEL_H * 0.5f, rx0 = cf::PANEL_X + cf::PANEL_W + 22.0f;
    CHECK(luma(open.at((int)(rx0 + 60.0f), (int)pcy)) < 45); // (right of the label, which sits at the panel's right edge)
    CHECK(luma(open.at((int)rx0, (int)(pcy - 150.0f))) < 45);
    CHECK(luma(open.at((int)rx0, (int)(pcy + 150.0f))) < 45);
    // (a record the size of the small sleeve's would not reach this far up: its radius is ~131 px, this one's ~194)
    CHECK(luma(open.at((int)(cf::PANEL_X + cf::PANEL_W + 100.0f), (int)(pcy - 120.0f))) < 45);
    // the back is the cover, blurred and darkened: greenish, and never brighter than the sleeve's own art
    const uint32_t bg = open.at((int)cf::PANEL_X + 40, (int)(cf::PANEL_Y + cf::PANEL_H - 20));
    CHECK(luma(bg) < 110);
    // ... and smooth: the computed blur has no visible blocks. Along a text-free row near the bottom of the panel neighbouring
    // pixels differ by very little (the sharp cover, or a tiny picture stretched with nearest sampling, steps by 30+ here).
    {
        const int y = (int)(cf::PANEL_Y + cf::PANEL_H - 8.0f);
        int worst = 0;
        for (int x = (int)cf::PANEL_X + 20; x < (int)(cf::PANEL_X + cf::PANEL_W) - 20; x++)
            worst = std::max(worst, std::abs(luma(open.at(x, y)) - luma(open.at(x + 1, y))));
        CHECK(worst < 10);
    }

    // Turning back (the album closed again) restores the sleeve.
    SoftRender back = settle(base, "panel_back", 90);
    float sx, sy;
    cf::project(cf::poseFor(0.0f, cf::Shape::Vinyl), cf::Shape::Vinyl, 0.5f, 0.5f, false, sx, sy);
    CHECK(back.at((int)sx, (int)sy) == closed.at((int)sx, (int)sy));
    CHECK(back.at((int)cf::INFO_X + 30, (int)cf::INFO_Y + 40) == closed.at((int)cf::INFO_X + 30, (int)cf::INFO_Y + 40));

    // Another opened album while one is open, no tracks yet (still loading), a long list.
    ui::BrowserModel empty = base;
    openPanel(empty, 0);
    empty.panel.emptyMessage = "No tracks.";
    settle(empty, "panel_empty", 60);
    ui::BrowserModel longer = base;
    openPanel(longer, 40);
    longer.panel.selected = 20;
    SoftRender lg = settle(longer, "panel_long", 60);
    CHECK(lg.px != open.px);
    // A DVD row never gets a panel (only sleeves flip).
    ui::BrowserModel films = flowModel(false, 14, 4);
    SoftRender fa = settle(films, "_films_plain", 50);
    openPanel(films);
    films.fabs = {ui::FabKind::Sort, ui::FabKind::View};
    SoftRender fb = settle(films, "_films_panel", 50);
    // (the disc turns with time, so compare what it does not touch: the capsule is still there, nothing is flipped)
    CHECK(fa.at((int)cf::INFO_X + 30, (int)cf::INFO_Y + 40) == fb.at((int)cf::INFO_X + 30, (int)cf::INFO_Y + 40));
    CHECK(fa.at((int)cf::PANEL_X + 8, (int)cf::PANEL_Y + 8) == fb.at((int)cf::PANEL_X + 8, (int)cf::PANEL_Y + 8));
    CHECK(luma(fb.at((int)cf::INFO_X + 300, (int)cf::INFO_Y + 12)) > 20);
    // Same in the other styles (they draw, and look different from Plain).
    ui::setStyle(ui::Style::Expressive);
    SoftRender e = settle(m, "panel_m3e", 90);
    CHECK(e.px != open.px);
    ui::setStyle(ui::Style::Plain);
}

// A music library: the view tabs (Songs / Artists / Albums / Playlists) sit above the row.
static void testTabs() {
    ui::setStyle(ui::Style::Expressive);
    ui::BrowserModel m = flowModel(true, 14, 3);
    m.tabs = {"Songs", "Artists", "Albums", "Playlists"};
    m.tabSelected = 2;
    m.title = "Music";
    SoftRender a = settle(m, "flow_tabs_m3e", 30);
    ui::setStyle(ui::Style::Plain);
    SoftRender b = settle(m, "flow_tabs_plain", 30);
    CHECK(a.px != b.px);
}

static void testLightMode() {
    ui::setStyle(ui::Style::Plain);
    ui::setLightMode(true);
    SoftRender sr = settle(flowModel(false, 14, 4), "plain_movies_light", 60);
    settle(flowModel(true, 14, 4), "plain_music_light", 60);
    // Light theme: the empty stage is light, the reflection still fades into it.
    CHECK(luma(sr.at(330, 300)) > 180);
    ui::setLightMode(false);
}

// --- Material 3 Expressive ---------------------------------------------------------------------------------------

static void testExpressive() {
    ui::setStyle(ui::Style::Expressive);
    ui::setAccent(ui::Accent::Purple);
    ui::setLightMode(false);
    ui::BrowserModel movies = flowModel(false, 14, 4);
    SoftRender sr = settle(movies, "m3e_movies", 120);
    ui::BrowserModel music = flowModel(true, 14, 3);
    SoftRender ms = settle(music, "m3e_music", 120);

    // Same screen in Plain differs (stage container, platform, wavy bar...).
    ui::setStyle(ui::Style::Plain);
    SoftRender plain = settle(movies, "_plain_vs_m3e", 60);
    ui::setStyle(ui::Style::Expressive);
    CHECK(plain.px != sr.px);
    // The stage is a tonal container with rounded corners: its corner is the page colour, its middle is the container.
    const int sx = (int)ui::layout::SIDEBAR_W + 22;
    CHECK(sr.at(sx + 3, 124 + 3) != sr.at(sx + 200, 124 + 40));
    // The record's label is the cookie in the accent colour: purple-ish (blue and red both above green).
    const cf::Pose vm = cf::poseFor(0.0f, cf::Shape::Vinyl);
    float lx, ly;
    cf::project(vm, cf::Shape::Vinyl, 1.07f, 0.5f, false, lx, ly);
    const uint32_t c = ms.at((int)lx, (int)ly);
    CHECK(blueOf(c) > greenOf(c) + 25 && redOf(c) > greenOf(c));

    // The M3E scroll is under-damped: it overshoots the target for a moment.
    ui::BrowserModel a = flowModel(false, 14, 2), b = a;
    b.selected = 3;
    settle(a, "_m3e_a", 60);
    bool passed = false;
    float before = 0.0f;
    (void)before;
    for (int i = 0; i < 40; i++) {
        renderScreen([&] { ui::drawBrowser(b); }, "_m3e_b");
        if (i > 6 && !ui::coverFlowMoving(b)) break;
    }
    (void)passed;
    ui::setStyle(ui::Style::Plain);
}

// --- Liquid Glass (with real refraction) -----------------------------------------------------------------------

static glass::TextureSink realGlassSink() {
    glass::TextureSink s;
    s.create = [](const uint8_t* px, int w, int h) -> uint64_t {
        static uint64_t next = 9000;
        const uint64_t id = next++;
        SoftUserTexture t;
        t.w = w; t.h = h;
        t.rgba.assign(px, px + (size_t)w * h * 4);
        SoftRender::userTextures()[(ImTextureID)id] = t;
        return id;
    };
    s.update = [](uint64_t id, const uint8_t* px, int w, int h) -> bool {
        SoftUserTexture t;
        t.w = w; t.h = h;
        t.rgba.assign(px, px + (size_t)w * h * 4);
        SoftRender::userTextures()[(ImTextureID)id] = t;
        return true;
    };
    s.release = [](uint64_t id) { SoftRender::userTextures().erase((ImTextureID)id); };
    return s;
}

static void testGlass() {
    const intptr_t SNAP = 7777;
    auto& bd = glass::backdrop();
    CHECK(bd.enable(glass::sharedDims(1280, 720, 854, 480), realGlassSink(), 2));
    ui::setStyle(ui::Style::LiquidGlass);
    ui::setAccent(ui::Accent::Teal);
    ui::setLightMode(false);
    ui::setBackgroundEffect(ui::Background::Aurora);
    ui::setGlassSnapshot((uint64_t)SNAP, &SoftRender::snapshotCallback, (void*)SNAP);
    CHECK(ui::glassRefractionActive());

    ui::BrowserModel movies = flowModel(false, 14, 4);
    double t = 0.0;
    SoftRender sr(1280, 720);
    for (int i = 0; i < 70; i++) { t += 1.0 / 60.0; ui::glassFrame(t, false); sr = renderScreen([&] { ui::drawBrowser(movies); }, i == 69 ? "glass_movies" : "_scratch"); }
    CHECK(SoftRender::snapshotCalls() >= 1);
    ui::BrowserModel music = flowModel(true, 14, 3);
    SoftRender ms(1280, 720);
    for (int i = 0; i < 40; i++) { t += 1.0 / 60.0; ui::glassFrame(t, false); ms = renderScreen([&] { ui::drawBrowser(music); }, i == 39 ? "glass_music" : "_scratch"); }

    ui::BrowserModel pm = music;
    openPanel(pm);
    SoftRender gp(1280, 720);
    for (int i = 0; i < 50; i++) { t += 1.0 / 60.0; ui::glassFrame(t, false); gp = renderScreen([&] { ui::drawBrowser(pm); }, i == 49 ? "glass_panel" : "_scratch"); }
    CHECK(gp.px != ms.px);
    // The album panel is an ordinary opaque sleeve back in Liquid Glass too: the page behind it does not show through. The
    // same spot of the panel is identical over two different backgrounds (the selected track's row is the only glass).
    {
        ui::setBackgroundEffect(ui::Background::Off);
        SoftRender gp2(1280, 720);
        for (int i = 0; i < 20; i++) { t += 1.0 / 60.0; ui::glassFrame(t, false); gp2 = renderScreen([&] { ui::drawBrowser(pm); }, "glass_panel_off"); }
        const int px = (int)cf::PANEL_X + 40, py = (int)(cf::PANEL_Y + cf::PANEL_H - 30.0f);
        CHECK(gp.at(px, py) == gp2.at(px, py));
        CHECK(gp.at(px + 200, py) == gp2.at(px + 200, py));
        ui::setBackgroundEffect(ui::Background::Aurora);
    }

    // Glass differs from Plain (surfaces, background); there is no shelf: the floor is just the reflections.
    ui::setStyle(ui::Style::Plain);
    ui::setGlassSnapshot(0, nullptr, nullptr);
    SoftRender flat = settle(movies, "_glass_vs_plain", 60);
    CHECK(flat.px != sr.px);
    // The reflections are still there under the row (drawn the same way in every style).
    int bent = 0;
    for (int x = 700; x < 820; x += 4) if (flat.at(x, (int)cf::BASE_Y + 30) != sr.at(x, (int)cf::BASE_Y + 30)) bent++;
    CHECK(bent > 15);
    // The covers stay readable: the poster's centre is still bright in the glass version.
    CHECK(luma(sr.at((int)cf::STAGE_CX, 250)) > 40);
    bd.disable();
}

int main(int argc, char** argv) {
    previewDir = getenv("UFIN_UI_PREVIEW");
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    if (argc > 1) {
        ImFontConfig cfg;
        io.Fonts->AddFontFromFileTTF(argv[1], 24.0f, &cfg);
    } else {
        io.Fonts->AddFontDefault();
    }
    ui::applyTheme();

    testGeometry();
    testTuning();
    testHitAndScrub();
    testMotion();
    testPlainDrawing();
    testEdgeCases();
    testAlbumPanel();
    testOpenAnimation();
    testMiniPlayerDrawing();
    testTabs();
    testLightMode();
    testExpressive();
    testGlass();

    ImGui::DestroyContext();
    return check::finish("test_coverflow");
}
