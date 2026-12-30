// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/holo/drafting_3d.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numeric>
#include <utility>
#include <vector>

namespace nuski::holo {

namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kTwoPi = 6.28318530717958647692f;
constexpr std::size_t kParamRings = 64u;
constexpr std::size_t kParamSides = 20u;
constexpr std::size_t kParamStride = kParamSides + 1u;

// 16-entry marching-squares segment lookup table (edge pairs 0..3, terminated by -1).
// Edge numbering: 0 = top(c00-c10), 1 = right(c10-c11), 2 = bottom(c01-c11), 3 = left(c00-c01).
// Bit mask: bit0 = c00, bit1 = c10, bit2 = c11, bit3 = c01.
constexpr std::array<std::array<std::int8_t, 5>, 16> kMsTable{{
    {{-1, -1, -1, -1, -1}}, // 0
    {{3, 0, -1, -1, -1}},   // 1
    {{0, 1, -1, -1, -1}},   // 2
    {{3, 1, -1, -1, -1}},   // 3
    {{1, 2, -1, -1, -1}},   // 4
    {{3, 2, 0, 1, -1}},     // 5 (saddle)
    {{0, 2, -1, -1, -1}},   // 6
    {{3, 2, -1, -1, -1}},   // 7
    {{2, 3, -1, -1, -1}},   // 8
    {{0, 2, -1, -1, -1}},   // 9
    {{0, 3, 1, 2, -1}},     // 10 (saddle)
    {{1, 2, -1, -1, -1}},   // 11
    {{1, 3, -1, -1, -1}},   // 12
    {{0, 1, -1, -1, -1}},   // 13
    {{3, 0, -1, -1, -1}},   // 14
    {{-1, -1, -1, -1, -1}}, // 15
}};

unsigned clampToDim(float v, unsigned limit) noexcept {
    if (!std::isfinite(v) || v <= 0.0f) {
        return 0u;
    }
    const auto limF = static_cast<float>(limit);
    return (v >= limF) ? limit : static_cast<unsigned>(v);
}

std::uint8_t clampShiftCh(std::uint8_t base, std::uint8_t target, int maxDelta) noexcept {
    const int lo = std::max(0, static_cast<int>(base) - maxDelta);
    const int hi = std::min(255, static_cast<int>(base) + maxDelta);
    return static_cast<std::uint8_t>(std::clamp(static_cast<int>(target), lo, hi));
}

Rgb8 clampPaperShift(Rgb8 paper, Rgb8 target, int maxDelta) noexcept {
    return Rgb8{
        clampShiftCh(paper.r, target.r, maxDelta),
        clampShiftCh(paper.g, target.g, maxDelta),
        clampShiftCh(paper.b, target.b, maxDelta),
    };
}

struct TriSpanClip {
    float lo;
    float hi;
};

void clipSpanEdge(float val, float slope, TriSpanClip& span) noexcept {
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
    const float minX = std::min({a.sx, b.sx, c.sx});
    const float maxX = std::max({a.sx, b.sx, c.sx});
    const float minY = std::min({a.sy, b.sy, c.sy});
    const float maxY = std::max({a.sy, b.sy, c.sy});
    if (maxX < 0.0f || minX >= static_cast<float>(fb.width()) ||
        maxY < 0.0f || minY >= static_cast<float>(fb.height())) {
        return out;
    }
    const float inv = 1.0f / det;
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
    TriSpanClip clip{0.0f, static_cast<float>(spanW)};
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

bool validHfDesc(const HoloFb& fb, const HeightfieldDesc& desc) noexcept {
    if (fb.empty() || desc.values == nullptr) {
        return false;
    }
    return desc.rows >= 2u && desc.cols >= 2u;
}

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

struct DraftHfCtx {
    const HeightfieldDesc& desc;
    const DraftingPalette& pal;
    OrthoCam25 cam;
    float lo{};
    float invSpan{1.0f};
    float baseY{};
    float footY{};
    float invMaxDim{1.0f};
    float zMin{-1.5f};
    float zMax{1.5f};
    float dpi{1.0f};
    Vec3 sun{};
};

float hfNorm(const DraftHfCtx& ctx, unsigned r, unsigned c) noexcept {
    const float raw = ctx.desc.values[static_cast<std::size_t>(r) * ctx.desc.cols + c];
    if (!std::isfinite(raw)) {
        return 0.0f;
    }
    return std::clamp((raw - ctx.lo) * ctx.invSpan, 0.0f, 1.0f);
}

Vec3 hfWorld(const DraftHfCtx& ctx, float rF, float cF, float normH) noexcept {
    const float halfCols = 0.5f * static_cast<float>(ctx.desc.cols - 1u);
    const float halfRows = 0.5f * static_cast<float>(ctx.desc.rows - 1u);
    const float wx = (cF - halfCols) * ctx.invMaxDim * 1.92f;
    const float wz = (rF - halfRows) * ctx.invMaxDim * 1.92f;
    return Vec3{wx, ctx.baseY + normH * ctx.desc.heightScale, wz};
}

ProjectedPt hfProj(const DraftHfCtx& ctx, unsigned r, unsigned c, float yLift = 0.0f) noexcept {
    Vec3 w = hfWorld(ctx, static_cast<float>(r), static_cast<float>(c), hfNorm(ctx, r, c));
    w.y += yLift;
    return ctx.cam.project(w);
}

DraftHfCtx makeDraftHfCtx(const HoloFb& fb, const OrbitCamera& cam,
                          const HeightfieldDesc& desc, const DraftingPalette& pal,
                          float dpiScale) noexcept {
    float lo = 0.0f;
    float invSpan = 1.0f;
    resolveHeightRange(desc, lo, invSpan);
    const unsigned maxDim = std::max(desc.rows, desc.cols);
    const float baseY = -desc.heightScale * 0.30f;
    const OrthoCam25 cam25 =
        OrthoCam25::fromOrbit(cam, static_cast<float>(fb.width()), static_cast<float>(fb.height()));
    DraftHfCtx ctx{
        desc, pal, cam25, lo, invSpan, baseY, baseY - 0.22f,
        1.0f / static_cast<float>(maxDim - 1u), -1.5f, 1.5f,
        std::clamp(dpiScale, 0.75f, 4.0f),
        normalized(Vec3{-0.55f, 0.70f, -0.45f}),
    };
    const float rMax = static_cast<float>(desc.rows - 1u);
    const float cMax = static_cast<float>(desc.cols - 1u);
    const std::array<Vec3, 4> corners{{
        hfWorld(ctx, 0.0f, 0.0f, 0.0f), hfWorld(ctx, 0.0f, cMax, 1.0f),
        hfWorld(ctx, rMax, 0.0f, 0.0f), hfWorld(ctx, rMax, cMax, 1.0f),
    }};
    ctx.zMin = cam25.project(corners[0]).depth;
    ctx.zMax = ctx.zMin;
    for (Vec3 pt : corners) {
        const float d = cam25.project(pt).depth;
        ctx.zMin = std::min(ctx.zMin, d);
        ctx.zMax = std::max(ctx.zMax, d);
    }
    return ctx;
}

Rgb8 hfPaperHillshade(const DraftHfCtx& ctx, unsigned r, unsigned c) noexcept {
    const unsigned cL = (c > 0u) ? (c - 1u) : 0u;
    const unsigned cR = std::min(c + 1u, ctx.desc.cols - 1u);
    const unsigned rU = (r > 0u) ? (r - 1u) : 0u;
    const unsigned rD = std::min(r + 1u, ctx.desc.rows - 1u);
    const float dx = hfNorm(ctx, r, cR) - hfNorm(ctx, r, cL);
    const float dz = hfNorm(ctx, rD, c) - hfNorm(ctx, rU, c);
    const Vec3 n = normalized(Vec3{-dx * 3.4f, 1.0f, -dz * 3.4f});
    const float ndl = dot(n, ctx.sun);
    const float neutral = 0.70f;
    const Rgb8 raw = (ndl >= neutral)
                         ? lerpRgb(ctx.pal.paper, ctx.pal.shadeWarm,
                                   std::clamp((ndl - neutral) * 2.4f, 0.0f, 0.85f))
                         : lerpRgb(ctx.pal.paper, ctx.pal.shadeCool,
                                   std::clamp((neutral - ndl) * 1.1f, 0.0f, 0.85f));
    return clampPaperShift(ctx.pal.paper, raw, 30);
}

struct HfGridCache {
    unsigned gRows{};
    unsigned gCols{};
    unsigned stride{1u};
    std::vector<ProjectedPt> proj;
    std::vector<float> norm;

    ProjectedPt projAt(unsigned gr, unsigned gc) const noexcept {
        return proj[static_cast<std::size_t>(gr) * gCols + gc];
    }

    float normAt(unsigned gr, unsigned gc) const noexcept {
        return norm[static_cast<std::size_t>(gr) * gCols + gc];
    }
};

HfGridCache buildHfGridCache(const DraftHfCtx& ctx, unsigned stride) {
    const unsigned gRows = ((ctx.desc.rows - 1u) / stride) + 1u;
    const unsigned gCols = ((ctx.desc.cols - 1u) / stride) + 1u;
    HfGridCache cache{gRows, gCols, stride, {}, {}};
    cache.proj.resize(static_cast<std::size_t>(gRows) * gCols);
    cache.norm.resize(static_cast<std::size_t>(gRows) * gCols);
    for (unsigned gr = 0u; gr < gRows; ++gr) {
        const unsigned r = gr * stride;
        const std::size_t rowOff = static_cast<std::size_t>(gr) * gCols;
        for (unsigned gc = 0u; gc < gCols; ++gc) {
            const unsigned c = gc * stride;
            const float h = hfNorm(ctx, r, c);
            cache.norm[rowOff + gc] = h;
            cache.proj[rowOff + gc] =
                ctx.cam.project(hfWorld(ctx, static_cast<float>(r), static_cast<float>(c), h));
        }
    }
    return cache;
}

void rasterHfPaperSurface(HoloFb& fb, const DraftHfCtx& ctx, const HfGridCache& cache) {
    for (unsigned gr = 0u; gr + 1u < cache.gRows; ++gr) {
        const unsigned r = gr * cache.stride;
        for (unsigned gc = 0u; gc + 1u < cache.gCols; ++gc) {
            const ProjectedPt p00 = cache.projAt(gr, gc);
            const ProjectedPt p01 = cache.projAt(gr, gc + 1u);
            const ProjectedPt p10 = cache.projAt(gr + 1u, gc);
            const ProjectedPt p11 = cache.projAt(gr + 1u, gc + 1u);
            const Rgb8 shade = hfPaperHillshade(ctx, r, gc * cache.stride);
            rasterZTri(fb, p00, p01, p11, shade);
            rasterZTri(fb, p00, p11, p10, shade);
        }
    }
}

void rasterSkirtWallZ(HoloFb& fb, const DraftHfCtx& ctx, const HfGridCache& cache,
                      bool alongRow, unsigned fixedG, unsigned endG, Rgb8 fill) {
    for (unsigned k = 0u; k < endG; ++k) {
        const unsigned gr0 = alongRow ? fixedG : k;
        const unsigned gc0 = alongRow ? k : fixedG;
        const unsigned gr1 = alongRow ? fixedG : (k + 1u);
        const unsigned gc1 = alongRow ? (k + 1u) : fixedG;
        const ProjectedPt t0 = cache.projAt(gr0, gc0);
        const ProjectedPt t1 = cache.projAt(gr1, gc1);
        Vec3 w0 = hfWorld(ctx, static_cast<float>(gr0 * cache.stride),
                          static_cast<float>(gc0 * cache.stride), 0.0f);
        Vec3 w1 = hfWorld(ctx, static_cast<float>(gr1 * cache.stride),
                          static_cast<float>(gc1 * cache.stride), 0.0f);
        w0.y = ctx.footY;
        w1.y = ctx.footY;
        const ProjectedPt b0 = ctx.cam.project(w0);
        const ProjectedPt b1 = ctx.cam.project(w1);
        rasterZTri(fb, t0, t1, b1, fill);
        rasterZTri(fb, t0, b1, b0, fill);
    }
}

void hatchSkirtWall(HoloFb& fb, const DraftHfCtx& ctx, const HfGridCache& cache,
                    bool alongRow, unsigned fixedG, unsigned endG) {
    std::vector<float> poly;
    poly.reserve((endG + 4u) * 2u);
    for (unsigned k = 0u; k <= endG; ++k) {
        const ProjectedPt pt = cache.projAt(alongRow ? fixedG : k, alongRow ? k : fixedG);
        poly.push_back(pt.sx);
        poly.push_back(pt.sy);
    }
    const unsigned rEnd = (alongRow ? fixedG : endG) * cache.stride;
    const unsigned cEnd = (alongRow ? endG : fixedG) * cache.stride;
    const unsigned rBeg = (alongRow ? fixedG : 0u) * cache.stride;
    const unsigned cBeg = (alongRow ? 0u : fixedG) * cache.stride;
    Vec3 wEnd = hfWorld(ctx, static_cast<float>(rEnd), static_cast<float>(cEnd), 0.0f);
    Vec3 wBeg = hfWorld(ctx, static_cast<float>(rBeg), static_cast<float>(cBeg), 0.0f);
    wEnd.y = ctx.footY;
    wBeg.y = ctx.footY;
    const ProjectedPt bEnd = ctx.cam.project(wEnd);
    const ProjectedPt bBeg = ctx.cam.project(wBeg);
    poly.push_back(bEnd.sx);
    poly.push_back(bEnd.sy);
    poly.push_back(bBeg.sx);
    poly.push_back(bBeg.sy);
    fillHatchPoly(fb, poly, HatchStyle::Diag45, 4.8f * ctx.dpi, ctx.pal.inkMuted, 0.30f, ctx.dpi);
    penPolylineAA(fb, poly, ctx.pal.inkSecondary, PenNib::Fine, 0.82f, true, ctx.dpi);
}

void processFrontSkirts(HoloFb& fb, const DraftHfCtx& ctx, const HfGridCache& cache,
                        bool hatchPass) {
    const unsigned rEndG = cache.gRows - 1u;
    const unsigned cEndG = cache.gCols - 1u;
    const float viewX = ctx.cam.sinYaw() * ctx.cam.cosPitch();
    const float viewZ = ctx.cam.cosYaw() * ctx.cam.cosPitch();
    const unsigned frontR = (viewZ >= 0.0f) ? rEndG : 0u;
    const unsigned frontC = (viewX >= 0.0f) ? cEndG : 0u;
    if (!hatchPass) {
        const Rgb8 skirtPaper =
            clampPaperShift(ctx.pal.paper, lerpRgb(ctx.pal.paper, ctx.pal.shadeCool, 0.45f), 22);
        rasterSkirtWallZ(fb, ctx, cache, true, frontR, cEndG, skirtPaper);
        rasterSkirtWallZ(fb, ctx, cache, false, frontC, rEndG, skirtPaper);
        return;
    }
    hatchSkirtWall(fb, ctx, cache, true, frontR, cEndG);
    hatchSkirtWall(fb, ctx, cache, false, frontC, rEndG);
}

void drawHfStructuralRulings(HoloFb& fb, const DraftHfCtx& ctx, const HfGridCache& cache) {
    const unsigned rEndG = cache.gRows - 1u;
    const unsigned cEndG = cache.gCols - 1u;
    const unsigned rStepG = std::max(1u, (ctx.desc.rows - 1u) / 10u / cache.stride);
    const unsigned cStepG = std::max(1u, (ctx.desc.cols - 1u) / 10u / cache.stride);
    const float hw = penHalfWidth(PenNib::Hairline, ctx.dpi);
    for (unsigned gr = 0u; gr <= rEndG; gr += rStepG) {
        for (unsigned gc = 0u; gc < cEndG; ++gc) {
            const ProjectedPt a = cache.projAt(gr, gc);
            const ProjectedPt b = cache.projAt(gr, gc + 1u);
            fb.lineAAZ(a.sx, a.sy, a.depth, b.sx, b.sy, b.depth, ctx.pal.rule, hw, 0.36f, 0.020f,
                       0.0f);
        }
    }
    for (unsigned gc = 0u; gc <= cEndG; gc += cStepG) {
        for (unsigned gr = 0u; gr < rEndG; ++gr) {
            const ProjectedPt a = cache.projAt(gr, gc);
            const ProjectedPt b = cache.projAt(gr + 1u, gc);
            fb.lineAAZ(a.sx, a.sy, a.depth, b.sx, b.sy, b.depth, ctx.pal.rule, hw, 0.36f, 0.020f,
                       0.0f);
        }
    }
}

Vec3 msEdgeWorldPt(const DraftHfCtx& ctx, unsigned r, unsigned c, unsigned s,
                   int edge, const std::array<float, 4>& h, float level) noexcept {
    constexpr std::array<std::pair<int, int>, 4> kEndpoints{{{0, 1}, {1, 2}, {3, 2}, {0, 3}}};
    const auto [ia, ib] = kEndpoints[static_cast<std::size_t>(edge)];
    const float denom = h[static_cast<std::size_t>(ib)] - h[static_cast<std::size_t>(ia)];
    const float t = (std::fabs(denom) > 1e-6f)
                        ? std::clamp((level - h[static_cast<std::size_t>(ia)]) / denom, 0.0f, 1.0f)
                        : 0.5f;
    const float sf = static_cast<float>(s);
    const std::array<float, 4> rr{static_cast<float>(r), static_cast<float>(r),
                                  static_cast<float>(r) + sf, static_cast<float>(r) + sf};
    const std::array<float, 4> cc{static_cast<float>(c), static_cast<float>(c) + sf,
                                  static_cast<float>(c) + sf, static_cast<float>(c)};
    const float rInterp = rr[static_cast<std::size_t>(ia)] +
                          (rr[static_cast<std::size_t>(ib)] - rr[static_cast<std::size_t>(ia)]) * t;
    const float cInterp = cc[static_cast<std::size_t>(ia)] +
                          (cc[static_cast<std::size_t>(ib)] - cc[static_cast<std::size_t>(ia)]) * t;
    return hfWorld(ctx, rInterp, cInterp, level);
}

std::array<std::int8_t, 5> resolveMsCellEdges(unsigned mask, float centerVal,
                                              float level) noexcept {
    if (mask == 5u && centerVal < level) {
        return {{3, 0, 1, 2, -1}};
    }
    if (mask == 10u && centerVal < level) {
        return {{0, 1, 2, 3, -1}};
    }
    return kMsTable[mask & 15u];
}

void drawHfContourCell(HoloFb& fb, const DraftHfCtx& ctx, unsigned r, unsigned c, unsigned s,
                       const std::array<float, 4>& h, float level, Rgb8 baseInk, float hw) {
    const unsigned mask = (h[0] >= level ? 1u : 0u) | (h[1] >= level ? 2u : 0u) |
                          (h[2] >= level ? 4u : 0u) | (h[3] >= level ? 8u : 0u);
    if (mask == 0u || mask == 15u) {
        return;
    }
    const float center = 0.25f * (h[0] + h[1] + h[2] + h[3]);
    const auto edges = resolveMsCellEdges(mask, center, level);
    for (std::size_t k = 0; k + 1u < 4u && edges[k] >= 0; k += 2u) {
        const ProjectedPt p0 = ctx.cam.project(msEdgeWorldPt(ctx, r, c, s, edges[k], h, level));
        const ProjectedPt p1 =
            ctx.cam.project(msEdgeWorldPt(ctx, r, c, s, edges[k + 1u], h, level));
        const float fade = ctx.cam.depthFade(0.5f * (p0.depth + p1.depth), ctx.zMin, ctx.zMax);
        const Rgb8 ink = lerpRgb(ctx.pal.paper, baseInk, 0.46f + 0.54f * fade);
        fb.lineAAZ(p0.sx, p0.sy, p0.depth, p1.sx, p1.sy, p1.depth, ink, hw, 0.90f, 0.025f, 0.0f);
    }
}

void drawHfContours3D(HoloFb& fb, const DraftHfCtx& ctx, const HfGridCache& cache) {
    const float hwMajor = penHalfWidth(PenNib::Medium, ctx.dpi);
    const float hwMinor = penHalfWidth(PenNib::Hairline, ctx.dpi);
    constexpr int kLevels = 9;
    for (unsigned gr = 0u; gr + 1u < cache.gRows; ++gr) {
        const unsigned r = gr * cache.stride;
        for (unsigned gc = 0u; gc + 1u < cache.gCols; ++gc) {
            const std::array<float, 4> h{
                cache.normAt(gr, gc),
                cache.normAt(gr, gc + 1u),
                cache.normAt(gr + 1u, gc + 1u),
                cache.normAt(gr + 1u, gc),
            };
            const float cMin = std::min({h[0], h[1], h[2], h[3]});
            const float cMax = std::max({h[0], h[1], h[2], h[3]});
            const unsigned c = gc * cache.stride;
            for (int lv = 1; lv <= kLevels; ++lv) {
                const float level = static_cast<float>(lv) / static_cast<float>(kLevels + 1);
                if (level >= cMin && level <= cMax) {
                    const bool major = (lv % 3) == 0;
                    drawHfContourCell(fb, ctx, r, c, cache.stride, h, level,
                                      major ? ctx.pal.ink : ctx.pal.inkSecondary,
                                      major ? hwMajor : hwMinor);
                }
            }
        }
    }
}

void strokeHfTransectLine(HoloFb& fb, const DraftHfCtx& ctx, bool isRow, unsigned idx) {
    const unsigned count = isRow ? ctx.desc.cols : ctx.desc.rows;
    const float hw = penHalfWidth(PenNib::Heavy, ctx.dpi);
    ProjectedPt prev = isRow ? hfProj(ctx, idx, 0u, 0.008f) : hfProj(ctx, 0u, idx, 0.008f);
    for (unsigned k = 1u; k < count; ++k) {
        const ProjectedPt cur = isRow ? hfProj(ctx, idx, k, 0.008f) : hfProj(ctx, k, idx, 0.008f);
        fb.lineAAZ(prev.sx, prev.sy, prev.depth, cur.sx, cur.sy, cur.depth, ctx.pal.accent, hw,
                   0.96f, 0.030f, 0.0f);
        prev = cur;
    }
}

bool validTransectIndex(int idx, unsigned limit) noexcept {
    return idx >= 0 && static_cast<unsigned>(idx) < limit;
}

void drawHfTransectMarker(HoloFb& fb, const DraftHfCtx& ctx, unsigned r, unsigned c) {
    const ProjectedPt hit = hfProj(ctx, r, c, 0.012f);
    const int hx = static_cast<int>(std::lround(hit.sx));
    const int hy = static_cast<int>(std::lround(hit.sy));
    if (hx < 0 || hy < 0 || hx >= static_cast<int>(fb.width()) ||
        hy >= static_cast<int>(fb.height())) {
        return;
    }
    if (hit.depth + 0.035f >= fb.zAt(static_cast<unsigned>(hx), static_cast<unsigned>(hy))) {
        penMarker(fb, hit.sx, hit.sy, 3.6f * ctx.dpi, MarkerShape::HollowCircle, ctx.pal.accent,
                  ctx.pal.paper, 1.0f, ctx.dpi);
    }
}

void drawHfDraftingTransects(HoloFb& fb, const DraftHfCtx& ctx) {
    const bool hasRow = validTransectIndex(ctx.desc.transectRow, ctx.desc.rows);
    const bool hasCol = validTransectIndex(ctx.desc.transectCol, ctx.desc.cols);
    if (hasRow) {
        strokeHfTransectLine(fb, ctx, true, static_cast<unsigned>(ctx.desc.transectRow));
    }
    if (hasCol) {
        strokeHfTransectLine(fb, ctx, false, static_cast<unsigned>(ctx.desc.transectCol));
    }
    if (hasRow || hasCol) {
        const unsigned r =
            hasRow ? static_cast<unsigned>(ctx.desc.transectRow) : (ctx.desc.rows / 2u);
        const unsigned c =
            hasCol ? static_cast<unsigned>(ctx.desc.transectCol) : (ctx.desc.cols / 2u);
        drawHfTransectMarker(fb, ctx, r, c);
    }
}

void drawHfBasePlinthPen(HoloFb& fb, const DraftHfCtx& ctx) {
    const float rMax = static_cast<float>(ctx.desc.rows - 1u);
    const float cMax = static_cast<float>(ctx.desc.cols - 1u);
    const std::array<Vec3, 4> corners{{
        {0.0f, 0.0f, 0.0f}, {0.0f, cMax, 0.0f}, {rMax, cMax, 0.0f}, {rMax, 0.0f, 0.0f},
    }};
    std::array<float, 8> xy{};
    for (std::size_t i = 0; i < 4u; ++i) {
        Vec3 w = hfWorld(ctx, corners[i].x, corners[i].y, 0.0f);
        w.y = ctx.footY;
        const ProjectedPt p = ctx.cam.project(w);
        xy[i * 2u] = p.sx;
        xy[i * 2u + 1u] = p.sy;
    }
    penPolylineAA(fb, xy, ctx.pal.rule, PenNib::Hairline, 0.50f, true, ctx.dpi);
}

struct RidgePt {
    float sx{};
    float topY{};
    float botY{};
    float depth{};
};

std::vector<RidgePt> buildRidgeRowPts(const DraftHfCtx& ctx, unsigned row) {
    const unsigned step = std::max(1u, (ctx.desc.cols - 1u) / 140u);
    std::vector<RidgePt> pts;
    pts.reserve(ctx.desc.cols / step + 2u);
    for (unsigned c = 0u; c < ctx.desc.cols; c += step) {
        const ProjectedPt top = hfProj(ctx, row, c);
        const ProjectedPt bot =
            ctx.cam.project(hfWorld(ctx, static_cast<float>(row), static_cast<float>(c), 0.0f));
        pts.push_back(RidgePt{top.sx, top.sy, bot.sy, top.depth});
    }
    if (((ctx.desc.cols - 1u) % step) != 0u) {
        const unsigned last = ctx.desc.cols - 1u;
        const ProjectedPt top = hfProj(ctx, row, last);
        const ProjectedPt bot =
            ctx.cam.project(hfWorld(ctx, static_cast<float>(row), static_cast<float>(last), 0.0f));
        pts.push_back(RidgePt{top.sx, top.sy, bot.sy, top.depth});
    }
    if (pts.size() >= 2u && pts.front().sx > pts.back().sx) {
        std::reverse(pts.begin(), pts.end());
    }
    return pts;
}

float sampleHorizonAt(const std::vector<float>& horizonMinY, float sx) noexcept {
    if (horizonMinY.empty() || !std::isfinite(sx)) {
        return 0.0f;
    }
    const int idx = std::clamp(static_cast<int>(std::lround(sx)), 0,
                               static_cast<int>(horizonMinY.size()) - 1);
    return horizonMinY[static_cast<std::size_t>(idx)];
}

void collectVisibleRidgeSeg(const std::vector<float>& horizonMinY, RidgePt a, RidgePt b,
                            std::vector<std::array<float, 4>>& outSegs) {
    const float ha = sampleHorizonAt(horizonMinY, a.sx);
    const float hb = sampleHorizonAt(horizonMinY, b.sx);
    const float da = ha - a.topY;
    const float db = hb - b.topY;
    if (da < -0.35f && db < -0.35f) {
        return;
    }
    if (da >= -0.35f && db >= -0.35f) {
        outSegs.push_back({a.sx, a.topY, b.sx, b.topY});
        return;
    }
    const float denom = da - db;
    const float t = (std::fabs(denom) > 1e-5f) ? std::clamp(da / denom, 0.0f, 1.0f) : 0.5f;
    const float cx = a.sx + (b.sx - a.sx) * t;
    const float cy = a.topY + (b.topY - a.topY) * t;
    if (da >= -0.35f) {
        outSegs.push_back({a.sx, a.topY, cx, cy});
    } else {
        outSegs.push_back({cx, cy, b.sx, b.topY});
    }
}

void fillRidgePaperSpan(HoloFb& fb, std::vector<float>& horizonMinY,
                        RidgePt a, RidgePt b, Rgb8 paper) noexcept {
    if (b.sx < a.sx) {
        std::swap(a, b);
    }
    const int iw = static_cast<int>(fb.width());
    const int ih = static_cast<int>(fb.height());
    const int x0 = std::max(0, static_cast<int>(std::ceil(a.sx)));
    const int x1 = std::min(iw - 1, static_cast<int>(std::floor(b.sx)));
    const float invDx = 1.0f / std::max(b.sx - a.sx, 1e-4f);
    const auto hf = static_cast<float>(ih);
    for (int x = x0; x <= x1; ++x) {
        const float t = std::clamp((static_cast<float>(x) - a.sx) * invDx, 0.0f, 1.0f);
        const float topY = a.topY + (b.topY - a.topY) * t;
        const float botY = a.botY + (b.botY - a.botY) * t;
        float& hSlot = horizonMinY[static_cast<std::size_t>(x)];
        const float curtainBot = (hSlot < hf) ? (hSlot - 0.85f) : botY;
        if (topY < hSlot) {
            const int yStart = std::clamp(static_cast<int>(std::ceil(topY)), 0, ih);
            const int yEnd = std::clamp(static_cast<int>(std::floor(curtainBot)), -1, ih - 1);
            for (int y = yStart; y <= yEnd; ++y) {
                fb.setPx(static_cast<unsigned>(x), static_cast<unsigned>(y),
                         paper.r, paper.g, paper.b, 255u);
            }
            hSlot = topY;
        }
    }
}

void renderSingleRidgeRow(HoloFb& fb, const DraftHfCtx& ctx, std::vector<float>& horizonMinY,
                          unsigned row, std::size_t orderIdx) {
    const std::vector<RidgePt> pts = buildRidgeRowPts(ctx, row);
    if (pts.size() < 2u) {
        return;
    }
    std::vector<std::array<float, 4>> visSegs;
    visSegs.reserve(pts.size());
    for (std::size_t i = 0; i + 1u < pts.size(); ++i) {
        collectVisibleRidgeSeg(horizonMinY, pts[i], pts[i + 1u], visSegs);
    }
    for (std::size_t i = 0; i + 1u < pts.size(); ++i) {
        fillRidgePaperSpan(fb, horizonMinY, pts[i], pts[i + 1u], ctx.pal.paper);
    }
    const bool isTransect =
        ctx.desc.transectRow >= 0 && static_cast<unsigned>(ctx.desc.transectRow) == row;
    const bool isMajor = (orderIdx == 0u) || ((orderIdx % 5u) == 0u);
    const float midDepth = pts[pts.size() / 2u].depth;
    const float fade = ctx.cam.depthFade(midDepth, ctx.zMin, ctx.zMax);
    const Rgb8 ink = isTransect ? ctx.pal.accent
                                : lerpRgb(ctx.pal.paper, ctx.pal.ink, 0.52f + 0.48f * fade);
    const PenNib nib = isTransect ? PenNib::Heavy : (isMajor ? PenNib::Medium : PenNib::Fine);
    for (const auto& s : visSegs) {
        penLineAA(fb, s[0], s[1], s[2], s[3], ink, nib, 0.94f, ctx.dpi);
    }
}

// --- Parametric & Indexed Hidden-Line 3D Mesh ---

Vec3 knotSpine(float u) noexcept {
    const float r = 0.91f + 0.43f * std::cos(3.0f * u);
    return Vec3{r * std::cos(2.0f * u), r * std::sin(2.0f * u), 0.50f * std::sin(3.0f * u)};
}

Vec3 trefoilPos(float u, float v) noexcept {
    const Vec3 tan = normalized(sub(knotSpine(u + 0.001f), knotSpine(u - 0.001f)));
    const Vec3 side = normalized(cross(tan, Vec3{0.0f, 0.0f, 1.0f}));
    const float a = kTwoPi * v;
    const Vec3 ring =
        scale(add(scale(side, std::cos(a)), scale(cross(tan, side), std::sin(a))), 0.29f);
    return add(knotSpine(u), ring);
}

Vec3 torusPos(float u, float v) noexcept {
    const float sv = std::sin(kTwoPi * v);
    const float cv = std::cos(kTwoPi * v);
    return Vec3{(1.0f + 0.47f * cv) * std::cos(u), (1.0f + 0.47f * cv) * std::sin(u), 0.47f * sv};
}

Vec3 mobiusPos(float u, float v) noexcept {
    const float w = (v * 2.0f - 1.0f) * 0.64f;
    const float r = 1.0f + w * std::cos(u * 0.5f);
    return Vec3{r * std::cos(u), r * std::sin(u), w * std::sin(u * 0.5f)};
}

Vec3 kleinPos(float u, float v) noexcept {
    const float sh = std::sin(u * 0.5f);
    const float ch = std::cos(u * 0.5f);
    const float sv = std::sin(kTwoPi * v);
    const float s2v = std::sin(2.0f * kTwoPi * v);
    const float r = 1.15f + ch * sv - sh * s2v * 0.5f;
    return Vec3{r * std::cos(u) * 0.72f, r * std::sin(u) * 0.72f,
                (sh * sv + ch * s2v * 0.5f) * 0.72f};
}

Vec3 hyperboloidPos(float u, float v) noexcept {
    const float z = (v * 2.0f - 1.0f) * 1.18f;
    const float r = std::sqrt(0.42f + z * z * 0.62f);
    const float twist = u + z * 0.55f;
    return Vec3{r * std::cos(twist) * 0.96f, z * 0.96f, r * std::sin(twist) * 0.96f};
}

Vec3 spherePos(float u, float v, float phase) noexcept {
    const float phi = (v - 0.5f) * kPi;
    const float cp = std::cos(phi);
    const Vec3 p{cp * std::cos(u) * 1.12f, std::sin(phi) * 1.12f, cp * std::sin(u) * 1.12f};
    const float h1 = std::sin(p.x * 3.0f + phase) * std::cos(p.y * 3.0f - phase * 0.7f);
    const float h2 = std::sin(p.z * 5.0f + phase * 1.4f) * std::cos(p.x * 4.0f + p.y * 4.0f);
    return scale(p, 1.0f + 0.14f * h1 + 0.08f * h2);
}

Vec3 evalParamSurface(ParametricMesh mesh, float u, float v, float phase) noexcept {
    switch (mesh) {
    case ParametricMesh::Trefoil:
        return trefoilPos(u, v);
    case ParametricMesh::Torus:
        return torusPos(u, v);
    case ParametricMesh::Mobius:
        return mobiusPos(u, v);
    case ParametricMesh::Klein:
        return kleinPos(u, v);
    case ParametricMesh::Hyperboloid:
        return hyperboloidPos(u, v);
    default:
        return spherePos(u, v, phase);
    }
}

Vec3 camSpacePos(const OrthoCam25& cam, Vec3 p) noexcept {
    const float rx = p.x * cam.cosYaw() - p.z * cam.sinYaw();
    const float rz = p.x * cam.sinYaw() + p.z * cam.cosYaw();
    return Vec3{rx, p.y * cam.cosPitch() - rz * cam.sinPitch(),
                p.y * cam.sinPitch() + rz * cam.cosPitch()};
}

struct TriMeta {
    Vec3 norm{};
    Vec3 view{};
    bool valid{false};
};

struct EdgeAdjRec {
    std::uint32_t v0{};
    std::uint32_t v1{};
    std::uint32_t tri{};
    std::uint8_t fwd{};
    std::uint8_t uvRule{};
};

bool edgeKeyLess(const EdgeAdjRec& a, const EdgeAdjRec& b) noexcept {
    return (a.v0 != b.v0) ? (a.v0 < b.v0) : (a.v1 < b.v1);
}

void pushTriEdge(std::vector<EdgeAdjRec>& out, std::uint32_t a, std::uint32_t b,
                 std::uint32_t triIdx, bool uvRule) {
    if (a == b) {
        return;
    }
    const bool fwd = a < b;
    out.push_back(EdgeAdjRec{fwd ? a : b, fwd ? b : a, triIdx,
                             static_cast<std::uint8_t>(fwd ? 1u : 0u),
                             static_cast<std::uint8_t>(uvRule ? 1u : 0u)});
}

bool validTriIdx(std::uint32_t i0, std::uint32_t i1, std::uint32_t i2,
                 std::size_t nVerts) noexcept {
    return i0 < nVerts && i1 < nVerts && i2 < nVerts;
}

void rasterDraftMeshPass1(HoloFb& fb, std::span<const Vec3> camVerts,
                          std::span<const ProjectedPt> proj,
                          std::span<const std::uint32_t> indices,
                          std::span<const std::uint8_t> triUvMask,
                          const OrthoCam25& cam, const DraftingPalette& pal,
                          std::vector<TriMeta>& outTris, std::vector<EdgeAdjRec>& outEdges) {
    const Vec3 light = normalized(Vec3{-0.55f, 0.68f, 0.48f});
    const std::size_t nTris = indices.size() / 3u;
    outTris.assign(nTris, TriMeta{});
    outEdges.clear();
    outEdges.reserve(nTris * 3u);
    fb.clearZBuf(false);
    for (std::size_t t = 0; t < nTris; ++t) {
        const std::uint32_t i0 = indices[t * 3u];
        const std::uint32_t i1 = indices[t * 3u + 1u];
        const std::uint32_t i2 = indices[t * 3u + 2u];
        if (!validTriIdx(i0, i1, i2, camVerts.size())) {
            continue;
        }
        const Vec3 n = normalized(cross(sub(camVerts[i1], camVerts[i0]),
                                        sub(camVerts[i2], camVerts[i0])));
        const Vec3 ctr = scale(add(add(camVerts[i0], camVerts[i1]), camVerts[i2]), 1.0f / 3.0f);
        const Vec3 view = normalized(Vec3{-ctr.x, -ctr.y, cam.perspD() - ctr.z});
        outTris[t] = TriMeta{n, view, length(n) > 0.5f};
        const float ndl = std::fabs(dot(n, light));
        const Rgb8 raw = lerpRgb(pal.paper, pal.shadeCool, (1.0f - ndl) * 0.72f);
        rasterZTri(fb, proj[i0], proj[i1], proj[i2], clampPaperShift(pal.paper, raw, 25));
        const std::uint8_t mask = (t < triUvMask.size()) ? triUvMask[t] : 0x7u;
        pushTriEdge(outEdges, i0, i1, static_cast<std::uint32_t>(t), (mask & 1u) != 0u);
        pushTriEdge(outEdges, i1, i2, static_cast<std::uint32_t>(t), (mask & 2u) != 0u);
        pushTriEdge(outEdges, i2, i0, static_cast<std::uint32_t>(t), (mask & 4u) != 0u);
    }
}

enum class EdgeClass : std::uint8_t {
    None = 0,
    UvRule = 1,
    Crease = 2,
    Silhouette = 3
};

EdgeClass classifyPairNormals(const TriMeta& ta, const TriMeta& tb, bool sameDir,
                              bool uvRule) noexcept {
    if (!ta.valid || !tb.valid) {
        return uvRule ? EdgeClass::UvRule : EdgeClass::None;
    }
    const Vec3 nb = scale(tb.norm, sameDir ? -1.0f : 1.0f);
    if ((dot(ta.norm, ta.view) * dot(nb, tb.view)) <= 0.0f) {
        return EdgeClass::Silhouette;
    }
    if (dot(ta.norm, nb) < 0.72f) {
        return EdgeClass::Crease;
    }
    return uvRule ? EdgeClass::UvRule : EdgeClass::None;
}

void strokeClassifiedEdge(HoloFb& fb, std::span<const ProjectedPt> proj,
                          std::span<const TriMeta> tris,
                          std::span<const EdgeAdjRec> group,
                          const DraftingPalette& pal, Rgb8 featureInk, float dpi) {
    const ProjectedPt& a = proj[group[0].v0];
    const ProjectedPt& b = proj[group[0].v1];
    EdgeClass cls = EdgeClass::Silhouette;
    if (group.size() >= 2u) {
        const bool uv = (group[0].uvRule != 0u) || (group[1].uvRule != 0u);
        cls = classifyPairNormals(tris[group[0].tri], tris[group[1].tri],
                                  group[0].fwd == group[1].fwd, uv);
    }
    if (cls == EdgeClass::Silhouette || cls == EdgeClass::Crease) {
        const Rgb8 ink = (cls == EdgeClass::Crease) ? featureInk : pal.ink;
        fb.lineAAZ(a.sx, a.sy, a.depth, b.sx, b.sy, b.depth, ink,
                   penHalfWidth(PenNib::Medium, dpi), 0.94f, 0.045f, 0.0f);
    } else if (cls == EdgeClass::UvRule) {
        fb.lineAAZ(a.sx, a.sy, a.depth, b.sx, b.sy, b.depth, pal.inkMuted,
                   penHalfWidth(PenNib::Hairline, dpi), 0.40f, 0.024f, 0.0f);
    }
}

bool projBounds2D(const OrthoCam25& base, std::span<const Vec3> verts,
                  float& minX, float& maxX, float& minY, float& maxY) noexcept {
    minX = std::numeric_limits<float>::infinity();
    maxX = -std::numeric_limits<float>::infinity();
    minY = std::numeric_limits<float>::infinity();
    maxY = -std::numeric_limits<float>::infinity();
    for (const Vec3& v : verts) {
        const ProjectedPt p = base.project(v);
        if (std::isfinite(p.sx) && std::isfinite(p.sy)) {
            minX = std::min(minX, p.sx);
            maxX = std::max(maxX, p.sx);
            minY = std::min(minY, p.sy);
            maxY = std::max(maxY, p.sy);
        }
    }
    return std::isfinite(maxX - minX) && std::isfinite(maxY - minY);
}

OrthoCam25 fitCamToVerts(const OrthoCam25& base, std::span<const Vec3> verts,
                         float fbW, float fbH, float fovScale = 1.0f) noexcept {
    float minX = 0.0f, maxX = 0.0f, minY = 0.0f, maxY = 0.0f;
    if (verts.empty() || !projBounds2D(base, verts, minX, maxX, minY, maxY)) {
        return base;
    }
    const float spanX = maxX - minX;
    const float spanY = maxY - minY;
    if (spanX < 1e-3f && spanY < 1e-3f) {
        return base;
    }
    const float target = 0.84f * std::min(fbW, fbH) * std::clamp(fovScale, 0.25f, 4.0f);
    const float k = target / std::max(spanX, spanY);
    const float newCx = base.cx() + (base.cx() - 0.5f * (minX + maxX)) * k;
    const float newCy = base.cy() + (base.cy() - 0.5f * (minY + maxY)) * k;
    if (!std::isfinite(newCx) || !std::isfinite(newCy)) {
        return base;
    }
    return OrthoCam25(base.yaw(), base.pitch(), newCx, newCy, base.scale() * k, base.perspD());
}

void renderHiddenLineMeshCore(HoloFb& fb, std::span<const Vec3> verts,
                              std::span<const std::uint32_t> indices,
                              std::span<const std::uint8_t> triUvMask,
                              const OrbitCamera& cam, const DraftingPalette& pal,
                              Rgb8 featureInk, float dpiScale, bool autoFit = false) {
    if (fb.empty() || verts.empty() || indices.size() < 3u) {
        return;
    }
    const float dpi = std::clamp(dpiScale, 0.75f, 4.0f);
    const float wf = static_cast<float>(fb.width());
    const float hf = static_cast<float>(fb.height());
    const OrthoCam25 base25 = OrthoCam25::fromOrbit(cam, wf, hf);
    const OrthoCam25 cam25 = autoFit ? fitCamToVerts(base25, verts, wf, hf, cam.fovScale) : base25;
    std::vector<Vec3> camVerts(verts.size());
    std::vector<ProjectedPt> proj(verts.size());
    for (std::size_t i = 0; i < verts.size(); ++i) {
        camVerts[i] = camSpacePos(cam25, verts[i]);
        proj[i] = cam25.project(verts[i]);
    }
    std::vector<TriMeta> tris;
    std::vector<EdgeAdjRec> edges;
    rasterDraftMeshPass1(fb, camVerts, proj, indices, triUvMask, cam25, pal, tris, edges);
    std::sort(edges.begin(), edges.end(), edgeKeyLess);
    std::size_t idx = 0u;
    while (idx < edges.size()) {
        std::size_t end = idx + 1u;
        while (end < edges.size() && edges[end].v0 == edges[idx].v0 &&
               edges[end].v1 == edges[idx].v1) {
            ++end;
        }
        strokeClassifiedEdge(fb, proj, tris,
                             std::span<const EdgeAdjRec>(edges.data() + idx, end - idx),
                             pal, featureInk, dpi);
        idx = end;
    }
}

bool isClosedVSurface(ParametricMesh mesh) noexcept {
    return mesh == ParametricMesh::Trefoil || mesh == ParametricMesh::Torus ||
           mesh == ParametricMesh::Klein;
}

void buildParamGridTopo(bool closedU, bool closedV, std::vector<std::uint32_t>& outIdx,
                        std::vector<std::uint8_t>& outUv) {
    outIdx.reserve(kParamRings * kParamSides * 6u);
    outUv.reserve(kParamRings * kParamSides * 2u);
    for (std::size_t i = 0; i < kParamRings; ++i) {
        const std::size_t iNext = (closedU && (i + 1u == kParamRings)) ? 0u : (i + 1u);
        for (std::size_t j = 0; j < kParamSides; ++j) {
            const std::size_t jNext = (closedV && (j + 1u == kParamSides)) ? 0u : (j + 1u);
            const auto a0 = static_cast<std::uint32_t>(i * kParamStride + j);
            const auto a1 = static_cast<std::uint32_t>(i * kParamStride + jNext);
            const auto b0 = static_cast<std::uint32_t>(iNext * kParamStride + j);
            const auto b1 = static_cast<std::uint32_t>(iNext * kParamStride + jNext);
            outIdx.insert(outIdx.end(), {a0, b0, b1, a0, b1, a1});
            outUv.push_back(static_cast<std::uint8_t>(((j & 1u) == 0u) ? 1u : 0u));
            outUv.push_back(static_cast<std::uint8_t>(((i % 3u) == 0u) ? 4u : 0u));
        }
    }
}

void renderParamSurfaceDrafting(HoloFb& fb, ParametricMesh mesh, const OrbitCamera& cam,
                                float timeSec, const DraftingPalette& pal, float dpiScale) {
    const float phase = std::isfinite(timeSec) ? (timeSec * 1.6f) : 0.0f;
    std::vector<Vec3> verts;
    verts.reserve((kParamRings + 1u) * kParamStride);
    for (std::size_t i = 0; i <= kParamRings; ++i) {
        const float u = kTwoPi * static_cast<float>(i) / static_cast<float>(kParamRings);
        for (std::size_t j = 0; j <= kParamSides; ++j) {
            const float v = static_cast<float>(j) / static_cast<float>(kParamSides);
            verts.push_back(evalParamSurface(mesh, u, v, phase));
        }
    }
    std::vector<std::uint32_t> indices;
    std::vector<std::uint8_t> uvMask;
    buildParamGridTopo(mesh != ParametricMesh::Mobius, isClosedVSurface(mesh), indices, uvMask);
    renderHiddenLineMeshCore(fb, verts, indices, uvMask, cam, pal, pal.ink, dpiScale, true);
}

Vec3 lorenzStepRk4(Vec3 p, float dt) noexcept {
    const auto f = [](Vec3 q) noexcept {
        return Vec3{10.0f * (q.y - q.x), q.x * (28.0f - q.z) - q.y, q.x * q.y - 2.666667f * q.z};
    };
    const Vec3 k1 = f(p);
    const Vec3 k2 = f(add(p, scale(k1, 0.5f * dt)));
    const Vec3 k3 = f(add(p, scale(k2, 0.5f * dt)));
    const Vec3 k4 = f(add(p, scale(k3, dt)));
    return scale(add(add(k1, scale(add(k2, k3), 2.0f)), k4), dt / 6.0f);
}

const std::vector<Vec3>& cachedLorenzPts() {
    static const std::vector<Vec3> kPts = [] {
        std::vector<Vec3> pts;
        pts.reserve(2400u);
        Vec3 p{1.0f, 1.0f, 1.0f};
        for (int step = 0; step < 2800; ++step) {
            p = add(p, lorenzStepRk4(p, 0.007f));
            if (step >= 400) {
                pts.push_back(Vec3{p.x * 0.062f, (p.z - 25.0f) * 0.062f, p.y * 0.062f});
            }
        }
        return pts;
    }();
    return kPts;
}

void renderLorenzDrafting(HoloFb& fb, const OrbitCamera& cam, float timeSec,
                          const DraftingPalette& pal, float dpi) {
    const float wf = static_cast<float>(fb.width());
    const float hf = static_cast<float>(fb.height());
    const std::vector<Vec3>& curve = cachedLorenzPts();
    const OrthoCam25 cam25 =
        fitCamToVerts(OrthoCam25::fromOrbit(cam, wf, hf), curve, wf, hf, cam.fovScale);
    const ProjectedPt origin = cam25.project(Vec3{0.0f, 0.0f, 0.0f});
    for (Vec3 axis : {Vec3{1.3f, 0.0f, 0.0f}, Vec3{0.0f, 1.3f, 0.0f}, Vec3{0.0f, 0.0f, 1.3f}}) {
        const ProjectedPt tip = cam25.project(axis);
        penLineAA(fb, origin.sx, origin.sy, tip.sx, tip.sy, pal.rule, PenNib::Hairline, 0.65f, dpi);
    }
    const std::size_t n = curve.size();
    const std::size_t head =
        (std::isfinite(timeSec) && timeSec > 0.0f)
            ? (static_cast<std::size_t>(std::fmod(timeSec * 120.0f, static_cast<float>(n))) % n)
            : 0u;
    ProjectedPt prev = cam25.project(curve[0]);
    for (std::size_t i = 1u; i < n; ++i) {
        const ProjectedPt cur = cam25.project(curve[i]);
        const bool lead = ((head + n - i) % n) < 80u;
        penLineAA(fb, prev.sx, prev.sy, cur.sx, cur.sy, lead ? pal.accent : pal.ink,
                  lead ? PenNib::Medium : PenNib::Hairline, lead ? 0.92f : 0.58f, dpi);
        prev = cur;
    }
    const ProjectedPt hp = cam25.project(curve[head]);
    penMarker(fb, hp.sx, hp.sy, 3.4f * dpi, MarkerShape::HollowCircle, pal.accent, pal.paper, 1.0f,
              dpi);
}

Vec3 helixWorldPt(float frac, float strand, float spin) noexcept {
    const float ang = frac * kTwoPi * 2.2f + strand * kPi + spin;
    return Vec3{0.72f * std::cos(ang), (frac - 0.5f) * 2.25f, 0.72f * std::sin(ang)};
}

void renderHelixDrafting(HoloFb& fb, const OrbitCamera& cam, float timeSec,
                         const DraftingPalette& pal, float dpi) {
    const float wf = static_cast<float>(fb.width());
    const float hf = static_cast<float>(fb.height());
    const float spin = std::isfinite(timeSec) ? (timeSec * 0.75f) : 0.0f;
    std::array<Vec3, 8> bounds{{
        {-0.72f, -1.125f, -0.72f}, {0.72f, -1.125f, -0.72f},
        {-0.72f, 1.125f, -0.72f},  {0.72f, 1.125f, -0.72f},
        {-0.72f, -1.125f, 0.72f},  {0.72f, -1.125f, 0.72f},
        {-0.72f, 1.125f, 0.72f},   {0.72f, 1.125f, 0.72f},
    }};
    const OrthoCam25 cam25 =
        fitCamToVerts(OrthoCam25::fromOrbit(cam, wf, hf), bounds, wf, hf, cam.fovScale);
    for (int i = 0; i < 18; ++i) {
        const float f = (static_cast<float>(i) + 0.5f) / 18.0f;
        const ProjectedPt pa = cam25.project(helixWorldPt(f, 0.0f, spin));
        const ProjectedPt pb = cam25.project(helixWorldPt(f, 1.0f, spin));
        penLineAA(fb, pa.sx, pa.sy, pb.sx, pb.sy, pal.inkMuted, PenNib::Fine, 0.72f, dpi);
    }
    const std::array<std::pair<float, Rgb8>, 2> strands{{{0.0f, pal.ink}, {1.0f, pal.accent}}};
    for (const auto& [strand, col] : strands) {
        std::vector<float> xy;
        xy.reserve(146u);
        for (int k = 0; k <= 72; ++k) {
            const ProjectedPt p =
                cam25.project(helixWorldPt(static_cast<float>(k) / 72.0f, strand, spin));
            xy.push_back(p.sx);
            xy.push_back(p.sy);
        }
        penPolylineAA(fb, xy, pal.paper, PenNib::Heavy, 0.90f, false, dpi * 1.3f);
        penPolylineAA(fb, xy, col, PenNib::Medium, 0.95f, false, dpi);
    }
}

// --- 2.5D Drafting Stage ---

void drawDraftingFloorGrid3D(HoloFb& fb, const OrthoCam25& cam, Vec3 h,
                             float zMin, float zMax, Rgb8 ruleRgb, float dpi) {
    constexpr int kDivs = 6;
    for (int i = 0; i <= kDivs; ++i) {
        const float f = static_cast<float>(i) / static_cast<float>(kDivs);
        const float x = -h.x + 2.0f * h.x * f;
        const float z = -h.z + 2.0f * h.z * f;
        const ProjectedPt xa = cam.project(Vec3{x, -h.y, -h.z});
        const ProjectedPt xb = cam.project(Vec3{x, -h.y, h.z});
        const float fx = cam.depthFade(0.5f * (xa.depth + xb.depth), zMin, zMax);
        penLineAA(fb, xa.sx, xa.sy, xb.sx, xb.sy, ruleRgb, PenNib::Hairline, 0.65f * fx, dpi);
        const ProjectedPt za = cam.project(Vec3{-h.x, -h.y, z});
        const ProjectedPt zb = cam.project(Vec3{h.x, -h.y, z});
        const float fz = cam.depthFade(0.5f * (za.depth + zb.depth), zMin, zMax);
        penLineAA(fb, za.sx, za.sy, zb.sx, zb.sy, ruleRgb, PenNib::Hairline, 0.65f * fz, dpi);
    }
}

void drawDraftingCage3D(HoloFb& fb, const OrthoCam25& cam, Vec3 h,
                        const DraftingPalette& pal, float dpi) {
    const std::array<Vec3, 8> raw{{
        {-h.x, -h.y, -h.z}, {h.x, -h.y, -h.z}, {h.x, -h.y, h.z}, {-h.x, -h.y, h.z},
        {-h.x, h.y, -h.z},  {h.x, h.y, -h.z},  {h.x, h.y, h.z},  {-h.x, h.y, h.z},
    }};
    std::array<ProjectedPt, 8> proj{};
    float zMin = std::numeric_limits<float>::infinity();
    float zMax = -std::numeric_limits<float>::infinity();
    for (std::size_t i = 0; i < 8u; ++i) {
        proj[i] = cam.project(raw[i]);
        zMin = std::min(zMin, proj[i].depth);
        zMax = std::max(zMax, proj[i].depth);
    }
    drawDraftingFloorGrid3D(fb, cam, h, zMin, zMax, pal.rule, dpi);
    constexpr std::array<std::pair<std::size_t, std::size_t>, 12> kEdges{{
        {0, 1}, {1, 2}, {2, 3}, {3, 0}, {4, 5}, {5, 6},
        {6, 7}, {7, 4}, {0, 4}, {1, 5}, {2, 6}, {3, 7},
    }};
    for (const auto& [i0, i1] : kEdges) {
        const float fade = cam.depthFade(0.5f * (proj[i0].depth + proj[i1].depth), zMin, zMax);
        penLineAA(fb, proj[i0].sx, proj[i0].sy, proj[i1].sx, proj[i1].sy, pal.inkMuted,
                  PenNib::Hairline, 0.62f * fade, dpi);
    }
}

void resolveSeriesRange(std::span<const float> y, float& outLo, float& outInvSpan) noexcept {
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

float stageLaneZ(std::size_t index, std::size_t count) noexcept {
    if (count <= 1u) {
        return 0.0f;
    }
    return -0.78f + 1.56f * (static_cast<float>(index) / static_cast<float>(count - 1u));
}

Rgb8 resolveStageInk(Rgb8 candidate, std::size_t idx, const DraftingPalette& pal) noexcept {
    const int sum = static_cast<int>(candidate.r) + candidate.g + candidate.b;
    if (sum > 0 && sum <= 520) {
        return candidate;
    }
    return pal.seriesInks[idx % pal.seriesInks.size()];
}

float sampleStageLaneY(std::span<const float> y, std::size_t step, std::size_t segs,
                       float lo, float invSpan) noexcept {
    const std::size_t idx = (segs <= 1u) ? 0u : (step * (y.size() - 1u) / (segs - 1u));
    const float raw = y[idx];
    const float norm = (invSpan > 0.0f && std::isfinite(raw))
                           ? std::clamp((raw - lo) * invSpan, 0.0f, 1.0f)
                           : 0.5f;
    return -0.54f + norm * 1.02f;
}

void renderDraftingStageLane(HoloFb& fb, const OrthoCam25& cam, const StageSeries& s,
                             std::size_t seriesIdx, float zLane, const DraftingPalette& pal,
                             float dpi) {
    if (s.y.empty()) {
        return;
    }
    float lo = 0.0f;
    float invSpan = 0.0f;
    resolveSeriesRange(s.y, lo, invSpan);
    const std::size_t segs = std::clamp<std::size_t>(s.y.size(), 2u, 160u);
    const Rgb8 seriesInk = resolveStageInk(s.color, seriesIdx, pal);
    const Rgb8 curtainRgb = lerpRgb(pal.paper, seriesInk, 0.07f);
    std::vector<float> crestXY;
    crestXY.reserve(segs * 2u);
    ProjectedPt prevTop{};
    ProjectedPt prevBot{};
    ProjectedPt peakPt{};
    float peakWy = -1e9f;
    for (std::size_t k = 0u; k < segs; ++k) {
        const float f = static_cast<float>(k) / static_cast<float>(segs - 1u);
        const float wx = -1.08f + 2.16f * f;
        const float wy = sampleStageLaneY(s.y, k, segs, lo, invSpan);
        const ProjectedPt curTop = cam.project(Vec3{wx, wy, zLane});
        const ProjectedPt curBot = cam.project(Vec3{wx, -0.54f, zLane});
        crestXY.push_back(curTop.sx);
        crestXY.push_back(curTop.sy);
        if (k > 0u) {
            fb.fillTriangle(prevTop.sx, prevTop.sy, curTop.sx, curTop.sy, curBot.sx, curBot.sy,
                            curtainRgb, 1.0f);
            fb.fillTriangle(prevTop.sx, prevTop.sy, curBot.sx, curBot.sy, prevBot.sx, prevBot.sy,
                            curtainRgb, 1.0f);
            penLineAA(fb, prevBot.sx, prevBot.sy, curBot.sx, curBot.sy, pal.rule, PenNib::Hairline,
                      0.70f, dpi);
        }
        if (wy > peakWy) {
            peakWy = wy;
            peakPt = curTop;
        }
        prevTop = curTop;
        prevBot = curBot;
    }
    penPolylineAA(fb, crestXY, seriesInk, PenNib::Medium, 0.96f, false, dpi);
    penMarker(fb, peakPt.sx, peakPt.sy, 3.3f * dpi, MarkerShape::HollowCircle, seriesInk,
              pal.paper, 1.0f, dpi);
}

// --- Monograph Planet & Ring System ---

struct PlanetGeom {
    float cx{};
    float cy{};
    float rEq{};
    float rPol{};
};

PlanetGeom makeDraftPlanetGeom(const HoloFb& fb, const OrbitCamera& cam,
                               const PlanetDesc& desc) noexcept {
    const float wf = static_cast<float>(fb.width());
    const float hf = static_cast<float>(fb.height());
    const float dist = std::max(1.2f, cam.distance);
    const float rEq = std::max(
        6.0f, std::min(wf, hf) * std::clamp(desc.radiusScale, 0.05f, 0.49f) *
                  std::clamp(cam.fovScale, 0.25f, 4.0f) * (3.1f / dist));
    const float rPol = desc.banded ? (rEq * 0.90f) : rEq;
    return PlanetGeom{wf * 0.5f + cam.panX, hf * 0.5f + cam.panY, rEq, rPol};
}

Vec3 cleanSunDir(Vec3 raw) noexcept {
    const Vec3 s = normalized(raw);
    return (length(s) >= 0.5f) ? s : normalized(Vec3{0.58f, 0.34f, 0.74f});
}

constexpr float kInvSqrt2 = 0.70710678118654752440f;

float centeredDiagDist(float coord, float spacing) noexcept {
    float f = coord / spacing;
    f -= std::floor(f);
    return std::min(f, 1.0f - f) * spacing;
}

void applyLunarCopperplatePixel(HoloFb& fb, unsigned x, unsigned y, float ndotl,
                                float cov, float spacing, float hw,
                                const DraftingPalette& pal) noexcept {
    const float lit = std::clamp(ndotl * 0.5f + 0.5f, 0.0f, 1.0f);
    const Rgb8 base = clampPaperShift(
        pal.paper, lerpRgb(pal.paper, pal.shadeCool, (1.0f - lit) * 0.52f), 28);
    fb.blendOver(x, y, base, cov);
    if (ndotl > 0.04f) {
        return;
    }
    const float fx = static_cast<float>(x) + 0.5f;
    const float fy = static_cast<float>(y) + 0.5f;
    const float d45 = centeredDiagDist((fx + fy) * kInvSqrt2, spacing);
    if (d45 <= hw + 0.5f) {
        const float ramp = std::clamp((0.04f - ndotl) * 2.5f, 0.0f, 1.0f);
        const float a = cov * (0.08f + 0.22f * ramp) * std::clamp(hw + 0.5f - d45, 0.0f, 1.0f);
        fb.blendOver(x, y, pal.inkSecondary, a);
    }
    if (ndotl < -0.25f) {
        const float d135 = centeredDiagDist((fx - fy) * kInvSqrt2, spacing);
        if (d135 <= hw + 0.5f) {
            const float ramp = std::clamp((-0.25f - ndotl) * 2.0f, 0.0f, 1.0f);
            const float a = cov * (0.08f + 0.20f * ramp) * std::clamp(hw + 0.5f - d135, 0.0f, 1.0f);
            fb.blendOver(x, y, pal.ink, a);
        }
    }
}

void fillPlanetPaperDisc(HoloFb& fb, const PlanetGeom& g, const PlanetDesc& desc,
                         Vec3 sun, const DraftingPalette& pal, float dpi) {
    const unsigned x0 = clampToDim(std::floor(g.cx - g.rEq - 1.5f), fb.width());
    const unsigned x1 = clampToDim(std::ceil(g.cx + g.rEq + 1.5f), fb.width());
    const unsigned y0 = clampToDim(std::floor(g.cy - g.rPol - 1.5f), fb.height());
    const unsigned y1 = clampToDim(std::ceil(g.cy + g.rPol + 1.5f), fb.height());
    const float invRx = 1.0f / g.rEq;
    const float invRy = 1.0f / g.rPol;
    const float edgeScale = std::min(g.rEq, g.rPol);
    const Vec3 nwLight = normalized(Vec3{-0.52f, 0.58f, 0.62f});
    const float spacing = 4.2f * dpi;
    const float hw = penHalfWidth(PenNib::Hairline, dpi);
    for (unsigned y = y0; y < y1; ++y) {
        const float ny = (static_cast<float>(y) + 0.5f - g.cy) * invRy;
        if (ny * ny > 1.08f) {
            continue;
        }
        for (unsigned x = x0; x < x1; ++x) {
            const float nx = (static_cast<float>(x) + 0.5f - g.cx) * invRx;
            const float r2 = nx * nx + ny * ny;
            const float cov = std::clamp((1.0f - std::sqrt(r2)) * edgeScale + 0.5f, 0.0f, 1.0f);
            if (cov <= 0.01f) {
                continue;
            }
            const float nz = std::sqrt(std::max(0.0f, 1.0f - std::min(r2, 1.0f)));
            if (desc.craters) {
                const float ndotl = nx * sun.x - ny * sun.y + nz * sun.z;
                applyLunarCopperplatePixel(fb, x, y, ndotl, cov, spacing, hw, pal);
                continue;
            }
            const float ndl = std::clamp(nx * nwLight.x - ny * nwLight.y + nz * nwLight.z, 0.0f, 1.0f);
            const float belt = desc.banded ? (0.03f * (0.5f + 0.5f * std::sin(ny * 16.0f))) : 0.0f;
            const Rgb8 col = clampPaperShift(
                pal.paper, lerpRgb(pal.paper, pal.shadeCool, (1.0f - ndl) * 0.60f + belt), 24);
            fb.blendOver(x, y, col, cov);
        }
    }
}

void drawPlanetTerminatorHatch(HoloFb& fb, const PlanetGeom& g, Vec3 sun,
                               bool hatchFill, const DraftingPalette& pal, float dpi) {
    const float sunXY = std::hypot(sun.x, sun.y);
    std::vector<float> poly;
    if (sunXY < 1e-4f) {
        if (!hatchFill || sun.z >= 0.0f) {
            return;
        }
        poly.reserve(130u);
        for (int k = 0; k < 64; ++k) {
            const float a = kTwoPi * static_cast<float>(k) / 64.0f;
            poly.push_back(g.cx + std::cos(a) * g.rEq);
            poly.push_back(g.cy - std::sin(a) * g.rPol);
        }
        fillHatchPoly(fb, poly, HatchStyle::Diag45, 4.5f * dpi, pal.inkSecondary, 0.26f, dpi);
        return;
    }
    const Vec3 u1{-sun.y / sunXY, sun.x / sunXY, 0.0f};
    const Vec3 u2 = cross(sun, u1);
    const Vec3 darkLimb{-sun.x / sunXY, -sun.y / sunXY, 0.0f};
    std::vector<float> termArc;
    termArc.reserve(66u);
    poly.reserve(130u);
    for (int k = 0; k <= 32; ++k) {
        const float th = kPi * static_cast<float>(k) / 32.0f;
        const Vec3 p = add(scale(u1, std::cos(th)), scale(u2, std::sin(th)));
        const float sx = g.cx + p.x * g.rEq;
        const float sy = g.cy - p.y * g.rPol;
        termArc.push_back(sx);
        termArc.push_back(sy);
        poly.push_back(sx);
        poly.push_back(sy);
    }
    if (hatchFill) {
        for (int k = 1; k < 32; ++k) {
            const float ph = kPi * static_cast<float>(k) / 32.0f;
            const Vec3 lp = add(scale(u1, -std::cos(ph)), scale(darkLimb, std::sin(ph)));
            poly.push_back(g.cx + lp.x * g.rEq);
            poly.push_back(g.cy - lp.y * g.rPol);
        }
        fillHatchPoly(fb, poly, HatchStyle::Diag45, 4.5f * dpi, pal.inkSecondary, 0.26f, dpi);
    }
    penPolylineDashedAA(fb, termArc, pal.inkMuted, PenNib::Hairline, DashPattern::dashShort(),
                        0.70f, false, dpi);
}

Vec3 planetSphereRot(float latRad, float lonRad, float yaw, float pitch, float tilt) noexcept {
    const float cl = std::cos(latRad);
    const float x0 = cl * std::sin(lonRad + yaw);
    const float y0 = std::sin(latRad);
    const float z0 = cl * std::cos(lonRad + yaw);
    const float cp = std::cos(pitch);
    const float sp = std::sin(pitch);
    const float y1 = y0 * cp - z0 * sp;
    const float z1 = y0 * sp + z0 * cp;
    const float ct = std::cos(tilt);
    const float st = std::sin(tilt);
    return Vec3{x0 * ct - y1 * st, x0 * st + y1 * ct, z1};
}

void strokeSphereArc(HoloFb& fb, const PlanetGeom& g, std::span<const Vec3> spherePts,
                     Rgb8 ink, float alpha, float dpi) {
    std::vector<float> seg;
    seg.reserve(spherePts.size() * 2u);
    for (Vec3 p : spherePts) {
        if (p.z >= 0.02f) {
            seg.push_back(g.cx + p.x * g.rEq);
            seg.push_back(g.cy - p.y * g.rPol);
        } else if (seg.size() >= 4u) {
            penPolylineDashedAA(fb, seg, ink, PenNib::Hairline, DashPattern::dashShort(), alpha,
                                false, dpi);
            seg.clear();
        } else {
            seg.clear();
        }
    }
    if (seg.size() >= 4u) {
        penPolylineDashedAA(fb, seg, ink, PenNib::Hairline, DashPattern::dashShort(), alpha, false,
                            dpi);
    }
}

void strokeCraterRim(HoloFb& fb, const PlanetGeom& g, Vec3 center, float angRad,
                     Vec3 sun, const DraftingPalette& pal, float dpi) {
    if (center.z <= 0.08f) {
        return;
    }
    const Vec3 ref = (std::fabs(center.y) < 0.9f) ? Vec3{0.0f, 1.0f, 0.0f} : Vec3{1.0f, 0.0f, 0.0f};
    const Vec3 t1 = normalized(cross(ref, center));
    const Vec3 t2 = cross(center, t1);
    const float cA = std::cos(angRad);
    const float sA = std::sin(angRad);
    constexpr int kSegs = 24;
    std::array<Vec3, kSegs + 1> rim{};
    for (int i = 0; i <= kSegs; ++i) {
        const float th = kTwoPi * static_cast<float>(i) / static_cast<float>(kSegs);
        const Vec3 dir = add(scale(t1, std::cos(th)), scale(t2, std::sin(th)));
        rim[static_cast<std::size_t>(i)] = normalized(add(scale(center, cA), scale(dir, sA)));
    }
    for (int i = 0; i < kSegs; ++i) {
        const Vec3 a = rim[static_cast<std::size_t>(i)];
        const Vec3 b = rim[static_cast<std::size_t>(i + 1)];
        if (a.z < 0.01f || b.z < 0.01f) {
            continue;
        }
        const Vec3 midOut = normalized(sub(scale(add(a, b), 0.5f), center));
        const bool innerShadow = dot(midOut, sun) < -0.10f;
        const Rgb8 ink = innerShadow ? pal.inkMuted : pal.inkSecondary;
        const float alpha = innerShadow ? 0.34f : 0.62f;
        penLineAA(fb, g.cx + a.x * g.rEq, g.cy - a.y * g.rPol,
                  g.cx + b.x * g.rEq, g.cy - b.y * g.rPol, ink, PenNib::Hairline, alpha, dpi);
    }
}

void drawPlanetGraticuleAndFeatures(HoloFb& fb, const PlanetGeom& g, const OrbitCamera& cam,
                                    const PlanetDesc& desc, Vec3 sun,
                                    const DraftingPalette& pal, float dpi) {
    const float pitch = std::clamp(cam.pitch, -1.25f, 1.25f);
    std::array<Vec3, 49> pts{};
    for (int lat = -60; lat <= 60; lat += 30) {
        const float latR = static_cast<float>(lat) * (kPi / 180.0f);
        for (std::size_t i = 0; i < pts.size(); ++i) {
            const float lonR = -kPi + kTwoPi * static_cast<float>(i) / 48.0f;
            pts[i] = planetSphereRot(latR, lonR, cam.yaw, pitch, desc.axialTiltRad);
        }
        strokeSphereArc(fb, g, pts, pal.inkMuted, (lat == 0) ? 0.56f : 0.38f, dpi);
    }
    for (int lon = -150; lon <= 180; lon += 30) {
        const float lonR = static_cast<float>(lon) * (kPi / 180.0f);
        for (std::size_t i = 0; i < pts.size(); ++i) {
            const float latR = -1.42f + 2.84f * static_cast<float>(i) / 48.0f;
            pts[i] = planetSphereRot(latR, lonR, cam.yaw, pitch, desc.axialTiltRad);
        }
        strokeSphereArc(fb, g, pts, pal.inkMuted, 0.36f, dpi);
    }
    if (desc.craters) {
        constexpr std::array<std::array<float, 3>, 6> kCr{{
            {0.35f, -0.25f, 0.11f}, {-0.22f, 0.30f, 0.09f}, {0.15f, 0.55f, 0.08f},
            {-0.45f, -0.35f, 0.07f}, {0.50f, 0.18f, 0.08f}, {-0.10f, -0.65f, 0.09f},
        }};
        for (const auto& c : kCr) {
            const Vec3 p = planetSphereRot(c[0], c[1], cam.yaw, pitch, desc.axialTiltRad);
            strokeCraterRim(fb, g, p, c[2], sun, pal, dpi);
        }
    }
}

void drawPlanetOuterLimb(HoloFb& fb, const PlanetGeom& g, Rgb8 ink, float dpi) {
    if (std::fabs(g.rEq - g.rPol) < 0.25f) {
        penRingAA(fb, g.cx, g.cy, g.rEq, ink, PenNib::Medium, 0.96f, dpi);
        return;
    }
    std::array<float, 144> limb{};
    for (std::size_t i = 0; i < 72u; ++i) {
        const float a = kTwoPi * static_cast<float>(i) / 72.0f;
        limb[i * 2u] = g.cx + std::cos(a) * g.rEq;
        limb[i * 2u + 1u] = g.cy - std::sin(a) * g.rPol;
    }
    penPolylineAA(fb, limb, ink, PenNib::Medium, 0.96f, true, dpi);
}

Vec3 ringPtWorld(float rad, float ang, float sinTilt, float cosTilt) noexcept {
    const float x0 = rad * std::cos(ang);
    const float z0 = rad * std::sin(ang);
    return Vec3{x0 * cosTilt, x0 * sinTilt, z0};
}

bool ringInShadow(Vec3 p, Vec3 sun) noexcept {
    const float t = dot(p, sun);
    if (t >= 0.0f) {
        return false;
    }
    const Vec3 closest = sub(p, scale(sun, t));
    return dot(closest, closest) < 0.96f;
}

constexpr std::size_t kRingSteps = 64u;

struct RingTrigLut {
    std::array<float, kRingSteps + 1u> c{};
    std::array<float, kRingSteps + 1u> s{};
};

RingTrigLut makeRingTrigLut() noexcept {
    RingTrigLut lut{};
    for (std::size_t i = 0u; i < kRingSteps; ++i) {
        const float a = kTwoPi * static_cast<float>(i) / static_cast<float>(kRingSteps);
        lut.c[i] = std::cos(a);
        lut.s[i] = std::sin(a);
    }
    lut.c[kRingSteps] = lut.c[0];
    lut.s[kRingSteps] = lut.s[0];
    return lut;
}

void flushRingRun(HoloFb& fb, std::vector<float>& run, Rgb8 ink, PenNib nib,
                  float alpha, float dpi) {
    if (run.size() >= 4u) {
        penPolylineAA(fb, run, ink, nib, alpha, false, dpi);
    }
    run.clear();
}

void strokeDraftingRingHalf(HoloFb& fb, const OrthoCam25& cam, const RingTrigLut& lut,
                            float rad, float sinT, float cosT, Vec3 sun, bool front,
                            Rgb8 ink, PenNib nib, float alpha, float dpi,
                            std::vector<float>& run) {
    run.clear();
    const Vec3 wp0{rad * lut.c[0] * cosT, rad * lut.c[0] * sinT, rad * lut.s[0]};
    ProjectedPt prev = cam.project(wp0);
    bool runShadow = false;
    for (std::size_t s = 1u; s <= kRingSteps; ++s) {
        const float x0 = rad * lut.c[s];
        const Vec3 wp{x0 * cosT, x0 * sinT, rad * lut.s[s]};
        const ProjectedPt cur = cam.project(wp);
        const bool isFront = (prev.depth + cur.depth) * 0.5f >= 0.0f;
        if (isFront != front) {
            flushRingRun(fb, run, ink, nib, runShadow ? (alpha * 0.35f) : alpha, dpi);
        } else {
            const bool sh = ringInShadow(wp, sun);
            if (!run.empty() && sh != runShadow) {
                flushRingRun(fb, run, ink, nib, runShadow ? (alpha * 0.35f) : alpha, dpi);
            }
            if (run.empty()) {
                runShadow = sh;
                run.push_back(prev.sx);
                run.push_back(prev.sy);
            }
            run.push_back(cur.sx);
            run.push_back(cur.sy);
        }
        prev = cur;
    }
    flushRingRun(fb, run, ink, nib, runShadow ? (alpha * 0.35f) : alpha, dpi);
}

struct RingBandStyle {
    Rgb8 ink{};
    PenNib nib{PenNib::Hairline};
    float alpha{};
    bool visible{false};
};

RingBandStyle evalRingBandStyle(const RingSample& rs, float laserRadiusNorm,
                                const DraftingPalette& pal) noexcept {
    if (rs.radiusNorm <= 0.1f) {
        return {};
    }
    const float op = std::max(std::clamp(1.0f - rs.transparency, 0.0f, 1.0f),
                              std::clamp(rs.opticalDepth / 2.0f, 0.0f, 1.0f));
    const bool isLaser =
        laserRadiusNorm > 0.0f && std::fabs(rs.radiusNorm - laserRadiusNorm) < 0.032f;
    if (isLaser) {
        return {pal.accent, PenNib::Medium, 0.94f, true};
    }
    if (op < 0.12f) {
        return {};
    }
    const PenNib nib = (op > 0.62f) ? PenNib::Fine : PenNib::Hairline;
    return {lerpRgb(pal.inkSecondary, pal.ink, op), nib,
            std::clamp(0.14f + 0.72f * op, 0.14f, 0.86f), true};
}

void drawDraftingRingPass(HoloFb& fb, const OrthoCam25& cam, const PlanetDesc& planet,
                          std::span<const RingSample> rings, float laserRadiusNorm,
                          const DraftingPalette& pal, Vec3 sun, bool front, float dpi) {
    if (rings.empty()) {
        return;
    }
    const RingTrigLut lut = makeRingTrigLut();
    std::vector<float> run;
    run.reserve((kRingSteps + 1u) * 2u);
    const float sinT = std::sin(planet.axialTiltRad);
    const float cosT = std::cos(planet.axialTiltRad);
    const std::size_t n = rings.size();
    const std::size_t bands = std::min<std::size_t>(n, 56u);
    for (std::size_t b = 0; b < bands; ++b) {
        const std::size_t idx = (bands <= 1u) ? 0u : (b * (n - 1u) / (bands - 1u));
        const RingBandStyle st = evalRingBandStyle(rings[idx], laserRadiusNorm, pal);
        if (st.visible) {
            strokeDraftingRingHalf(fb, cam, lut, rings[idx].radiusNorm, sinT, cosT, sun, front,
                                   st.ink, st.nib, st.alpha, dpi, run);
        }
    }
}

void drawDraftingOccultationLaser(HoloFb& fb, const OrthoCam25& cam, const PlanetDesc& planet,
                                  float laserRadiusNorm, const DraftingPalette& pal, float dpi) {
    if (laserRadiusNorm <= 0.0f) {
        return;
    }
    const float sinT = std::sin(planet.axialTiltRad);
    const float cosT = std::cos(planet.axialTiltRad);
    const Vec3 hitW = ringPtWorld(laserRadiusNorm, 0.42f, sinT, cosT);
    const ProjectedPt hit = cam.project(hitW);
    const ProjectedPt src = cam.project(add(hitW, Vec3{0.85f, 1.35f, 0.25f}));
    const ProjectedPt dst = cam.project(add(hitW, Vec3{-0.65f, -1.05f, -0.20f}));
    penLineAA(fb, src.sx, src.sy, hit.sx, hit.sy, pal.accent, PenNib::Heavy, 0.95f, dpi);
    const std::array<float, 4> outRay{hit.sx, hit.sy, dst.sx, dst.sy};
    penPolylineDashedAA(fb, outRay, pal.accent, PenNib::Fine, DashPattern::dashShort(), 0.72f,
                        false, dpi);
    penRingAA(fb, hit.sx, hit.sy, 8.2f * dpi, pal.accent, PenNib::Hairline, 0.68f, dpi);
    penMarker(fb, hit.sx, hit.sy, 3.8f * dpi, MarkerShape::HollowCircle, pal.accent, pal.paper,
              1.0f, dpi);
}

} // namespace

void renderHeightfieldDrafting3D(HoloFb& fb, const OrbitCamera& cam,
                                 const HeightfieldDesc& desc,
                                 const DraftingPalette& pal,
                                 float dpiScale) {
    if (!validHfDesc(fb, desc)) {
        return;
    }
    const DraftHfCtx ctx = makeDraftHfCtx(fb, cam, desc, pal, dpiScale);
    const unsigned maxDim = std::max(desc.rows, desc.cols);
    const unsigned stride = (maxDim > 180u) ? 3u : ((maxDim > 96u) ? 2u : 1u);
    const HfGridCache cache = buildHfGridCache(ctx, stride);
    if (!desc.drawSkirt) {
        drawHfBasePlinthPen(fb, ctx);
    }
    fb.clearZBuf(false);
    rasterHfPaperSurface(fb, ctx, cache);
    if (desc.drawSkirt) {
        processFrontSkirts(fb, ctx, cache, false);
    }
    drawHfStructuralRulings(fb, ctx, cache);
    if (desc.drawContours) {
        drawHfContours3D(fb, ctx, cache);
    }
    if (desc.drawSkirt) {
        processFrontSkirts(fb, ctx, cache, true);
    }
    drawHfDraftingTransects(fb, ctx);
}

void renderRidgeRelief3D(HoloFb& fb, const OrbitCamera& cam,
                         const HeightfieldDesc& desc,
                         const DraftingPalette& pal,
                         float dpiScale) {
    if (!validHfDesc(fb, desc)) {
        return;
    }
    const DraftHfCtx ctx = makeDraftHfCtx(fb, cam, desc, pal, dpiScale);
    drawHfBasePlinthPen(fb, ctx);
    const float midC = 0.5f * static_cast<float>(desc.cols - 1u);
    const float z0 = ctx.cam.project(hfWorld(ctx, 0.0f, midC, 0.0f)).depth;
    const float zLast =
        ctx.cam.project(hfWorld(ctx, static_cast<float>(desc.rows - 1u), midC, 0.0f)).depth;
    const bool reverseRows = (zLast >= z0);
    const unsigned step = std::max(1u, (desc.rows - 1u) / 36u);
    std::vector<unsigned> rowOrder;
    rowOrder.reserve(desc.rows / step + 2u);
    for (unsigned r = 0u; r < desc.rows; r += step) {
        rowOrder.push_back(r);
    }
    if (rowOrder.back() != desc.rows - 1u) {
        rowOrder.push_back(desc.rows - 1u);
    }
    if (reverseRows) {
        std::reverse(rowOrder.begin(), rowOrder.end());
    }
    std::vector<float> horizonMinY(fb.width(), static_cast<float>(fb.height()));
    for (std::size_t idx = 0; idx < rowOrder.size(); ++idx) {
        renderSingleRidgeRow(fb, ctx, horizonMinY, rowOrder[idx], idx);
    }
}

void renderMeshDrafting3D(HoloFb& fb, ParametricMesh mesh,
                          const OrbitCamera& cam, float timeSec,
                          const DraftingPalette& pal,
                          float dpiScale) {
    if (fb.empty()) {
        return;
    }
    const float dpi = std::clamp(dpiScale, 0.75f, 4.0f);
    if (mesh == ParametricMesh::Lorenz) {
        renderLorenzDrafting(fb, cam, timeSec, pal, dpi);
    } else if (mesh == ParametricMesh::DoubleHelix) {
        renderHelixDrafting(fb, cam, timeSec, pal, dpi);
    } else {
        renderParamSurfaceDrafting(fb, mesh, cam, timeSec, pal, dpi);
    }
}

void renderIndexedMeshDrafting3D(HoloFb& fb, std::span<const Vec3> verts,
                                 std::span<const std::uint32_t> indices,
                                 const OrbitCamera& cam,
                                 const DraftingPalette& pal,
                                 Rgb8 accentInk,
                                 float dpiScale) {
    const int sum = static_cast<int>(accentInk.r) + accentInk.g + accentInk.b;
    const Rgb8 creaseInk = (sum > 0 && sum <= 500) ? lerpRgb(pal.ink, accentInk, 0.45f) : pal.ink;
    renderHiddenLineMeshCore(fb, verts, indices, {}, cam, pal, creaseInk, dpiScale);
}

void renderStageDrafting25D(HoloFb& fb, const OrbitCamera& cam,
                            std::span<const StageSeries> series,
                            const DraftingPalette& pal,
                            float dpiScale) {
    if (fb.empty()) {
        return;
    }
    const float dpi = std::clamp(dpiScale, 0.75f, 4.0f);
    const OrthoCam25 cam25 =
        OrthoCam25::fromOrbit(cam, static_cast<float>(fb.width()), static_cast<float>(fb.height()));
    drawDraftingCage3D(fb, cam25, Vec3{1.15f, 0.58f, 0.90f}, pal, dpi);
    if (series.empty()) {
        return;
    }
    std::vector<std::size_t> order(series.size());
    std::iota(order.begin(), order.end(), 0u);
    std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
        const float za = cam25.project(Vec3{0.0f, 0.0f, stageLaneZ(a, series.size())}).depth;
        const float zb = cam25.project(Vec3{0.0f, 0.0f, stageLaneZ(b, series.size())}).depth;
        return za < zb;
    });
    for (std::size_t idx : order) {
        renderDraftingStageLane(fb, cam25, series[idx], idx, stageLaneZ(idx, series.size()), pal,
                                dpi);
    }
}

