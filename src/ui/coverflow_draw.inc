// coverflow_draw.inc -- included at the end of app_ui.cpp (inside namespace ui, after library_ui.inc): the Cover Flow
// browser. A row of cases standing on a floor -- DVD cases for movies / shows / seasons / collections, vinyl record
// sleeves (with the record sliding out of the one in the middle) for albums / artists / playlists -- turned towards the
// middle one like the classic iTunes Cover Flow, with their reflections in the floor.
//
// The geometry (where a cover stands, how a point of it is projected) is coverflow_core.h; this file only turns those
// numbers into ImGui triangles. Every cover is cut into a few vertical strips, each a textured quad with its own
// perspective-correct corners, so a turned cover looks right without a 3D pipeline. No allocation per frame (stack
// arrays), a few hundred vertices per cover, 13 covers at most.
//
// One implementation for the three UI styles; only the *staging* differs:
//   Plain                 a dark stage with a soft pool of accent light and a lit floor.
//   Liquid Glass          the cases stand on their reflections; a glass info capsule and a
//                         glass lens on the position bar -- all through the normal glass surfaces, so the real
//                         refraction of the frame behind them applies.
//   Material 3 Expressive a tonal stage container, a primary-container platform under the middle case, a cookie
//                         shaped record label, a wavy position line, and a springy (slightly under-damped) scroll.

#include "coverflow_core.h"

