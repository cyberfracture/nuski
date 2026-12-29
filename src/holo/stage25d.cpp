// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/holo/stage25d.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numeric>
#include <vector>

namespace nuski::holo {

namespace {

constexpr float kDefaultYaw = 0.55f;
constexpr float kDefaultPitch = 0.42f;
constexpr float kDefaultDist = 3.1f;

struct TriEdgeClip {
    float lo;
    float hi;
};

unsigned clampToDim(float v, unsigned limit) noexcept {
    if (!std::isfinite(v) || v <= 0.0f) {
        return 0u;
    }
    const auto limF = static_cast<float>(limit);
    return (v >= limF) ? limit : static_cast<unsigned>(v);
}

void clipSpanEdge(float val, float slope, TriEdgeClip& span) noexcept {
    if (slope > 1e-7f) {
        span.lo = std::max(span.lo, -val / slope);
    } else if (slope < -1e-7f) {
        span.hi = std::min(span.hi, -val / slope);
    } else if (val < 0.0f) {
        span.lo = span.hi + 1.0f;
    }
}

struct ZTriSetup {
    ProjectedPt a{};
    ProjectedPt b{};
    ProjectedPt c{};
    float ds0{};
    float ds1{};
    float dt0{};
    float dt1{};
    float dzDx{};
    unsigned x0{};
    unsigned x1{};
    unsigned y0{};
    unsigned y1{};
    bool valid{false};
};

ZTriSetup makeZTriSetup(const HoloFb& fb, ProjectedPt a, ProjectedPt b, ProjectedPt c) noexcept {
    ZTriSetup out{};
    if (!a.visible || !b.visible || !c.visible) {
        return out;
    }
    const float det = (b.sx - a.sx) * (c.sy - a.sy) - (b.sy - a.sy) * (c.sx - a.sx);
    if (std::fabs(det) < 1e-3f) {
        return out;
    }
    const float inv = 1.0f / det;
    const float minX = std::min({a.sx, b.sx, c.sx});
    const float maxX = std::max({a.sx, b.sx, c.sx});
    const float minY = std::min({a.sy, b.sy, c.sy});
    const float maxY = std::max({a.sy, b.sy, c.sy});
    const float wf = static_cast<float>(fb.width());
    const float hf = static_cast<float>(fb.height());
    if (maxX < 0.0f || minX >= wf || maxY < 0.0f || minY >= hf) {
        return out;
    }
    out.a = a;
    out.b = b;
    out.c = c;
    out.ds0 = (c.sy - a.sy) * inv;
    out.ds1 = -(c.sx - a.sx) * inv;
    out.dt0 = -(b.sy - a.sy) * inv;
    out.dt1 = (b.sx - a.sx) * inv;
    out.dzDx = out.ds0 * (b.depth - a.depth) + out.dt0 * (c.depth - a.depth);
    out.x0 = clampToDim(std::floor(minX), fb.width());
    out.x1 = clampToDim(std::ceil(maxX), fb.width());
    out.y0 = clampToDim(std::floor(minY), fb.height());
    out.y1 = clampToDim(std::ceil(maxY), fb.height());
    out.valid = (out.x0 < out.x1 && out.y0 < out.y1);
    return out;
}

void rasterZRow(HoloFb& fb, const ZTriSetup& t, unsigned y, Rgb8 rgb) noexcept {
    const float dy = static_cast<float>(y) + 0.5f - t.a.sy;
    const float dx0 = static_cast<float>(t.x0) + 0.5f - t.a.sx;
    const float s0 = dx0 * t.ds0 + dy * t.ds1;
    const float t0 = dx0 * t.dt0 + dy * t.dt1;
    const unsigned spanW = t.x1 - t.x0 - 1u;
    const float maxK = static_cast<float>(spanW);
    TriEdgeClip clip{0.0f, maxK};
    clipSpanEdge(s0 + 0.002f, t.ds0, clip);
    clipSpanEdge(t0 + 0.002f, t.dt0, clip);
    clipSpanEdge(1.002f - s0 - t0, -(t.ds0 + t.dt0), clip);
    if (clip.lo > clip.hi || clip.hi < 0.0f) {
        return;
    }
    const unsigned k0 = clampToDim(std::ceil(clip.lo), spanW);
    const unsigned k1 = clampToDim(std::floor(clip.hi), spanW);
    if (k0 > k1) {
        return;
    }
    const float s = s0 + static_cast<float>(k0) * t.ds0;
    const float w = t0 + static_cast<float>(k0) * t.dt0;
    float z = t.a.depth + s * (t.b.depth - t.a.depth) + w * (t.c.depth - t.a.depth);
    for (unsigned k = k0; k <= k1; ++k) {
        const unsigned x = t.x0 + k;
        if (fb.zUpdate(x, y, z)) {
            fb.setPx(x, y, rgb.r, rgb.g, rgb.b, 255u);
        }
        z += t.dzDx;
    }
}

void rasterZTri(HoloFb& fb, ProjectedPt a, ProjectedPt b, ProjectedPt c, Rgb8 rgb) noexcept {
    const ZTriSetup setup = makeZTriSetup(fb, a, b, c);
    if (!setup.valid) {
        return;
    }
    for (unsigned y = setup.y0; y < setup.y1; ++y) {
        rasterZRow(fb, setup, y, rgb);
    }
}

void drawFloorGrid3D(HoloFb& fb, const OrthoCam25& cam, Vec3 h, float zMin, float zMax,
                     Rgb8 gridRgb) {
    constexpr int kDivs = 6;
    for (int i = 0; i <= kDivs; ++i) {
        const float f = static_cast<float>(i) / static_cast<float>(kDivs);
        const float x = -h.x + 2.0f * h.x * f;
        const float z = -h.z + 2.0f * h.z * f;
        const ProjectedPt xa = cam.project(Vec3{x, -h.y, -h.z});
        const ProjectedPt xb = cam.project(Vec3{x, -h.y, h.z});
        const float fx = cam.depthFade(0.5f * (xa.depth + xb.depth), zMin, zMax);
        fb.lineAA(xa.sx, xa.sy, xb.sx, xb.sy, gridRgb, 0.5f, 0.0f, 0.42f * fx, false);

        const ProjectedPt za = cam.project(Vec3{-h.x, -h.y, z});
        const ProjectedPt zb = cam.project(Vec3{h.x, -h.y, z});
        const float fz = cam.depthFade(0.5f * (za.depth + zb.depth), zMin, zMax);
        fb.lineAA(za.sx, za.sy, zb.sx, zb.sy, gridRgb, 0.5f, 0.0f, 0.42f * fz, false);
    }
}

void drawAxisTicks3D(HoloFb& fb, const OrthoCam25& cam, Vec3 h, float zMin, float zMax,
                     Rgb8 edgeRgb) {
    constexpr int kTicks = 4;
    const float tickLen = 0.05f * std::min({h.x, h.y, h.z});
    for (int i = 1; i < kTicks; ++i) {
        const float f = static_cast<float>(i) / static_cast<float>(kTicks);
        const float x = -h.x + 2.0f * h.x * f;
        const float y = -h.y + 2.0f * h.y * f;
        const float z = -h.z + 2.0f * h.z * f;
        const ProjectedPt xa = cam.project(Vec3{x, -h.y, h.z});
        const ProjectedPt xb = cam.project(Vec3{x, -h.y, h.z + tickLen});
        fb.lineAA(xa.sx, xa.sy, xb.sx, xb.sy, edgeRgb, 0.6f, 0.0f,
                  0.75f * cam.depthFade(xa.depth, zMin, zMax), false);
        const ProjectedPt ya = cam.project(Vec3{-h.x, y, -h.z});
        const ProjectedPt yb = cam.project(Vec3{-h.x - tickLen, y, -h.z});
        fb.lineAA(ya.sx, ya.sy, yb.sx, yb.sy, edgeRgb, 0.6f, 0.0f,
                  0.75f * cam.depthFade(ya.depth, zMin, zMax), false);
        const ProjectedPt za = cam.project(Vec3{-h.x, -h.y, z});
        const ProjectedPt zb = cam.project(Vec3{-h.x - tickLen, -h.y, z});
        fb.lineAA(za.sx, za.sy, zb.sx, zb.sy, edgeRgb, 0.6f, 0.0f,
                  0.75f * cam.depthFade(za.depth, zMin, zMax), false);
    }
}

struct HfContext {
    const HeightfieldDesc& desc;
    const HoloPalette& pal;
    OrthoCam25 cam;
    float lo{};
    float invSpan{1.0f};
    float baseY{};
    float footY{};
    float invMaxDim{1.0f};
    Vec3 sun{};
};

void resolveHeightRange(const HeightfieldDesc& desc, float& outLo, float& outInvSpan) noexcept {
    if (std::isfinite(desc.minVal) && std::isfinite(desc.maxVal) &&
        desc.maxVal > desc.minVal + 1e-6f) {
        outLo = desc.minVal;
        outInvSpan = 1.0f / (desc.maxVal - desc.minVal);
        return;
    }
    float lo = std::numeric_limits<float>::infinity();
    float hi = -std::numeric_limits<float>::infinity();
    const std::size_t n = static_cast<std::size_t>(desc.rows) * desc.cols;
    for (std::size_t i = 0; i < n; ++i) {
        const float v = desc.values[i];
        if (std::isfinite(v)) {
            lo = std::min(lo, v);
            hi = std::max(hi, v);
        }
    }
    outLo = std::isfinite(lo) ? lo : 0.0f;
    outInvSpan = (std::isfinite(hi) && hi > outLo + 1e-6f) ? (1.0f / (hi - outLo)) : 1.0f;
}

float hfNorm(const HfContext& ctx, unsigned r, unsigned c) noexcept {
    const float raw = ctx.desc.values[static_cast<std::size_t>(r) * ctx.desc.cols + c];
    if (!std::isfinite(raw)) {
        return 0.0f;
    }
    return std::clamp((raw - ctx.lo) * ctx.invSpan, 0.0f, 1.0f);
}

Vec3 hfWorldAt(const HfContext& ctx, unsigned r, unsigned c, float normH) noexcept {
    const float halfCols = 0.5f * static_cast<float>(ctx.desc.cols - 1u);
    const float halfRows = 0.5f * static_cast<float>(ctx.desc.rows - 1u);
    const float wx = (static_cast<float>(c) - halfCols) * ctx.invMaxDim * 1.92f;
    const float wz = (static_cast<float>(r) - halfRows) * ctx.invMaxDim * 1.92f;
    const float wy = ctx.baseY + normH * ctx.desc.heightScale;
    return Vec3{wx, wy, wz};
}

ProjectedPt hfProjCell(const HfContext& ctx, unsigned r, unsigned c, float yLift = 0.0f) noexcept {
    Vec3 p = hfWorldAt(ctx, r, c, hfNorm(ctx, r, c));
    p.y += yLift;
    return ctx.cam.project(p);
}

Rgb8 hfCellColor(const HfContext& ctx, unsigned r, unsigned c) noexcept {
    const unsigned cL = (c > 0u) ? (c - 1u) : 0u;
    const unsigned cR = std::min(c + 1u, ctx.desc.cols - 1u);
    const unsigned rU = (r > 0u) ? (r - 1u) : 0u;
    const unsigned rD = std::min(r + 1u, ctx.desc.rows - 1u);
    const float dx = hfNorm(ctx, r, cR) - hfNorm(ctx, r, cL);
    const float dz = hfNorm(ctx, rD, c) - hfNorm(ctx, rU, c);
    const Vec3 n = normalized(Vec3{-dx * 3.2f, 1.0f, -dz * 3.2f});
    const float ndl = std::max(0.0f, dot(n, ctx.sun));
    const float shade = std::clamp(0.36f + 0.80f * ndl, 0.30f, 1.18f);
    const float t = hfNorm(ctx, r, c);
    Rgb8 base = sampleRamp(ctx.desc.ramp, t);
    if (ctx.desc.drawContours) {
        const float band = std::fmod(t * 10.0f, 1.0f);
        if (band < 0.06f || band > 0.94f) {
            base = lerpRgb(base, ctx.pal.text, 0.30f);
        }
    }
    return scaleRgb(base, shade);
}

void drawHfPlinth(HoloFb& fb, const HfContext& ctx) {
    const unsigned rLast = ctx.desc.rows - 1u;
    const unsigned cLast = ctx.desc.cols - 1u;
    const std::array<std::pair<unsigned, unsigned>, 4> corners{{
        {0u, 0u},
        {0u, cLast},
        {rLast, cLast},
        {rLast, 0u},
    }};
    std::array<ProjectedPt, 4> bot{};
    for (std::size_t i = 0; i < 4; ++i) {
        Vec3 w = hfWorldAt(ctx, corners[i].first, corners[i].second, 0.0f);
        w.y = ctx.footY;
        bot[i] = ctx.cam.project(w);
    }
    for (std::size_t i = 0; i < 4; ++i) {
        const std::size_t j = (i + 1u) & 3u;
        fb.lineAA(bot[i].sx, bot[i].sy, bot[j].sx, bot[j].sy, ctx.pal.dim, 0.6f, 0.0f, 0.48f,
                  false);
    }
}

void drawHfSkirtQuad(HoloFb& fb, const HfContext& ctx, unsigned r0, unsigned c0,
                     unsigned r1, unsigned c1, Rgb8 ink) noexcept {
    const ProjectedPt t0 = hfProjCell(ctx, r0, c0);
    const ProjectedPt t1 = hfProjCell(ctx, r1, c1);
    Vec3 w0 = hfWorldAt(ctx, r0, c0, 0.0f);
    Vec3 w1 = hfWorldAt(ctx, r1, c1, 0.0f);
    w0.y = ctx.footY;
    w1.y = ctx.footY;
    const ProjectedPt b0 = ctx.cam.project(w0);
    const ProjectedPt b1 = ctx.cam.project(w1);
    rasterZTri(fb, t0, t1, b1, ink);
    rasterZTri(fb, t0, b1, b0, ink);
}

void drawHfSkirts(HoloFb& fb, const HfContext& ctx, unsigned stride) {
    const Rgb8 southInk = lerpRgb(ctx.pal.bg, ctx.pal.dim, 0.44f);
    const Rgb8 eastInk = lerpRgb(ctx.pal.bg, ctx.pal.dim, 0.28f);
    const unsigned rEnd = ((ctx.desc.rows - 1u) / stride) * stride;
    const unsigned cEnd = ((ctx.desc.cols - 1u) / stride) * stride;
    for (unsigned c = 0u; c < cEnd; c += stride) {
        drawHfSkirtQuad(fb, ctx, rEnd, c, rEnd, c + stride, southInk);
        drawHfSkirtQuad(fb, ctx, 0u, c + stride, 0u, c, eastInk);
    }
    for (unsigned r = 0u; r < rEnd; r += stride) {
        drawHfSkirtQuad(fb, ctx, r, cEnd, r + stride, cEnd, eastInk);
        drawHfSkirtQuad(fb, ctx, r + stride, 0u, r, 0u, southInk);
    }
}

void drawHfSurface(HoloFb& fb, const HfContext& ctx, unsigned stride) {
    const unsigned rEnd = ((ctx.desc.rows - 1u) / stride) * stride;
    const unsigned cEnd = ((ctx.desc.cols - 1u) / stride) * stride;
    for (unsigned r = 0u; r < rEnd; r += stride) {
        for (unsigned c = 0u; c < cEnd; c += stride) {
            const ProjectedPt p00 = hfProjCell(ctx, r, c);
            const ProjectedPt p01 = hfProjCell(ctx, r, c + stride);
            const ProjectedPt p10 = hfProjCell(ctx, r + stride, c);
            const ProjectedPt p11 = hfProjCell(ctx, r + stride, c + stride);
            const Rgb8 colA = hfCellColor(ctx, r, c);
            const Rgb8 colB = hfCellColor(ctx, r + stride, c + stride);
            rasterZTri(fb, p00, p01, p11, colA);
            rasterZTri(fb, p00, p11, p10, colB);
        }
    }
}

void drawRowTransect(HoloFb& fb, const HfContext& ctx, unsigned row) {
    const bool add = !ctx.pal.light;
    ProjectedPt prev = hfProjCell(ctx, row, 0u, 0.014f);
    for (unsigned c = 1u; c < ctx.desc.cols; ++c) {
        const ProjectedPt cur = hfProjCell(ctx, row, c, 0.014f);
        fb.lineAA(prev.sx, prev.sy, cur.sx, cur.sy, ctx.pal.warn, 1.0f, 2.4f, 0.94f, add);
        prev = cur;
    }
}

void drawColTransect(HoloFb& fb, const HfContext& ctx, unsigned col) {
    const bool add = !ctx.pal.light;
    ProjectedPt prev = hfProjCell(ctx, 0u, col, 0.014f);
    for (unsigned r = 1u; r < ctx.desc.rows; ++r) {
        const ProjectedPt cur = hfProjCell(ctx, r, col, 0.014f);
        fb.lineAA(prev.sx, prev.sy, cur.sx, cur.sy, ctx.pal.accent, 0.95f, 2.2f, 0.90f, add);
        prev = cur;
    }
}

void drawHfTransects(HoloFb& fb, const HfContext& ctx) {
    const bool hasRow = ctx.desc.transectRow >= 0 &&
                        ctx.desc.transectRow < static_cast<int>(ctx.desc.rows);
    const bool hasCol = ctx.desc.transectCol >= 0 &&
                        ctx.desc.transectCol < static_cast<int>(ctx.desc.cols);
    if (hasRow) {
        drawRowTransect(fb, ctx, static_cast<unsigned>(ctx.desc.transectRow));
    }
    if (hasCol) {
        drawColTransect(fb, ctx, static_cast<unsigned>(ctx.desc.transectCol));
    }
    if (!hasRow && !hasCol) {
        return;
    }
    const unsigned curR = hasRow ? static_cast<unsigned>(ctx.desc.transectRow) : (ctx.desc.rows / 2u);
    const unsigned curC = hasCol ? static_cast<unsigned>(ctx.desc.transectCol) : (ctx.desc.cols / 2u);
    const ProjectedPt hit = hfProjCell(ctx, curR, curC, 0.018f);
    const bool add = !ctx.pal.light;
    fb.ringAA(hit.sx, hit.sy, 8.0f, ctx.pal.warn, 0.95f, 2.6f, 0.94f, add);
    fb.dotGlow(hit.sx, hit.sy, ctx.pal.text, 2.4f, 6.5f, 0.96f, add);
}

void seriesRange(std::span<const float> y, float& outLo, float& outInvSpan) noexcept {
    float lo = std::numeric_limits<float>::infinity();
    float hi = -std::numeric_limits<float>::infinity();
    for (float v : y) {
        if (std::isfinite(v)) {
            lo = std::min(lo, v);
            hi = std::max(hi, v);
        }
    }
    outLo = std::isfinite(lo) ? lo : 0.0f;
    outInvSpan = (std::isfinite(hi) && hi > outLo + 1e-6f) ? (1.0f / (hi - outLo)) : 0.0f;
}

float laneZCoord(std::size_t index, std::size_t count) noexcept {
    if (count <= 1u) {
        return 0.0f;
    }
    const float f = static_cast<float>(index) / static_cast<float>(count - 1u);
    return -0.78f + 1.56f * f;
}

void drawStageLabel(HoloFb& fb, ProjectedPt anchor, std::string_view label, Rgb8 color) {
    if (label.empty()) {
        return;
    }
    const int textW = HoloFb::measureMicroText(label, 1);
    const int maxX = std::max(0, static_cast<int>(fb.width()) - textW - 2);
    const int maxY = std::max(0, static_cast<int>(fb.height()) - 9);
    const int lx = std::clamp(static_cast<int>(std::lround(anchor.sx)) + 4, 2, maxX);
    const int ly = std::clamp(static_cast<int>(std::lround(anchor.sy)) - 4, 2, maxY);
    fb.drawMicroText(lx, ly, label, color, 0.92f, 1);
}

void renderStageLane(HoloFb& fb, const OrthoCam25& cam, const StageSeries& s, float zLane,
                     const HoloPalette& pal) {
    if (s.y.empty()) {
        return;
    }
    constexpr float kXHalf = 1.08f;
    constexpr float kYBase = -0.54f;
    constexpr float kYHeight = 1.02f;
    float lo = 0.0f;
    float invSpan = 0.0f;
    seriesRange(s.y, lo, invSpan);
    const std::size_t n = s.y.size();
    const std::size_t segs = std::min<std::size_t>(std::max<std::size_t>(n, 1u), 160u);
    const bool add = !pal.light;
    const auto sampleY = [&](std::size_t step) {
        const std::size_t idx = (segs <= 1u) ? 0u : (step * (n - 1u) / (segs - 1u));
        const float raw = s.y[idx];
        const float norm = (invSpan > 0.0f && std::isfinite(raw))
                               ? std::clamp((raw - lo) * invSpan, 0.0f, 1.0f)
                               : 0.5f;
        return kYBase + norm * kYHeight;
    };
    const auto xAt = [&](std::size_t step) {
        const float f = (segs <= 1u) ? 0.5f : (static_cast<float>(step) / static_cast<float>(segs - 1u));
        return -kXHalf + 2.0f * kXHalf * f;
    };
    ProjectedPt prevTop = cam.project(Vec3{xAt(0u), sampleY(0u), zLane});
    ProjectedPt prevBot = cam.project(Vec3{xAt(0u), kYBase, zLane});
    ProjectedPt peakPt = prevTop;
    float peakVal = sampleY(0u);
    const std::uint32_t curtainA = pal.light ? 56u : 72u;
    for (std::size_t k = 1u; k < segs; ++k) {
        const float wy = sampleY(k);
        const float wx = xAt(k);
        const ProjectedPt curTop = cam.project(Vec3{wx, wy, zLane});
        const ProjectedPt curBot = cam.project(Vec3{wx, kYBase, zLane});
        fb.fillScanQuad(prevTop.sx, prevTop.sy, curTop.sx, curTop.sy,
                        curBot.sx, curBot.sy, prevBot.sx, prevBot.sy, s.color, curtainA);
        fb.lineAA(prevBot.sx, prevBot.sy, curBot.sx, curBot.sy, s.color, 0.45f, 0.0f, 0.28f, false);
        fb.lineAA(prevTop.sx, prevTop.sy, curTop.sx, curTop.sy, s.color, 1.05f, 2.2f, 0.92f, add);
        if (wy > peakVal) {
            peakVal = wy;
            peakPt = curTop;
        }
        prevTop = curTop;
        prevBot = curBot;
    }
    fb.dotGlow(peakPt.sx, peakPt.sy, s.color, 1.8f, 4.8f, 0.95f, add);
    drawStageLabel(fb, prevBot, s.label, s.color);
}

} // namespace

float length(Vec3 v) noexcept {
    return std::sqrt(dot(v, v));
}

Vec3 normalized(Vec3 v) noexcept {
    const float len = length(v);
    if (len <= 1e-6f) {
        return Vec3{0.0f, 0.0f, 0.0f};
    }
    return scale(v, 1.0f / len);
}

void OrbitCamera::orbitDrag(float dxPx, float dyPx) noexcept {
    if (!std::isfinite(dxPx) || !std::isfinite(dyPx)) {
        return;
    }
    yaw += dxPx * 0.0085f;
    pitch = std::clamp(pitch + dyPx * 0.007f, -1.42f, 1.42f);
}

void OrbitCamera::zoomBy(float factor) noexcept {
    if (!std::isfinite(factor) || factor <= 0.0f) {
        return;
    }
    fovScale = std::clamp(fovScale * factor, 0.35f, 5.0f);
}

void OrbitCamera::reset() noexcept {
    yaw = kDefaultYaw;
    pitch = kDefaultPitch;
    distance = kDefaultDist;
    panX = 0.0f;
    panY = 0.0f;
    fovScale = 1.0f;
}

OrthoCam25::OrthoCam25() noexcept
    : OrthoCam25(kDefaultYaw, kDefaultPitch, 0.0f, 0.0f, 1.0f, 4.6f) {}

OrthoCam25::OrthoCam25(float yaw, float pitch, float cx, float cy, float scale,
                       float perspD) noexcept
    : yaw_(yaw),
      pitch_(pitch),
      sinY_(std::sin(yaw)),
      cosY_(std::cos(yaw)),
      sinP_(std::sin(pitch)),
      cosP_(std::cos(pitch)),
      cx_(cx),
      cy_(cy),
      scale_(scale),
      perspD_(std::max(1.5f, perspD)) {}

OrthoCam25 OrthoCam25::fromOrbit(const OrbitCamera& cam, float w, float h) noexcept {
    const float wf = std::max(w, 1.0f);
    const float hf = std::max(h, 1.0f);
    const float dist = std::max(1.2f, cam.distance);
    const float fov = std::clamp(cam.fovScale, 0.2f, 8.0f);
    const float sc = std::min(wf, hf) * 0.33f * fov * (kDefaultDist / dist);
    const float perspD = std::max(1.8f, dist * 1.55f);
    return OrthoCam25(cam.yaw, cam.pitch, wf * 0.5f + cam.panX, hf * 0.5f + cam.panY, sc, perspD);
}

ProjectedPt OrthoCam25::project(Vec3 p) const noexcept {
    const float rx = p.x * cosY_ - p.z * sinY_;
    const float rz = p.x * sinY_ + p.z * cosY_;
    const float ry = p.y * cosP_ - rz * sinP_;
    const float dz = p.y * sinP_ + rz * cosP_;
    const float rawDenom = perspD_ - dz;
    const bool vis = rawDenom > 0.20f;
    const float denom = std::max(rawDenom, 0.45f);
    const float q = perspD_ / denom;
    return ProjectedPt{cx_ + rx * scale_ * q, cy_ - ry * scale_ * q, dz, q, vis};
}

float OrthoCam25::depthFade(float dz, float zMin, float zMax) const noexcept {
    const float span = std::max(zMax - zMin, 1e-3f);
    const float t = std::clamp((dz - zMin) / span, 0.0f, 1.0f);
    return 0.35f + 0.65f * t;
}

void drawCage3D(HoloFb& fb, const OrthoCam25& cam, Vec3 halfExtents,
                Rgb8 gridRgb, Rgb8 edgeRgb) {
    if (fb.empty() || halfExtents.x <= 0.0f || halfExtents.y <= 0.0f || halfExtents.z <= 0.0f) {
        return;
    }
    const std::array<Vec3, 8> raw{{
        {-halfExtents.x, -halfExtents.y, -halfExtents.z},
        {halfExtents.x, -halfExtents.y, -halfExtents.z},
        {halfExtents.x, -halfExtents.y, halfExtents.z},
        {-halfExtents.x, -halfExtents.y, halfExtents.z},
        {-halfExtents.x, halfExtents.y, -halfExtents.z},
        {halfExtents.x, halfExtents.y, -halfExtents.z},
        {halfExtents.x, halfExtents.y, halfExtents.z},
        {-halfExtents.x, halfExtents.y, halfExtents.z},
    }};
    std::array<ProjectedPt, 8> proj{};
    float zMin = std::numeric_limits<float>::infinity();
    float zMax = -std::numeric_limits<float>::infinity();
    for (std::size_t i = 0; i < 8; ++i) {
        proj[i] = cam.project(raw[i]);
        zMin = std::min(zMin, proj[i].depth);
        zMax = std::max(zMax, proj[i].depth);
    }
    drawFloorGrid3D(fb, cam, halfExtents, zMin, zMax, gridRgb);
    constexpr std::array<std::pair<std::size_t, std::size_t>, 12> kEdges{{
        {0, 1}, {1, 2}, {2, 3}, {3, 0},
        {4, 5}, {5, 6}, {6, 7}, {7, 4},
        {0, 4}, {1, 5}, {2, 6}, {3, 7},
    }};
    for (const auto& [i0, i1] : kEdges) {
        const float fade = cam.depthFade(0.5f * (proj[i0].depth + proj[i1].depth), zMin, zMax);
        fb.lineAA(proj[i0].sx, proj[i0].sy, proj[i1].sx, proj[i1].sy, edgeRgb, 0.58f, 0.0f,
                  0.68f * fade, false);
    }
    drawAxisTicks3D(fb, cam, halfExtents, zMin, zMax, edgeRgb);
}

void renderHeightfield3D(HoloFb& fb, const OrbitCamera& cam,
                         const HeightfieldDesc& desc, const HoloPalette& pal) {
    if (fb.empty() || desc.values == nullptr || desc.rows < 2u || desc.cols < 2u) {
        return;
    }
    float lo = 0.0f;
    float invSpan = 1.0f;
    resolveHeightRange(desc, lo, invSpan);
    const unsigned maxDim = std::max(desc.rows, desc.cols);
    const float baseY = -desc.heightScale * 0.30f;
    const HfContext ctx{
        desc,
        pal,
        OrthoCam25::fromOrbit(cam, static_cast<float>(fb.width()), static_cast<float>(fb.height())),
        lo,
        invSpan,
        baseY,
        baseY - 0.22f,
        1.0f / static_cast<float>(maxDim - 1u),
        normalized(Vec3{0.52f, 0.72f, -0.45f}),
    };
    const unsigned stride = (maxDim > 180u) ? 3u : ((maxDim > 96u) ? 2u : 1u);
    drawHfPlinth(fb, ctx);
    fb.clearZBuf(false);
    drawHfSurface(fb, ctx, stride);
    if (desc.drawSkirt) {
        drawHfSkirts(fb, ctx, stride);
    }
    drawHfTransects(fb, ctx);
}

void renderStage25D(HoloFb& fb, const OrbitCamera& cam,
                    std::span<const StageSeries> series, const HoloPalette& pal) {
    if (fb.empty()) {
        return;
    }
    const OrthoCam25 cam25 =
        OrthoCam25::fromOrbit(cam, static_cast<float>(fb.width()), static_cast<float>(fb.height()));
    drawCage3D(fb, cam25, Vec3{1.15f, 0.58f, 0.90f}, pal.grid, pal.dim);
    if (series.empty()) {
        return;
    }
    std::vector<std::size_t> order(series.size());
    std::iota(order.begin(), order.end(), 0u);
    std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
        const float za = cam25.project(Vec3{0.0f, 0.0f, laneZCoord(a, series.size())}).depth;
        const float zb = cam25.project(Vec3{0.0f, 0.0f, laneZCoord(b, series.size())}).depth;
        return za < zb;
    });
    for (std::size_t idx : order) {
        renderStageLane(fb, cam25, series[idx], laneZCoord(idx, series.size()), pal);
    }
}

} // namespace nuski::holo