void renderPlanetDrafting3D(HoloFb& fb, const OrbitCamera& cam,
                            const PlanetDesc& desc,
                            const DraftingPalette& pal,
                            float dpiScale) {
    if (fb.empty()) {
        return;
    }
    const float dpi = std::clamp(dpiScale, 0.75f, 4.0f);
    const PlanetGeom g = makeDraftPlanetGeom(fb, cam, desc);
    const Vec3 sun = cleanSunDir(desc.sunDir);
    fillPlanetPaperDisc(fb, g, desc, sun, pal, dpi);
    drawPlanetTerminatorHatch(fb, g, sun, !desc.craters, pal, dpi);
    drawPlanetGraticuleAndFeatures(fb, g, cam, desc, sun, pal, dpi);
    drawPlanetOuterLimb(fb, g, pal.ink, dpi);
}

void renderRingsDrafting3D(HoloFb& fb, const OrbitCamera& cam,
                           const PlanetDesc& planet,
                           std::span<const RingSample> rings,
                           float laserRadiusNorm,
                           const DraftingPalette& pal,
                           float dpiScale) {
    if (fb.empty()) {
        return;
    }
    const float dpi = std::clamp(dpiScale, 0.75f, 4.0f);
    const PlanetGeom g = makeDraftPlanetGeom(fb, cam, planet);
    const float dist = std::max(1.2f, cam.distance);
    const OrthoCam25 cam25(cam.yaw, std::clamp(cam.pitch, -1.25f, 1.25f), g.cx, g.cy, g.rEq,
                           std::max(2.6f, dist * 1.9f));
    const Vec3 sun = cleanSunDir(planet.sunDir);
    drawDraftingRingPass(fb, cam25, planet, rings, laserRadiusNorm, pal, sun, false, dpi);
    renderPlanetDrafting3D(fb, cam, planet, pal, dpi);
    drawDraftingRingPass(fb, cam25, planet, rings, laserRadiusNorm, pal, sun, true, dpi);
    drawDraftingOccultationLaser(fb, cam25, planet, laserRadiusNorm, pal, dpi);
}

} // namespace nuski::holo