namespace ui {

static coverflow::Motion g_flow;

// The selected cover's own open animation: starts closed whenever the selection changes (also when a list is entered) and
// plays once the row has settled on it -- a DVD case swinging open, a record sliding out of its sleeve.
struct FlowOpenState {
    int index = -1;
    float v = 0.0f;           // linear 0..1; see coverflow::openCurve
    uint32_t key = 0;
    uint64_t lastTick = ~0ull;
};
static FlowOpenState g_open;

static coverflow::Shape flowShapeOf(const ListEntry& e) {
    return e.cover == CoverKind::Vinyl ? coverflow::Shape::Vinyl : coverflow::Shape::Dvd;
}

// A colour darkened by the cover's brightness and faded by its alpha.
static ImU32 flowTint(ImU32 c, float tint, float alpha) {
    const float a = (float)((c >> 24) & 0xFF) * alpha;
    return IM_COL32((int)((c & 0xFF) * tint), (int)(((c >> 8) & 0xFF) * tint), (int)(((c >> 16) & 0xFF) * tint),
                    (int)std::max(0.0f, std::min(255.0f, a)));
}
static ImU32 flowWhite(int a) { return IM_COL32(255, 255, 255, a); }

// One quad (corners clockwise from the top left) with per-corner uv and colour. The winding is normalised, so mirrored
// geometry (the reflection) is not culled by a backend that culls.
static void flowQuad(ImDrawList* d, const float* x, const float* y, const ImVec2* uv, const ImU32* c) {
    if ((c[0] >> 24) == 0 && (c[1] >> 24) == 0 && (c[2] >> 24) == 0 && (c[3] >> 24) == 0) return;
    const float area = (x[1] - x[0]) * (y[2] - y[0]) - (y[1] - y[0]) * (x[2] - x[0]);
    d->PrimReserve(6, 4);
    const ImDrawIdx base = (ImDrawIdx)d->_VtxCurrentIdx;
    for (int k = 0; k < 4; k++) d->PrimWriteVtx(ImVec2(x[k], y[k]), uv[k], c[k]);
    if (area >= 0.0f) {
        d->PrimWriteIdx(base); d->PrimWriteIdx((ImDrawIdx)(base + 1)); d->PrimWriteIdx((ImDrawIdx)(base + 2));
        d->PrimWriteIdx(base); d->PrimWriteIdx((ImDrawIdx)(base + 2)); d->PrimWriteIdx((ImDrawIdx)(base + 3));
    } else {
        d->PrimWriteIdx(base); d->PrimWriteIdx((ImDrawIdx)(base + 2)); d->PrimWriteIdx((ImDrawIdx)(base + 1));
        d->PrimWriteIdx(base); d->PrimWriteIdx((ImDrawIdx)(base + 3)); d->PrimWriteIdx((ImDrawIdx)(base + 2));
    }
}

// The picture on a face part: a texture and the part of it to show (u0,v0 = top left .. u1,v1 = bottom right).
struct FlowTex {
    ImTextureID tex = 0;
    float u0 = 0, v0 = 0, u1 = 1, v1 = 1;
};

// Which part of a picture fills a region of `regionAspect` (width / height) without stretching: a "cover" fit, the
// overflow is cropped (a real case insert fills its window).
static FlowTex flowCrop(Texture art, float artAspect, float regionAspect) {
    FlowTex t;
    t.tex = (ImTextureID)art;
    if (artAspect > 0.0f && regionAspect > 0.0f) {
        if (artAspect > regionAspect) { const float vis = regionAspect / artAspect; t.u0 = (1.0f - vis) * 0.5f; t.u1 = 1.0f - t.u0; }
        else { const float vis = artAspect / regionAspect; t.v0 = (1.0f - vis) * 0.5f; t.v1 = 1.0f - t.v0; }
    }
    return t;
}

// The part [fu0,fu1] x [fv0,fv1] of a case's face (fv: 0 bottom .. 1 top) as vertical strips. cTL..cBL are the colours at
// the part's corners (blended across the strips); `tx` (optional) is the picture on it. `reflect` draws it mirrored in the
// floor instead (the caller passes colours that fade out away from the floor).
static void flowFace(ImDrawList* d, const coverflow::Pose& p, coverflow::Shape sh, bool reflect, float fu0, float fu1, float fv0,
                     float fv1, ImU32 cTL, ImU32 cTR, ImU32 cBR, ImU32 cBL, const FlowTex* tx = nullptr) {
    const int n = coverflow::stripsFor(p);
    const ImVec2 white = ImGui::GetFontTexUvWhitePixel();
    const bool textured = tx && tx->tex;
    if (textured) d->PushTexture(ImTextureRef(tx->tex));
    // A picture is also cut across: a strip is a trapezoid, and drawn as two triangles the picture would kink along the
    // diagonal (a flat colour does not show it). Finer for a swung-open front, whose trapezoids are steep.
    const int rows = textured && n > 1 ? (std::fabs(p.hinge) > 0.02f ? 8 : 3) : 1;
    // Each column's top and bottom are projected once; the points between lie on the straight line joining them.
    float tx0, ty0, bx0, by0;
    coverflow::project(p, sh, fu0, fv1, reflect, tx0, ty0);
    coverflow::project(p, sh, fu0, fv0, reflect, bx0, by0);
    for (int i = 0; i < n; i++) {
        const float a0 = (float)i / (float)n, a1 = (float)(i + 1) / (float)n;
        const float ub = fu0 + (fu1 - fu0) * a1;
        float tx1, ty1, bx1, by1;
        coverflow::project(p, sh, ub, fv1, reflect, tx1, ty1);
        coverflow::project(p, sh, ub, fv0, reflect, bx1, by1);
        const ImU32 top0 = lerpColor(cTL, cTR, a0), top1 = lerpColor(cTL, cTR, a1);
        const ImU32 bot0 = lerpColor(cBL, cBR, a0), bot1 = lerpColor(cBL, cBR, a1);
        for (int j = 0; j < rows; j++) {
            const float b0 = (float)j / (float)rows, b1 = (float)(j + 1) / (float)rows; // 0 = top
            const float x[4] = {tx0 + (bx0 - tx0) * b0, tx1 + (bx1 - tx1) * b0, tx1 + (bx1 - tx1) * b1, tx0 + (bx0 - tx0) * b1};
            const float y[4] = {ty0 + (by0 - ty0) * b0, ty1 + (by1 - ty1) * b0, ty1 + (by1 - ty1) * b1, ty0 + (by0 - ty0) * b1};
            const ImU32 c[4] = {lerpColor(top0, bot0, b0), lerpColor(top1, bot1, b0), lerpColor(top1, bot1, b1), lerpColor(top0, bot0, b1)};
            ImVec2 uv[4] = {white, white, white, white};
            if (textured) {
                const float ta = tx->u0 + (tx->u1 - tx->u0) * a0, tb = tx->u0 + (tx->u1 - tx->u0) * a1;
                const float sa = tx->v0 + (tx->v1 - tx->v0) * b0, sb = tx->v0 + (tx->v1 - tx->v0) * b1;
                uv[0] = ImVec2(ta, sa); uv[1] = ImVec2(tb, sa); uv[2] = ImVec2(tb, sb); uv[3] = ImVec2(ta, sb);
            }
            flowQuad(d, x, y, uv, c);
        }
        tx0 = tx1; ty0 = ty1; bx0 = bx1; by0 = by1;
    }
    if (textured) d->PopTexture();
}

// The same flat colour on the whole part.
static void flowFlat(ImDrawList* d, const coverflow::Pose& p, coverflow::Shape sh, bool reflect, float fu0, float fu1, float fv0,
                     float fv1, ImU32 c) {
    flowFace(d, p, sh, reflect, fu0, fu1, fv0, fv1, c, c, c, c);
}

// The angle of the record that is playing: it only advances while the music does, so a pause holds it where it is.
static float g_recordAngle = 0.0f;
static uint64_t g_recordTick = ~0ull;

// The vinyl record behind a sleeve: black disc with grooves, a label, and two highlights that sweep round with `spin`.
// `out` is how far it has slid out of its sleeve (0 hidden .. 1 half out). Drawn before the sleeve, which
// hides the part still inside.
static void flowRecord(ImDrawList* d, const coverflow::Pose& p, float out, float spin, float slide = 0.50f) {
    if (out <= 0.01f) return;
    const coverflow::Shape sh = coverflow::Shape::Vinyl;
    // (the sleeve may be wider than tall -- the opened panel -- so the record, a circle, is scaled in u by the aspect)
    const float k = p.sh / p.sw;
    const float uc = 0.5f + slide * out, vc = 0.5f, R = 0.462f;
    auto at = [&](float r, float ang, ImVec2& o) {
        float sx, sy;
        coverflow::project(p, sh, uc + r * k * std::cos(ang), vc + r * std::sin(ang), false, sx, sy);
        o = ImVec2(sx, sy);
    };
    const int N = 56;
    ImVec2 pts[N];
    for (int i = 0; i < N; i++) at(R, 6.2831853f * (float)i / (float)N, pts[i]);
    d->AddConvexPolyFilled(pts, N, flowTint(IM_COL32(0x0B, 0x0B, 0x0D, 0xFF), p.tint, p.alpha));
    // grooves: a few rings, slightly different strengths so it reads as a pressed record
    const float ringR[5] = {0.43f, 0.375f, 0.32f, 0.27f, 0.225f};
    for (int k = 0; k < 5; k++) {
        for (int i = 0; i < N; i++) at(ringR[k], 6.2831853f * (float)i / (float)N, pts[i]);
        d->AddPolyline(pts, N, flowTint(IM_COL32(255, 255, 255, 14 + (k & 1) * 8), 1.0f, p.alpha), ImDrawFlags_Closed, 1.0f);
    }
    // Two highlights opposite each other, slowly turning: a ring segment each, brightest in the middle of its sweep.
    for (int w = 0; w < 2; w++) {
        const float a0 = spin + (float)w * 3.1415927f, sweep = 0.62f;
        const int S = 8;
        for (int i = 0; i < S; i++) {
            const float t0 = (float)i / (float)S, t1 = (float)(i + 1) / (float)S;
            ImVec2 q[4];
            at(0.215f, a0 + sweep * t0, q[0]); at(R - 0.01f, a0 + sweep * t0, q[1]);
            at(R - 0.01f, a0 + sweep * t1, q[2]); at(0.215f, a0 + sweep * t1, q[3]);
            const float mid = 1.0f - std::fabs((t0 + t1) - 1.0f); // 0 at the ends, 1 in the middle
            d->AddConvexPolyFilled(q, 4, IM_COL32(255, 255, 255, (int)(34.0f * mid * p.alpha * p.tint)));
        }
    }
    // The label: the accent colour (M3E: the scalloped cookie), with a spindle hole.
    ImVec2 c0, cx1, cy1;
    at(0.0f, 0.0f, c0); at(0.185f, 0.0f, cx1); at(0.185f, 1.5707963f, cy1);
    const float rx = std::fabs(cx1.x - c0.x), ry = std::fabs(cy1.y - c0.y);
    const ImU32 label = flowTint(accentMain(), 1.0f, p.alpha);
    if (g_m3e && ry > 2.0f) {
        const int v0 = d->VtxBuffer.Size;
        m3eCookie(d, c0.x, c0.y, ry, 9, 0.07f, spin, label);
        const float sx = rx / ry; // a turned cover squeezes the label sideways
        for (int i = v0; i < d->VtxBuffer.Size; i++) d->VtxBuffer.Data[i].pos.x = c0.x + (d->VtxBuffer.Data[i].pos.x - c0.x) * sx;
    } else {
        d->AddEllipseFilled(c0, ImVec2(std::max(1.0f, rx), std::max(1.0f, ry)), label, 0.0f, 40);
    }
    // printing on the label, so that you can see it turn
    ImVec2 mark[9];
    for (int i = 0; i < 9; i++) at(0.125f, spin + 1.6f * (float)i / 8.0f, mark[i]);
    d->AddPolyline(mark, 9, flowTint(IM_COL32(255, 255, 255, 170), 1.0f, p.alpha), 0, 3.0f);
    ImVec2 dot;
    at(0.11f, spin + 3.9f, dot);
    d->AddCircleFilled(dot, std::max(1.0f, ry * 0.11f), flowTint(IM_COL32(255, 255, 255, 170), 1.0f, p.alpha), 10);
    d->AddEllipseFilled(c0, ImVec2(std::max(1.0f, rx * 0.13f), std::max(1.0f, ry * 0.13f)), flowTint(IM_COL32(0x0B, 0x0B, 0x0D, 0xFF), 1.0f, p.alpha), 0.0f, 16);
}

// A case with no picture (yet): the accent over the page colour, with the item's icon on it.
static void flowPlaceholder(ImDrawList* d, const coverflow::Pose& p, coverflow::Shape sh, bool reflect, float fu0, float fu1,
                            float fv0, float fv1, ImU32 top, ImU32 bottom) {
    flowFace(d, p, sh, reflect, fu0, fu1, fv0, fv1, top, top, bottom, bottom);
}

// The face of a DVD case: black plastic, a spine with its hinge, the poster in the window, and a clear-plastic sheen.
static void flowDvdFace(ImDrawList* d, const ListEntry& e, const coverflow::Pose& p, bool reflect, float fade, double time) {
    const coverflow::Shape sh = coverflow::Shape::Dvd;
    const float t = p.tint, a = p.alpha;
    // (a reflection fades from `fade` at the floor to nothing at its far end)
    const float fu0 = 0.088f, fu1 = 0.985f, fv0 = 0.022f, fv1 = 0.978f;
    const float vTop = reflect ? coverflow::REFLECT : 1.0f; // how much of the face is mirrored
    auto edge = [&](ImU32 c, float v) { // colour of a part of the face at height v: faded in a reflection
        if (!reflect) return flowTint(c, t, a);
        return flowTint(c, t, a * fade * (1.0f - coverflow::clamp01(v / coverflow::REFLECT)));
    };
    const ImU32 body = IM_COL32(0x16, 0x18, 0x1C, 0xFF);
    flowFace(d, p, sh, reflect, 0.0f, 1.0f, 0.0f, vTop, edge(body, vTop), edge(body, vTop), edge(body, 0.0f), edge(body, 0.0f));
    // spine (a little lighter, brighter towards the hinge) and the hinge line
    const ImU32 s0 = IM_COL32(0x24, 0x27, 0x2D, 0xFF), s1 = IM_COL32(0x33, 0x37, 0x3E, 0xFF);
    flowFace(d, p, sh, reflect, 0.0f, 0.082f, 0.0f, vTop, edge(s0, vTop), edge(s1, vTop), edge(s1, 0.0f), edge(s0, 0.0f));
    flowFlat(d, p, sh, reflect, 0.083f, 0.092f, 0.0f, vTop, edge(IM_COL32(255, 255, 255, 40), 0.0f));
    // the poster
    const float region = (fu1 - fu0) * coverflow::caseSize(sh).w / ((fv1 - fv0) * coverflow::caseSize(sh).h);
    const float v1 = reflect ? vTop : fv1;
    if (e.art) {
        FlowTex tx = flowCrop(e.art, e.artAspect > 0 ? e.artAspect : 0.667f, region);
        if (reflect) { // only the part near the floor: the bottom `vTop` of the poster
            const float span = (tx.v1 - tx.v0), h = fv1 - fv0;
            tx.v0 = tx.v1 - span * ((vTop - fv0) / h);
        }
        flowFace(d, p, sh, reflect, fu0, fu1, fv0, v1, edge(IM_COL32_WHITE, v1), edge(IM_COL32_WHITE, v1), edge(IM_COL32_WHITE, fv0),
                 edge(IM_COL32_WHITE, fv0), &tx);
    } else {
        flowPlaceholder(d, p, sh, reflect, fu0, fu1, fv0, v1, edge(accentDeep(), v1), edge(lerpColor(accentDeep(), col::BG, 0.75f), fv0));
    }
    if (reflect) return;
    // clear plastic: a soft diagonal sheen and a bright top edge
    flowFace(d, p, sh, false, 0.0f, 1.0f, 0.0f, 1.0f, flowWhite((int)(46 * a)), flowWhite((int)(16 * a)), flowWhite(0), flowWhite((int)(10 * a)));
    flowFlat(d, p, sh, false, 0.0f, 1.0f, 0.985f, 1.0f, flowWhite((int)(60 * a * t)));
    flowFlat(d, p, sh, false, 0.0f, 0.012f, 0.0f, 1.0f, flowWhite((int)(26 * a * t)));
    (void)time;
}

// The inside of an open DVD case (the closed pose: the back cover stays where it is, only the front swings open):
// black plastic, the spine, the tray with its hub, and -- not in a reflection -- the disc.
static void flowDvdInterior(ImDrawList* d, const coverflow::Pose& closed, bool reflect, float fade, double time) {
    const coverflow::Shape sh = coverflow::Shape::Dvd;
    const float t = closed.tint, a = closed.alpha;
    const float vTop = reflect ? coverflow::REFLECT : 1.0f;
    auto edge = [&](ImU32 c, float v) {
        if (!reflect) return flowTint(c, t, a);
        return flowTint(c, t, a * fade * (1.0f - coverflow::clamp01(v / coverflow::REFLECT)));
    };
    const ImU32 body = IM_COL32(0x16, 0x18, 0x1C, 0xFF);
    flowFace(d, closed, sh, reflect, 0.0f, 1.0f, 0.0f, vTop, edge(body, vTop), edge(body, vTop), edge(body, 0.0f), edge(body, 0.0f));
    const ImU32 s0 = IM_COL32(0x24, 0x27, 0x2D, 0xFF), s1 = IM_COL32(0x33, 0x37, 0x3E, 0xFF);
    flowFace(d, closed, sh, reflect, 0.0f, 0.082f, 0.0f, vTop, edge(s0, vTop), edge(s1, vTop), edge(s1, 0.0f), edge(s0, 0.0f));
    // the tray: a lighter inset with a darker well in it
    const ImU32 tray0 = IM_COL32(0x32, 0x36, 0x3D, 0xFF), tray1 = IM_COL32(0x23, 0x26, 0x2C, 0xFF);
    const float v1 = reflect ? vTop : 0.972f;
    flowFace(d, closed, sh, reflect, 0.092f, 0.982f, 0.026f, v1, edge(tray0, v1), edge(tray0, v1), edge(tray1, 0.026f), edge(tray1, 0.026f));
    const ImU32 well = IM_COL32(0x1B, 0x1D, 0x22, 0xFF);
    const float wv1 = reflect ? vTop : 0.945f;
    flowFlat(d, closed, sh, reflect, 0.125f, 0.95f, 0.055f, wv1, edge(well, wv1 * 0.5f));
    if (reflect) return;

    // The disc: silver, with a prismatic sheen that turns as it "spins", a clear hub ring and the spindle hole.
    const float cu = 0.537f, cv = 0.50f, R = 0.40f, aspect = coverflow::caseSize(sh).w / coverflow::caseSize(sh).h;
    const float spin = (float)time * 0.9f;
    auto at = [&](float r, float ang, ImVec2& o) {
        float sx, sy;
        coverflow::project(closed, sh, cu + r * std::cos(ang), cv + r * aspect * std::sin(ang), false, sx, sy);
        o = ImVec2(sx, sy);
    };
    const int N = 48;
    for (int i = 0; i < N; i++) {
        const float a0 = 6.2831853f * (float)i / (float)N, a1 = 6.2831853f * (float)(i + 1) / (float)N, am = 0.5f * (a0 + a1);
        // brightness bands like a mirrored surface, plus a rainbow sector sweeping round
        const float band = 0.80f + 0.20f * std::cos(2.0f * (am - spin * 0.6f));
        const float q = coverflow::clamp01(std::cos(am - spin) * 1.6f - 0.15f);       // how much rainbow here
        const ImU32 rainbow = hsv(std::fmod(am / 6.2831853f * 1.5f + spin * 0.12f + 1.0f, 1.0f), 0.55f, 1.0f);
        ImU32 c = lerpColor(IM_COL32((int)(205 * band), (int)(209 * band), (int)(216 * band), 255), rainbow, q * 0.75f);
        ImVec2 q4[4];
        at(0.14f, a0, q4[0]); at(R, a0, q4[1]); at(R, a1, q4[2]); at(0.14f, a1, q4[3]);
        d->AddConvexPolyFilled(q4, 4, flowTint(c, t, a));
    }
    ImVec2 ring[N];
    for (int i = 0; i < N; i++) at(R, 6.2831853f * (float)i / (float)N, ring[i]);
    d->AddPolyline(ring, N, flowTint(IM_COL32(255, 255, 255, 120), 1.0f, a), ImDrawFlags_Closed, 1.2f);
    for (int i = 0; i < N; i++) at(0.142f, 6.2831853f * (float)i / (float)N, ring[i]);
    d->AddConvexPolyFilled(ring, N, flowTint(IM_COL32(0x8E, 0x93, 0x9C, 0xFF), t, a));      // the clear hub ring
    for (int i = 0; i < N; i++) at(0.092f, 6.2831853f * (float)i / (float)N, ring[i]);
    d->AddConvexPolyFilled(ring, N, flowTint(IM_COL32(0x3A, 0x3E, 0x45, 0xFF), t, a));
    for (int i = 0; i < N; i++) at(0.045f, 6.2831853f * (float)i / (float)N, ring[i]);
    d->AddConvexPolyFilled(ring, N, flowTint(IM_COL32(0x12, 0x13, 0x16, 0xFF), t, a));      // the spindle hole
}

// The face of a record sleeve: the cover art edge to edge inside a thin dark border, a matte sheen.
static void flowVinylFace(ImDrawList* d, const ListEntry& e, const coverflow::Pose& p, bool reflect, float fade) {
    const coverflow::Shape sh = coverflow::Shape::Vinyl;
    const float t = p.tint, a = p.alpha;
    const float m = 0.010f;
    const float vTop = reflect ? coverflow::REFLECT : 1.0f;
    auto edge = [&](ImU32 c, float v) {
        if (!reflect) return flowTint(c, t, a);
        return flowTint(c, t, a * fade * (1.0f - coverflow::clamp01(v / coverflow::REFLECT)));
    };
    if (!reflect) flowFlat(d, p, sh, false, 0.0f, 1.0f, 0.0f, 1.0f, flowTint(IM_COL32(0x12, 0x13, 0x16, 0xFF), t, a));
    const float v1 = reflect ? vTop : 1.0f - m;
    if (e.art) {
        FlowTex tx = flowCrop(e.art, e.artAspect > 0 ? e.artAspect : 1.0f, 1.0f);
        if (reflect) {
            const float span = (tx.v1 - tx.v0);
            tx.v0 = tx.v1 - span * ((vTop - m) / (1.0f - 2.0f * m));
        }
        flowFace(d, p, sh, reflect, m, 1.0f - m, m, v1, edge(IM_COL32_WHITE, v1), edge(IM_COL32_WHITE, v1), edge(IM_COL32_WHITE, m),
                 edge(IM_COL32_WHITE, m), &tx);
    } else {
        flowPlaceholder(d, p, sh, reflect, m, 1.0f - m, m, v1, edge(accentDeep(), v1), edge(lerpColor(accentDeep(), col::BG, 0.75f), m));
    }
    if (reflect) return;
    flowFace(d, p, sh, false, 0.0f, 1.0f, 0.0f, 1.0f, flowWhite((int)(30 * a)), flowWhite((int)(10 * a)), flowWhite(0), flowWhite((int)(6 * a)));
    flowFlat(d, p, sh, false, 0.0f, 1.0f, 0.988f, 1.0f, flowWhite((int)(40 * a * t)));
}

// The icon on a case that has no picture, centred in its window (only while the case faces the front, where it reads).
static void flowPlaceholderIcon(const ListEntry& e, const coverflow::Pose& p, coverflow::Shape sh) {
    if (e.art || std::fabs(p.rel) > 0.6f) return;
    float cx, cy, x1, y1;
    coverflow::project(p, sh, 0.5f, 0.5f, false, cx, cy);
    coverflow::project(p, sh, 1.0f, 1.0f, false, x1, y1);
    const float s = std::fabs(x1 - cx) * 0.75f;
    const ImU32 c = flowTint(onFocus(), 1.0f, p.alpha);
    if (g_m3e) m3eCookie(dl(), cx, cy, s * 0.62f, 9, 0.07f, 0.0f, withAlpha(g_m3c.primaryContainer, (int)(255 * p.alpha)));
    g_iconActive = false;
    drawIcon(e.icon != Icon::None ? e.icon : (sh == coverflow::Shape::Vinyl ? Icon::Album : Icon::Movie), cx, cy, std::min(56.0f, s * 0.7f), c);
}

// A soft shadow on the floor under a case.
static void flowContactShadow(ImDrawList* d, const coverflow::Pose& p, coverflow::Shape sh) {
    float xl, yl, xr, yr;
    coverflow::project(p, sh, -0.02f, 0.0f, false, xl, yl);
    coverflow::project(p, sh, 1.02f, 0.0f, false, xr, yr);
    const float s = 0.12f + 0.2f * p.lift;
    for (int i = 0; i < 3; i++) {
        const float k = (float)(i + 1);
        const ImVec2 q[4] = {ImVec2(xl - 6 * k, yl - 3), ImVec2(xr + 6 * k, yr - 3), ImVec2(xr + 10 * k, yr + 5 + 3 * k), ImVec2(xl - 10 * k, yl + 5 + 3 * k)};
        d->AddConvexPolyFilled(q, 4, IM_COL32(0, 0, 0, (int)(255.0f * s * p.alpha / (1.0f + k))));
    }
}

static void flowPanelBack(ImDrawList* d, const coverflow::Pose& p, const AlbumPanel& pn);

// `flip` (0..1): how far the sleeve has turned over into the album panel (vinyl only); `panel` is what is on its back.
static void flowCase(const ListEntry& e, const coverflow::Pose& p, double time, float reflectStrength, float flip = 0.0f,
                     const AlbumPanel* panel = nullptr, float smallRecord = 1.0f, float bigRecord = 0.0f) {
    ImDrawList* d = dl();
    const coverflow::Shape sh = flowShapeOf(e);
    if (reflectStrength > 0.0f) {
        if (sh == coverflow::Shape::Vinyl) flowVinylFace(d, e, p, true, reflectStrength);
        else {
            if (p.hinge > 0.02f) { coverflow::Pose closed = p; closed.hinge = 0.0f; flowDvdInterior(d, closed, true, reflectStrength, time); }
            flowDvdFace(d, e, p, true, reflectStrength, time);
        }
    }
    flowContactShadow(d, p, sh);
    if (sh == coverflow::Shape::Vinyl) {
        const float spin = e.playingAlbum ? g_recordAngle : 0.0f; // only the record that is playing turns
        // The sleeve's own record (smallRecord: slid in before the sleeve turns over, out again once it has turned back)
        flowRecord(d, p, coverflow::recordOut(p) * smallRecord, spin);
        if (flip > 0.002f && panel) {
            // Turn over: the sleeve rotates about its middle, comes towards you and grows into the panel's size and
            // place; past the half-turn it is the back (the blurred cover with the tracks) that faces you.
            const float ease = coverflow::smooth(flip);
            const float base = coverflow::caseSize(sh).w * p.grow;
            coverflow::Pose fp = p;
            fp.yaw = 3.1415927f * flip;
            fp.sw = 1.0f + (coverflow::PANEL_W / base - 1.0f) * ease;
            fp.sh = 1.0f + (coverflow::PANEL_H / base - 1.0f) * ease;
            fp.x = p.x + ((coverflow::PANEL_X + coverflow::PANEL_W * 0.5f - coverflow::STAGE_CX) - p.x) * ease;
            fp.rise = (coverflow::BASE_Y - (coverflow::PANEL_Y + coverflow::PANEL_H)) * ease;
            fp.z = p.z - 110.0f * std::sin(3.1415927f * flip);
            if (bigRecord > 0.01f) {
                // The big sleeve's record: centred on the panel (not on the small sleeve), sized to it, in the panel's plane
                // facing the front (the record does not turn over with the sleeve), sliding out of its right side.
                coverflow::Pose rp = fp;
                rp.yaw = 0.0f;
                flowRecord(d, rp, bigRecord, spin, 0.44f);
            }
            if (flip < 0.5f) flowVinylFace(d, e, fp, false, 0.0f);
            else flowPanelBack(d, fp, *panel);
        } else {
            flowVinylFace(d, e, p, false, 0.0f);
        }
    } else {
        if (p.hinge > 0.02f) { // open: the inside first, then the cover swung out in front of it
            coverflow::Pose closed = p;
            closed.hinge = 0.0f;
            flowDvdInterior(d, closed, false, 0.0f, time);
        }
        flowDvdFace(d, e, p, false, 0.0f, time);
    }
    if (flip < 0.002f) flowPlaceholderIcon(e, p, sh);
    // The badges (watched tick, resume bar, unwatched count) sit on the middle cover once it faces the front.
    if (std::fabs(p.rel) < 0.12f && p.hinge < 0.05f && (e.watched || e.unplayed > 0 || (e.progress > 0.0f && e.progress < 1.0f))) {
        float x0, y0, x1, y1;
        const float lo = sh == coverflow::Shape::Vinyl ? 0.0f : 0.088f;
        coverflow::project(p, sh, lo, 1.0f, false, x0, y0);
        coverflow::project(p, sh, 1.0f, 0.0f, false, x1, y1);
        layout::Fit f{x0, y0, x1 - x0, y1 - y0};
        drawArtBadges(e, f);
    }
}

// --- the album panel: the back of a flipped sleeve ----------------------------------------------------------------

// The opening of an album is a timeline t = 0..3 in three beats (each beat is 0..1 of t):
//   0..1  the sleeve's record slides back in (fast)      1..2  the sleeve turns over into the panel      2..3  the record
//   slides out of the big sleeve (regular speed). Closing plays it backwards: the big record goes in fast, the sleeve turns
//   back, the small record comes out again.
struct FlowPanelState {
    float t = 0.0f;
    bool valid = false;
    uint64_t lastTick = ~0ull;
    uint32_t key = 0;
    AlbumPanel snap;               // what is on the back: kept (the visible rows only) so it can fade while turning back
    int snapStart = 0;
};
static FlowPanelState g_panel;

static ImU32 flowMulA(ImU32 c, float a) {
    return (c & 0x00FFFFFFu) | ((ImU32)std::max(0.0f, std::min(255.0f, (float)(c >> 24) * a)) << 24);
}

// The back of the sleeve: the tiny copy of the cover stretched (and smoothed with four offset taps) over the whole back,
// under a dark scrim so the tracks read. Mirrored, as a sleeve turned over is.
static void flowPanelBack(ImDrawList* d, const coverflow::Pose& p, const AlbumPanel& pn) {
    const coverflow::Shape sh = coverflow::Shape::Vinyl;
    const Texture bt = pn.blur;
    const float region = coverflow::PANEL_W / coverflow::PANEL_H;
    if (bt) {
        // pn.blur is the cover blurred by the image cache (computed once on its worker thread) and stretched over the back;
        // mirrored, as a sleeve turned over is seen from the other side. Until it is ready (or for a cover without a picture)
        // the back is a flat dark tint of the accent: the sharp cover must not flash up and then change.
        const float aspect = pn.blurAspect > 0.0f ? pn.blurAspect : 1.0f;
        FlowTex tx = flowCrop(bt, aspect, region);
        std::swap(tx.u0, tx.u1);
        const ImU32 c = flowTint(IM_COL32_WHITE, p.tint, p.alpha);
        flowFace(d, p, sh, false, 0.0f, 1.0f, 0.0f, 1.0f, c, c, c, c, &tx);
    } else {
        flowFlat(d, p, sh, false, 0.0f, 1.0f, 0.0f, 1.0f, flowTint(lerpColor(accentDeep(), col::BG, 0.5f), p.tint, p.alpha));
    }
    // scrim (darker at the bottom), then a thin edge
    const int top = 105, bottom = 150; // (an ordinary sleeve in every style: the back is not glass)
    flowFace(d, p, sh, false, 0.0f, 1.0f, 0.0f, 1.0f, IM_COL32(0, 0, 0, (int)(top * p.alpha)), IM_COL32(0, 0, 0, (int)(top * p.alpha)),
             IM_COL32(0, 0, 0, (int)(bottom * p.alpha)), IM_COL32(0, 0, 0, (int)(bottom * p.alpha)));
    flowFlat(d, p, sh, false, 0.0f, 0.006f, 0.0f, 1.0f, IM_COL32(0, 0, 0, (int)(190 * p.alpha)));
    flowFlat(d, p, sh, false, 0.994f, 1.0f, 0.0f, 1.0f, IM_COL32(0, 0, 0, (int)(190 * p.alpha)));
    flowFlat(d, p, sh, false, 0.0f, 1.0f, 0.0f, 0.006f, IM_COL32(0, 0, 0, (int)(190 * p.alpha)));
    flowFlat(d, p, sh, false, 0.0f, 1.0f, 0.994f, 1.0f, IM_COL32(0, 0, 0, (int)(190 * p.alpha)));
}

// The panel's flat content once the sleeve has (nearly) finished turning: a header and the track rows.
static void flowPanelContent(const AlbumPanel& pn, int start, float a, const float* levels) {
    if (a <= 0.01f) return;
    ImDrawList* d = dl();
    const float x0 = coverflow::PANEL_X, y0 = coverflow::PANEL_Y, w = coverflow::PANEL_W, h = coverflow::PANEL_H;
    const ImU32 white = flowMulA(IM_COL32(0xF4, 0xF4, 0xF6, 0xFF), a), muted = flowMulA(IM_COL32(0xD0, 0xD2, 0xD8, 0xC8), a);
    // header: the cover, the title and the line under it
    const float th = 52.0f, tx = x0 + 18.0f, ty = y0 + 14.0f;
    if (pn.art) {
        FlowTex t = flowCrop(pn.art, pn.artAspect > 0 ? pn.artAspect : 1.0f, 1.0f);
        d->AddImageRounded(ImTextureRef((ImTextureID)pn.art), ImVec2(tx, ty), ImVec2(tx + th, ty + th), ImVec2(t.u0, t.v0), ImVec2(t.u1, t.v1),
                           flowMulA(IM_COL32_WHITE, a), g_m3e ? 14.0f : 4.0f);
    } else {
        d->AddRectFilled(ImVec2(tx, ty), ImVec2(tx + th, ty + th), flowMulA(accentDeep(), a), g_m3e ? 14.0f : 4.0f);
    }
    const float textX = tx + th + 14.0f, textW = w - (textX - x0) - 18.0f;
    g_bold = g_m3e;
    text(TEXT_L, textX, y0 + 12.0f, white, fitText(font(), TEXT_L, pn.title, textW));
    g_bold = false;
    if (!pn.subtitle.empty()) text(TEXT_S, textX, y0 + 12.0f + TEXT_L + 3.0f, muted, fitText(font(), TEXT_S, pn.subtitle, textW));

    // the rows
    const int rows = coverflow::panelRows();
    const int total = std::max(pn.total, start + (int)pn.rows.size());
    if (pn.rows.empty()) {
        text(TEXT_M, x0 + 22.0f, coverflow::panelRowY(0) + 10.0f, muted, pn.emptyMessage.empty() ? "Loading..." : pn.emptyMessage, w - 44.0f);
        return;
    }
    for (int slot = 0; slot < rows && slot < (int)pn.rows.size(); slot++) {
        const ListEntry& e = pn.rows[(size_t)slot]; // (pn.rows is the visible window; `start` is its first track)
        const bool sel = start + slot == pn.selected;
        const float ry = coverflow::panelRowY(slot), rh = coverflow::PANEL_ROW_H - 4.0f, rx = x0 + 10.0f, rw = w - 20.0f;
        ImU32 name = white, detail = muted;
        if (sel) {
            if (g_m3e) { d->AddRectFilled(ImVec2(rx, ry), ImVec2(rx + rw, ry + rh), flowMulA(g_m3c.primaryContainer, a), 16.0f); name = flowMulA(g_m3c.onPrimaryContainer, a); detail = flowMulA(g_m3c.onPrimaryContainer, a * 0.8f); }
            else if (g_glass) themedSurface(d, rx, ry, rx + rw, ry + rh, 16.0f, GK::RowFocus, true, a);
            else d->AddRectFilled(ImVec2(rx, ry), ImVec2(rx + rw, ry + rh), flowMulA(accentDeep(), a), 10.0f);
        }
        const float rth = rh - 10.0f;
        const float tx2 = rx + 8.0f, ty2 = ry + 5.0f;
        if (e.art) {
            FlowTex t = flowCrop(e.art, e.artAspect > 0 ? e.artAspect : 1.0f, 1.0f);
            d->AddImageRounded(ImTextureRef((ImTextureID)e.art), ImVec2(tx2, ty2), ImVec2(tx2 + rth, ty2 + rth), ImVec2(t.u0, t.v0),
                               ImVec2(t.u1, t.v1), flowMulA(IM_COL32_WHITE, a), g_m3e ? 10.0f : 3.0f);
        } else {
            d->AddRectFilled(ImVec2(tx2, ty2), ImVec2(tx2 + rth, ty2 + rth), flowMulA(IM_COL32(255, 255, 255, 36), a), g_m3e ? 10.0f : 3.0f);
        }
        const float nx = tx2 + rth + 12.0f, nw = rw - (nx - rx) - (sel || e.playing ? 46.0f : 14.0f);
        text(TEXT_M, nx, ry + 2.0f, name, fitText(font(), TEXT_M, e.name, nw));
        if (!e.detail.empty()) text(TEXT_S, nx, ry + 2.0f + TEXT_M - 1.0f, detail, fitText(font(), TEXT_S, e.detail, nw));
        if (e.playing) { // the song that is playing: a waveform where the play triangle is
            drawWaveform(d, rx + rw - 38.0f, ry + rh * 0.5f - 11.0f, 28.0f, 22.0f, levels, name);
        } else if (sel) { // a play triangle
            const float cx = rx + rw - 24.0f, cy = ry + rh * 0.5f;
            const ImVec2 tri[3] = {ImVec2(cx - 7.0f, cy - 9.0f), ImVec2(cx - 7.0f, cy + 9.0f), ImVec2(cx + 9.0f, cy)};
            d->AddConvexPolyFilled(tri, 3, name);
        }
    }
    if (total > rows) { // where in a long list
        const float trackY0 = coverflow::panelRowY(0), trackH = rows * coverflow::PANEL_ROW_H - 4.0f;
        const float thumbH = std::max(24.0f, trackH * (float)rows / (float)total);
        const float ty0 = trackY0 + (trackH - thumbH) * (total > rows ? (float)start / (float)(total - rows) : 0.0f);
        d->AddRectFilled(ImVec2(x0 + w - 7.0f, ty0), ImVec2(x0 + w - 4.0f, ty0 + thumbH), flowMulA(IM_COL32(255, 255, 255, 90), a), 2.0f);
    }
}

// --- the stage ------------------------------------------------------------------------------------------------

static const float FLOW_STAGE_X = layout::SIDEBAR_W + 22.0f, FLOW_STAGE_Y = 124.0f;

static void flowStageBack() {
    ImDrawList* d = dl();
    const float x0 = FLOW_STAGE_X, x1 = layout::SCREEN_W - 22.0f, y0 = FLOW_STAGE_Y, y1 = coverflow::INFO_Y - 5.0f;
    if (g_m3e) {
        // M3E: the row sits on a big tonal container.
        surfaceRect({x0, y0, x1 - x0, y1 - y0}, col::PANEL, 40.0f, GK::Panel, false);
        return;
    }
    if (g_glass) return; // glass: no stage of its own, just the reflections
    // Plain: a pool of the accent's light behind the middle cover, and a lit floor under the row.
    const ImU32 acc = accentMain() & 0x00FFFFFFu;
    for (int i = 0; i < 6; i++) {
        const float k = 1.0f - (float)i / 6.0f;
        d->AddEllipseFilled(ImVec2(coverflow::STAGE_CX, coverflow::BASE_Y - 130.0f), ImVec2(360.0f * k + 60.0f, 220.0f * k + 40.0f),
                            acc | ((ImU32)(g_light ? 9 : 11) << 24), 0.0f, 48);
    }
    const ImU32 lit = g_light ? IM_COL32(0, 0, 0, 22) : IM_COL32(255, 255, 255, 20), none = lit & 0x00FFFFFFu;
    d->AddRectFilledMultiColor(ImVec2(x0, coverflow::BASE_Y), ImVec2(x1, coverflow::BASE_Y + 150.0f), lit, lit, none, none);
    d->AddLine(ImVec2(x0, coverflow::BASE_Y), ImVec2(x1, coverflow::BASE_Y), g_light ? IM_COL32(0, 0, 0, 30) : IM_COL32(255, 255, 255, 28), 1.0f);
}

// What goes under the selected case: the M3E platform.
static void flowStageFront(const ListEntry& cur, const coverflow::Pose& p, float fade = 1.0f) {
    ImDrawList* d = dl();
    if (g_m3e) {
        const coverflow::Shape sh = flowShapeOf(cur);
        float xl, yl, xr, yr;
        coverflow::Pose closed = p;
        closed.hinge = 0.0f;
        coverflow::project(closed, sh, -0.12f, 0.0f, false, xl, yl);
        coverflow::project(closed, sh, 1.12f, 0.0f, false, xr, yr);
        float xf, yf; // an open DVD's cover swings forward and its bottom edge comes down: the platform goes below it
        coverflow::project(p, sh, 1.0f, 0.0f, false, xf, yf);
        yl = std::max(yl, yf);
        d->AddRectFilled(ImVec2(xl, yl + 3.0f), ImVec2(xr, yl + 13.0f), withAlpha(g_m3c.primaryContainer, (int)(255.0f * p.lift * fade)), 5.0f);
    }
}

static void flowInfo(const ListEntry& e, float alpha, const float* levels) {
    if (alpha < 0.02f) return;
    ImDrawList* d = dl();
    const bool compact = coverflow::miniShown(); // (the mini player bar is up: a one-line pill, no details)
    const float x = coverflow::INFO_X, y = coverflow::INFO_Y, w = coverflow::INFO_W, h = coverflow::infoHeight();
    if (themed()) themedSurface(d, x, y, x + w, y + h, g_m3e ? 30.0f : 40.0f, GK::Panel, true, alpha);
    else {
        d->AddRectFilled(ImVec2(x, y + 3.0f), ImVec2(x + w, y + h + 3.0f), flowMulA(IM_COL32(0, 0, 0, 50), alpha), 22.0f);
        d->AddRectFilled(ImVec2(x, y), ImVec2(x + w, y + h), flowMulA(col::PANEL, alpha), 22.0f);
        d->AddRect(ImVec2(x, y), ImVec2(x + w, y + h), flowMulA(col::PANEL_HI, alpha), 22.0f, 0, 1.5f);
    }
    const std::string sub = compact ? std::string() : (!e.detail.empty() ? e.detail : e.tag);
    const float pad = 30.0f + (e.favorite ? 26.0f : 0.0f) + (e.playing ? 40.0f : 0.0f);
    const std::string title = fitText(font(), TEXT_L, e.name, w - 2.0f * pad);
    const float ty = sub.empty() ? y + (h - TEXT_L) * 0.5f - 1.0f : y + 11.0f;
    const float tw = textSize(TEXT_L, title).x;
    g_bold = g_m3e;
    text(TEXT_L, x + (w - tw) * 0.5f, ty, flowMulA(col::TEXT, alpha), title);
    g_bold = false;
    if (e.favorite) drawIcon(Icon::Heart, x + (w + tw) * 0.5f + 20.0f, ty + TEXT_L * 0.5f + 1.0f, 20.0f, flowMulA(rgb(0xFF5C8A), alpha));
    if (!sub.empty()) {
        const std::string s = fitText(font(), TEXT_S, sub, w - 60.0f);
        text(TEXT_S, x + (w - textSize(TEXT_S, s).x) * 0.5f, y + h - TEXT_S - 13.0f, flowMulA(col::MUTED, alpha), s);
    }
    if (e.playing) drawWaveform(d, x + w - 58.0f, y + h * 0.5f - 12.0f, 30.0f, 24.0f, levels, flowMulA(accentMain(), alpha));
    // Watched tick, resume bar, unwatched count: they cannot sit on an open case's cover, so they sit here.
    const float cy = y + h * 0.5f;
    const ImU32 acc = flowMulA(accentMain(), alpha);
    if (e.watched) {
        const ImVec2 tick[3] = {ImVec2(x + 28.0f, cy), ImVec2(x + 36.0f, cy + 9.0f), ImVec2(x + 50.0f, cy - 9.0f)};
        d->AddPolyline(tick, 3, acc, 0, 3.5f);
    }
    if (e.progress > 0.0f && e.progress < 1.0f) {
        const float bx = x + 40.0f, bw = w - 80.0f, by = y + h - 9.0f;
        d->AddRectFilled(ImVec2(bx, by), ImVec2(bx + bw, by + 4.0f), flowMulA(IM_COL32(128, 128, 128, 90), alpha), 2.0f);
        d->AddRectFilled(ImVec2(bx, by), ImVec2(bx + bw * e.progress, by + 4.0f), acc, 2.0f);
    }
    if (e.unplayed > 0) {
        const std::string n = std::to_string(e.unplayed);
        d->AddCircleFilled(ImVec2(x + w - 38.0f, cy), 17.0f, acc, 24);
        const ImVec2 ts = textSize(TEXT_S, n);
        text(TEXT_S, x + w - 38.0f - ts.x * 0.5f, cy - TEXT_S * 0.5f - 1.0f, flowMulA(onFocus(), alpha), n);
    }
}

// The position bar under the row: where in the list the middle cover is. Touch it to jump.
static void flowScrub(float frac, bool moving) {
    ImDrawList* d = dl();
    const float x = coverflow::SCRUB_X, w = coverflow::SCRUB_W, yc = coverflow::SCRUB_Y + coverflow::SCRUB_H * 0.5f;
    frac = coverflow::clamp01(frac);
    const float tx = x + w * frac;
    if (g_m3e) {
        m3eProgressLine(d, x, coverflow::SCRUB_Y, w, coverflow::SCRUB_H, frac, moving);
    } else if (g_glass) {
        themedSurface(d, x - 16.0f, yc - 13.0f, x + w + 16.0f, yc + 13.0f, 13.0f, GK::Panel, true);
        if (tx > x) d->AddRectFilled(ImVec2(x, yc - 3.0f), ImVec2(tx, yc + 3.0f), (accentMain() & 0x00FFFFFFu) | 0xB0000000u, 3.0f);
        // (not glass: a lens on the glass track would cost another copy of the whole screen every frame)
        d->AddCircleFilled(ImVec2(tx, yc), 15.0f, accentMain(), 24);
        d->AddCircle(ImVec2(tx, yc), 15.0f, IM_COL32(255, 255, 255, 170), 24, 2.0f);
    } else {
        d->AddRectFilled(ImVec2(x, yc - 3.0f), ImVec2(x + w, yc + 3.0f), col::PANEL_HI, 3.0f);
        if (tx > x) d->AddRectFilled(ImVec2(x, yc - 3.0f), ImVec2(tx, yc + 3.0f), accentDeep(), 3.0f);
        d->AddCircleFilled(ImVec2(tx, yc), 10.0f, accentMain(), 24);
        d->AddCircle(ImVec2(tx, yc), 10.0f, col::BG, 24, 2.0f);
    }
}

static void drawCoverFlow(const BrowserModel& m) {
    const int loaded = (int)m.items.size();
    if (loaded <= 0) return;
    const int total = std::max(loaded, m.total);
    const int sel = std::max(0, std::min(loaded - 1, m.selected));
    coverflow::advance(g_flow, m.coverKey, sel, m3eDt(), m3eFrame(), g_m3e);
    const float pos = coverflow::settledPosition(g_flow, sel);
    const coverflow::Tuning& tune = coverflow::tuning();
    const double time = tune.spin ? ImGui::GetTime() : 0.0;
    // (33 rpm; once per tick, as the TV and GamePad passes share it)
    if (tune.spin && m.mini.visible && !m.mini.paused && m.mini.status.empty() && g_recordTick != m3eFrame()) {
        g_recordTick = m3eFrame();
        g_recordAngle = std::fmod(g_recordAngle + m3eDt() * 3.49f, 6.2831853f);
    }
    const float reflect = (g_m3e ? 0.0f : (g_glass ? 0.42f : 0.36f)) * tune.reflectScale;
    {   // the selection's open animation (see FlowOpenState)
        const uint64_t tick = m3eFrame();
        if (g_open.key != m.coverKey || g_open.index != sel) {
            g_open.key = m.coverKey;
            g_open.index = sel;
            g_open.v = 0.0f;
            g_open.lastTick = tick;
        } else if (tick != g_open.lastTick) {
            g_open.lastTick = tick;
            if (std::fabs(pos - (float)sel) < 0.15f) g_open.v = std::min(1.0f, g_open.v + m3eDt() * tune.speed / 0.45f);
        }
    }
    const float openNow = coverflow::openCurve(g_open.v, g_m3e);
    glassArtFocus(m.items[(size_t)sel].art);
    // Liquid Glass: every copy of the screen for refraction is expensive, and the row is the busiest screen there is.
    if (g_glass) g_snapPlanner.limit(2);

    flowStageBack();

    // The album panel timeline (see FlowPanelState).
    const bool wantOpen = m.panel.open && flowShapeOf(m.items[(size_t)sel]) == coverflow::Shape::Vinyl;
    {
        const uint64_t tick = m3eFrame();
        const float target = wantOpen ? 3.0f : 0.0f;
        if (!g_panel.valid || g_panel.key != m.coverKey) {
            g_panel.t = target;
            g_panel.valid = true;
            g_panel.key = m.coverKey;
            g_panel.lastTick = tick;
        } else if (tick != g_panel.lastTick) {
            g_panel.lastTick = tick;
            const float dt = m3eDt() * tune.speed, fast = 1.0f / 0.16f, regular = 1.0f / 0.50f;
            if (g_panel.t < target) g_panel.t = std::min(target, g_panel.t + (g_panel.t < 1.0f ? fast : regular) * dt);
            else if (g_panel.t > target) g_panel.t = std::max(target, g_panel.t - (g_panel.t > 2.0f ? fast : regular) * dt);
        }
        if (wantOpen) { // keep what is on the back (the visible rows only) so it can fade while the sleeve turns back
            const AlbumPanel& pn = m.panel;
            AlbumPanel& sn = g_panel.snap;
            const ListWindow w = computeListWindow((int)pn.rows.size(), pn.selected, coverflow::panelRows());
            sn.open = true; sn.title = pn.title; sn.subtitle = pn.subtitle; sn.emptyMessage = pn.emptyMessage;
            sn.art = pn.art; sn.artAspect = pn.artAspect; sn.blur = pn.blur; sn.blurAspect = pn.blurAspect; sn.selected = pn.selected; sn.total = pn.total;
            sn.rows.assign(pn.rows.begin() + w.start, pn.rows.begin() + w.end);
            g_panel.snapStart = w.start;
        }
    }
    const float tl = g_panel.t;
    const float smallRecord = coverflow::smooth(1.0f - coverflow::clamp01(tl));
    const float flip = coverflow::smooth(coverflow::clamp01(tl - 1.0f));
    const float bigRecord = coverflow::smooth(coverflow::clamp01(tl - 2.0f));

    // Outermost covers first, so nearer ones overlap them.
    const int lo = std::max(0, (int)std::floor(pos) - coverflow::REACH), hi = std::min(loaded - 1, (int)std::ceil(pos) + coverflow::REACH);
    int order[2 * coverflow::REACH + 3];
    int n = 0;
    for (int i = lo; i <= hi && n < (int)(sizeof(order) / sizeof(order[0])); i++) order[n++] = i;
    std::sort(order, order + n, [&](int a, int b) { return std::fabs((float)a - pos) > std::fabs((float)b - pos); });
    for (int k = 0; k < n; k++) {
        const int i = order[k];
        const ListEntry& e = m.items[(size_t)i];
        coverflow::Pose p = coverflow::poseFor((float)i - pos, flowShapeOf(e));
        if (!p.visible) continue;
        if (i == sel) p.hinge *= openNow; // (a DVD case opens after the row has settled on it)
        const bool turning = i == sel && flip > 0.002f;
        if (turning) flowStageFront(m.items[(size_t)sel], coverflow::poseFor((float)sel - pos, flowShapeOf(m.items[(size_t)sel])), 1.0f - coverflow::smooth(flip * 3.0f)); // (the platform fades as the sleeve turns)
        flowCase(e, p, time, turning ? reflect * (1.0f - coverflow::smooth(flip * 2.0f)) : reflect, turning ? flip : 0.0f, &g_panel.snap,
                 i == sel ? smallRecord * openNow * (tune.recordOut ? 1.0f : 0.0f) : (tune.recordOut ? 1.0f : 0.0f),
                 i == sel && tune.recordOut ? bigRecord : 0.0f);
    }
    if (flip <= 0.002f) flowStageFront(m.items[(size_t)sel], coverflow::poseFor((float)sel - pos, flowShapeOf(m.items[(size_t)sel])), 1.0f);
    flowPanelContent(g_panel.snap, g_panel.snapStart, coverflow::smooth((flip - 0.82f) / 0.18f), m.mini.levels);
    if (tune.info) flowInfo(m.items[(size_t)sel], 1.0f - coverflow::smooth(flip * 1.6f), m.mini.levels);
    if (tune.bar && !coverflow::miniShown()) flowScrub(total > 1 ? pos / (float)(total - 1) : 0.0f, coverflow::moving(g_flow, sel));
}

int hitTestCoverFlow(const BrowserModel& m, float x, float y) {
    const int loaded = (int)m.items.size();
    if (!m.coverFlow || loaded <= 0) return -1;
    const int sel = std::max(0, std::min(loaded - 1, m.selected));
    const float pos = coverflow::settledPosition(g_flow, sel);
    return coverflow::hitCover(x, y, pos, loaded, [&](int i) { return flowShapeOf(m.items[(size_t)i]); });
}

int hitTestCoverFlowBar(const BrowserModel& m, float x, float y) {
    if (!m.coverFlow || m.items.empty()) return -1;
    const float f = coverflow::scrubFraction(x, y);
    if (f < 0.0f) return -1;
    return coverflow::scrubIndex(f, std::max((int)m.items.size(), m.total));
}

int hitTestAlbumPanel(const BrowserModel& m, float x, float y, bool* outside) {
    if (outside) *outside = true;
    if (!m.coverFlow || !m.panel.open) return -1;
    if (x < coverflow::PANEL_X || x > coverflow::PANEL_X + coverflow::PANEL_W || y < coverflow::PANEL_Y || y > coverflow::PANEL_Y + coverflow::PANEL_H)
        return -1;
    if (outside) *outside = false;
    const ListWindow w = computeListWindow((int)m.panel.rows.size(), m.panel.selected, coverflow::panelRows());
    for (int slot = 0; slot < w.end - w.start; slot++) {
        const float ry = coverflow::panelRowY(slot);
        if (y >= ry && y < ry + coverflow::PANEL_ROW_H) return w.start + slot;
    }
    return -1;
}

void setCoverFlowLook(const CoverFlowLook& look) {
    static const float sizes[3] = {0.85f, 1.0f, 1.08f}, angles[3] = {0.75f, 1.08f, 1.30f}, gaps[3] = {0.70f, 1.0f, 1.40f};
    static const float reflections[4] = {0.0f, 0.5f, 1.0f, 1.5f}, speeds[3] = {0.7f, 1.0f, 1.5f};
    auto pick = [](int i, int n) { return std::max(0, std::min(n - 1, i)); };
    coverflow::Tuning& t = coverflow::tuning();
    t.sizeScale = sizes[pick(look.size, 3)];
    t.yawMax = angles[pick(look.angle, 3)];
    t.gapScale = gaps[pick(look.spacing, 3)];
    t.reflectScale = reflections[pick(look.reflection, 4)];
    t.speed = speeds[pick(look.speed, 3)];
    t.dvdOpens = look.dvdOpens;
    t.recordOut = look.recordOut;
    t.spin = look.spin;
    t.info = look.info;
    t.bar = look.bar;
}

float coverFlowOpenAmount() { return coverflow::openCurve(g_open.v, g_m3e); }

bool coverFlowPanelStarted() {
    // The album panel's timeline is past its first beat (the sleeve's record has slid in): the sleeve is about to turn. Also
    // true when no Cover Flow is on screen to play it (so nothing waits for an animation that is not coming).
    return !g_panel.valid || g_panel.t >= 1.0f;
}

bool coverFlowMoving(const BrowserModel& m) {
    if (m.items.empty()) return false;
    return coverflow::moving(g_flow, std::max(0, std::min((int)m.items.size() - 1, m.selected)));
}

} // namespace ui
