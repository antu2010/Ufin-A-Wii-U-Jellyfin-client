// miniplayer_draw.inc -- included at the end of app_ui.cpp (inside namespace ui): the mini player bar. It floats at the bottom of
// the menus while music plays in them: the artwork, the title and artist, previous / play-pause / next / stop / full player
// buttons and a progress line (a touch on it seeks). Geometry and touch tests: miniplayer_core.h.
//
// One look per UI style, from the same pieces the rest of the app uses: Plain a panel with an outline and accent buttons,
// Liquid Glass a glass pill with glass buttons, Material 3 Expressive a tonal container with a cookie-shaped play button.

namespace ui {

static ImU32 miniA(ImU32 c, float a) {
    return (c & 0x00FFFFFFu) | ((ImU32)std::max(0.0f, std::min(255.0f, (float)(c >> 24) * a)) << 24);
}

// Five rounded bars that follow the music; flat dots while paused or loading.
static void drawWaveform(ImDrawList* d, float x, float y, float w, float h, const float* levels, ImU32 c) {
    const int n = miniplayer::WAVE_BARS;
    const float step = w / (float)n, bw = step * 0.62f;
    for (int i = 0; i < n; i++) {
        const float bh = bw + std::max(0.0f, std::min(1.0f, levels[i])) * (h - bw);
        const float bx = x + step * (float)i + (step - bw) * 0.5f, by = y + (h - bh) * 0.5f;
        d->AddRectFilled(ImVec2(bx, by), ImVec2(bx + bw, by + bh), c, bw * 0.5f);
    }
}

// The buttons' animations: a springy squish and a ring on each press, and the play / pause glyph morphing.
struct MiniAnim {
    m3e::Spring kick[miniplayer::BUTTON_COUNT];
    float ring[miniplayer::BUTTON_COUNT] = {1, 1, 1, 1, 1, 1}; // 0..1, 1 = done
    float playShape = 0.0f; // 0 = pause bars, 1 = play triangle
    float flyout = 0.0f;    // the volume flyout, 0 = closed .. 1 = open
    uint32_t pressCount = 0;
    uint64_t lastTick = ~0ull;
    bool valid = false;
};
static MiniAnim g_miniAnim;

static void miniAnimate(const MiniPlayerModel& mp) {
    MiniAnim& a = g_miniAnim;
    const float shape = mp.paused ? 1.0f : 0.0f, flyout = mp.volumeOpen ? 1.0f : 0.0f;
    if (!a.valid) { a.valid = true; a.playShape = shape; a.flyout = flyout; a.pressCount = mp.pressCount; }
    if (a.pressCount != mp.pressCount) {
        a.pressCount = mp.pressCount;
        if (mp.pressed >= 0 && mp.pressed < miniplayer::BUTTON_COUNT) { a.kick[mp.pressed].reset(1.0f); a.ring[mp.pressed] = 0.0f; }
    }
    if (a.lastTick == m3eFrame()) return; // (once per tick: the TV and GamePad passes share it)
    a.lastTick = m3eFrame();
    const float dt = m3eDt();
    for (int i = 0; i < miniplayer::BUTTON_COUNT; i++) {
        a.kick[i].step(dt, 0.0f, 420.0f, 17.0f);
        a.ring[i] = std::min(1.0f, a.ring[i] + dt / 0.35f);
    }
    a.playShape += std::max(-dt / 0.16f, std::min(dt / 0.16f, shape - a.playShape));
    a.flyout += std::max(-dt / 0.14f, std::min(dt / 0.14f, flyout - a.flyout));
}

// Play / pause as two quads that slide between the two shapes.
static void miniPlayPause(ImDrawList* d, float t, float cx, float cy, ImU32 c) {
    t = t * t * (3.0f - 2.0f * t);
    static const float bars[2][4][2] = {{{-9, -10}, {-3, -10}, {-3, 10}, {-9, 10}}, {{3, -10}, {9, -10}, {9, 10}, {3, 10}}};
    static const float tri[2][4][2] = {{{-7, -11}, {2, -5.5f}, {2, 5.5f}, {-7, 11}}, {{2, -5.5f}, {11, -0.3f}, {11, 0.3f}, {2, 5.5f}}};
    for (int h = 0; h < 2; h++) {
        ImVec2 p[4];
        for (int i = 0; i < 4; i++)
            p[i] = ImVec2(cx + bars[h][i][0] + (tri[h][i][0] - bars[h][i][0]) * t, cy + bars[h][i][1] + (tri[h][i][1] - bars[h][i][1]) * t);
        d->AddConvexPolyFilled(p, 4, c);
    }
}

// A speaker with as many waves as the volume is high (a cross when silent).
static void miniSpeaker(ImDrawList* d, float volume, float cx, float cy, ImU32 c) {
    d->AddRectFilled(ImVec2(cx - 11.0f, cy - 4.0f), ImVec2(cx - 6.0f, cy + 4.0f), c);
    const ImVec2 cone[4] = {ImVec2(cx - 6.0f, cy - 4.0f), ImVec2(cx, cy - 10.0f), ImVec2(cx, cy + 10.0f), ImVec2(cx - 6.0f, cy + 4.0f)};
    d->AddConvexPolyFilled(cone, 4, c);
    if (volume <= 0.001f) {
        d->AddLine(ImVec2(cx + 3.0f, cy - 4.0f), ImVec2(cx + 11.0f, cy + 4.0f), c, 2.2f);
        d->AddLine(ImVec2(cx + 3.0f, cy + 4.0f), ImVec2(cx + 11.0f, cy - 4.0f), c, 2.2f);
        return;
    }
    d->PathArcTo(ImVec2(cx, cy), 5.0f, -0.8f, 0.8f, 10); d->PathStroke(c, 0, 2.2f);
    if (volume > 0.5f) { d->PathArcTo(ImVec2(cx, cy), 10.0f, -0.8f, 0.8f, 14); d->PathStroke(c, 0, 2.2f); }
}

static void miniVolumeFlyout(ImDrawList* d, const MiniPlayerModel& mp) {
    const float a = g_miniAnim.flyout;
    if (a <= 0.01f) return;
    const miniplayer::Box p = miniplayer::volumePanel(), t = miniplayer::volumeTrack();
    const float rise = (1.0f - a) * (1.0f - a) * 16.0f; // slides up out of the bar
    const float y0 = p.y + rise, y1 = p.y + p.h + rise;
    if (themed()) themedSurface(d, p.x, y0, p.x + p.w, y1, g_m3e ? 28.0f : 22.0f, GK::Panel, true, a);
    else {
        d->AddRectFilled(ImVec2(p.x, y0), ImVec2(p.x + p.w, y1), miniA(col::PANEL, a), 16.0f);
        d->AddRect(ImVec2(p.x, y0), ImVec2(p.x + p.w, y1), miniA(col::PANEL_HI, a), 16.0f, 0, 1.5f);
    }
    const std::string pct = std::to_string((int)std::lround(mp.volume * 100.0f)) + "%";
    text(TEXT_S, p.x + (p.w - textSize(TEXT_S, pct).x) * 0.5f, y0 + 12.0f, miniA(col::TEXT, a), pct);
    const float top = t.y + rise, bottom = top + t.h, knob = bottom - t.h * mp.volume, cx = t.x + t.w * 0.5f;
    d->AddRectFilled(ImVec2(t.x, top), ImVec2(t.x + t.w, bottom), miniA(col::TEXT, 0.18f * a), 5.0f);
    d->AddRectFilled(ImVec2(t.x, knob), ImVec2(t.x + t.w, bottom), miniA(accentMain(), a), 5.0f);
    d->AddCircleFilled(ImVec2(cx, knob), 11.0f, miniA(accentMain(), a), 24);
}

// One of the transport glyphs, centred on (cx, cy).
static void miniGlyph(ImDrawList* d, miniplayer::Button b, const MiniPlayerModel& mp, float cx, float cy, ImU32 c) {
    using miniplayer::Button;
    switch (b) {
        case Button::Prev: {
            d->AddRectFilled(ImVec2(cx - 10.0f, cy - 9.0f), ImVec2(cx - 7.0f, cy + 9.0f), c, 1.0f);
            const ImVec2 t[3] = {ImVec2(cx + 10.0f, cy - 10.0f), ImVec2(cx + 10.0f, cy + 10.0f), ImVec2(cx - 5.0f, cy)};
            d->AddConvexPolyFilled(t, 3, c);
            break;
        }
        case Button::Next: {
            d->AddRectFilled(ImVec2(cx + 7.0f, cy - 9.0f), ImVec2(cx + 10.0f, cy + 9.0f), c, 1.0f);
            const ImVec2 t[3] = {ImVec2(cx - 10.0f, cy - 10.0f), ImVec2(cx - 10.0f, cy + 10.0f), ImVec2(cx + 5.0f, cy)};
            d->AddConvexPolyFilled(t, 3, c);
            break;
        }
        case Button::PlayPause:
            miniPlayPause(d, g_miniAnim.playShape, cx, cy, c);
            break;
        case Button::Volume:
            miniSpeaker(d, mp.volume, cx, cy, c);
            break;
        case Button::Stop:
            d->AddRectFilled(ImVec2(cx - 8.0f, cy - 8.0f), ImVec2(cx + 8.0f, cy + 8.0f), c, 2.5f);
            break;
        case Button::Maximize: { // four corner brackets: "full screen"
            const float s = 9.0f, l = 6.0f, t = 2.4f;
            d->AddLine(ImVec2(cx - s, cy - s + l), ImVec2(cx - s, cy - s), c, t); d->AddLine(ImVec2(cx - s, cy - s), ImVec2(cx - s + l, cy - s), c, t);
            d->AddLine(ImVec2(cx + s - l, cy - s), ImVec2(cx + s, cy - s), c, t); d->AddLine(ImVec2(cx + s, cy - s), ImVec2(cx + s, cy - s + l), c, t);
            d->AddLine(ImVec2(cx - s, cy + s - l), ImVec2(cx - s, cy + s), c, t); d->AddLine(ImVec2(cx - s, cy + s), ImVec2(cx - s + l, cy + s), c, t);
            d->AddLine(ImVec2(cx + s - l, cy + s), ImVec2(cx + s, cy + s), c, t); d->AddLine(ImVec2(cx + s, cy + s), ImVec2(cx + s, cy + s - l), c, t);
            break;
        }
    }
}

static void drawMiniPlayer(const MiniPlayerModel& mp) {
    if (!mp.visible) return;
    ImDrawList* d = dl();
    const miniplayer::Box bar = miniplayer::bar();
    const float x0 = bar.x, y0 = bar.y, x1 = bar.x + bar.w, y1 = bar.y + bar.h;
    // The card
    if (themed()) {
        themedSurface(d, x0, y0, x1, y1, g_m3e ? 26.0f : 24.0f, GK::Panel, true);
    } else {
        d->AddRectFilled(ImVec2(x0, y0 + 3.0f), ImVec2(x1, y1 + 3.0f), IM_COL32(0, 0, 0, 60), 16.0f);
        d->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1), col::PANEL, 16.0f);
        d->AddRect(ImVec2(x0, y0), ImVec2(x1, y1), col::PANEL_HI, 16.0f, 0, 1.5f);
    }
    // Artwork
    const miniplayer::Box a = miniplayer::art();
    if (mp.art) {
        float u0 = 0, v0 = 0, u1 = 1, v1 = 1;
        if (mp.artAspect > 1.0f) { const float vis = 1.0f / mp.artAspect; u0 = (1.0f - vis) * 0.5f; u1 = 1.0f - u0; }
        else if (mp.artAspect > 0.0f && mp.artAspect < 1.0f) { const float vis = mp.artAspect; v0 = (1.0f - vis) * 0.5f; v1 = 1.0f - v0; }
        d->AddImageRounded(ImTextureRef((ImTextureID)mp.art), ImVec2(a.x, a.y), ImVec2(a.x + a.w, a.y + a.h), ImVec2(u0, v0), ImVec2(u1, v1),
                           IM_COL32_WHITE, g_m3e ? 14.0f : 8.0f);
    } else {
        d->AddRectFilled(ImVec2(a.x, a.y), ImVec2(a.x + a.w, a.y + a.h), miniA(accentDeep(), 0.8f), g_m3e ? 14.0f : 8.0f);
        g_iconActive = false;
        drawIcon(Icon::Music, a.x + a.w * 0.5f, a.y + a.h * 0.5f, 26.0f, onFocus());
    }
    // Title, artist and the time
    const miniplayer::Box t = miniplayer::textArea();
    const std::string tm = mp.status.empty() ? miniplayer::timeText(mp.position, mp.duration) : mp.status;
    const float timeW = textSize(TEXT_S, tm).x;
    g_bold = g_m3e;
    text(TEXT_M, t.x, t.y, col::TEXT, fitText(font(), TEXT_M, mp.title, t.w));
    g_bold = false;
    const float subW = std::max(40.0f, t.w - timeW - 16.0f);
    text(TEXT_S, t.x, t.y + TEXT_M + 1.0f, col::MUTED, fitText(font(), TEXT_S, mp.subtitle, subW));
    textRight(TEXT_S, t.x + t.w, t.y + TEXT_M + 1.0f, col::MUTED, tm);
    const miniplayer::Box w = miniplayer::wave();
    drawWaveform(d, w.x, w.y, w.w, w.h, mp.levels, accentMain());
    // Progress
    const miniplayer::Box p = miniplayer::progress();
    const float frac = mp.duration > 0.0 ? (float)std::max(0.0, std::min(1.0, mp.position / mp.duration)) : 0.0f;
    const float ty = p.y + p.h * 0.5f, fx = p.x + p.w * frac;
    if (g_m3e) { // the full player's wavy line, a size down
        m3eProgressLine(d, p.x, p.y, p.w, p.h, frac, !mp.paused && mp.status.empty(), 0.7f);
    } else {
        d->AddRectFilled(ImVec2(p.x, ty - 2.5f), ImVec2(p.x + p.w, ty + 2.5f), miniA(col::TEXT, 0.18f), 3.0f);
        const ImU32 fill = accentMain();
        if (fx > p.x) d->AddRectFilled(ImVec2(p.x, ty - 2.5f), ImVec2(fx, ty + 2.5f), fill, 3.0f);
        d->AddCircleFilled(ImVec2(fx, ty), 5.5f, fill, 16);
    }
    // Buttons
    miniAnimate(mp);
    using miniplayer::Button;
    static const Button all[miniplayer::BUTTON_COUNT] = {Button::Prev, Button::PlayPause, Button::Next, Button::Stop, Button::Volume, Button::Maximize};
    for (int i = 0; i < miniplayer::BUTTON_COUNT; i++) {
        const Button b = all[i];
        const miniplayer::Box r = miniplayer::button(b);
        const float kick = g_miniAnim.kick[i].x, ring = g_miniAnim.ring[i];
        const float cx = r.x + r.w * 0.5f, cy = r.y + r.h * 0.5f, rad = r.w * 0.5f * (1.0f - 0.2f * kick);
        const bool primary = b == Button::PlayPause;
        ImU32 glyph = col::TEXT;
        if (g_m3e) {
            if (primary) { m3eFillShape(d, cx, cy, rad, rad, SH_COOKIE, rad, 0.0f, g_m3c.primaryContainer, 1.0f, 1.0f); glyph = g_m3c.onPrimaryContainer; }
            else d->AddCircleFilled(ImVec2(cx, cy), rad, mp.pressed == (int)b ? miniA(col::TEXT, 0.25f) : miniA(col::TEXT, 0.10f), 32);
        } else if (g_glass) {
            glassCircle(d, cx, cy, rad, mp.pressed == (int)b ? GK::ButtonHot : GK::Button, true);
            if (primary) d->AddCircleFilled(ImVec2(cx, cy), rad - 3.0f, (accentMain() & 0x00FFFFFFu) | 0xA0000000u, 32);
        } else {
            d->AddCircleFilled(ImVec2(cx, cy), rad, primary ? accentDeep() : (mp.pressed == (int)b ? col::PANEL_HI : miniA(col::TEXT, 0.10f)), 32);
            if (primary) glyph = IM_COL32(0xFF, 0xFF, 0xFF, 0xFF);
        }
        if (ring < 1.0f) d->AddCircle(ImVec2(cx, cy), r.w * (0.45f + 0.25f * ring), miniA(accentMain(), 1.0f - ring), 32, 2.5f);
        const float nudge = b == Button::Prev ? -5.0f * kick : (b == Button::Next ? 5.0f * kick : 0.0f);
        miniGlyph(d, b, mp, cx + nudge, cy, glyph);
    }
    miniVolumeFlyout(d, mp);
}

} // namespace ui
