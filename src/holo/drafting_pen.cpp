// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/holo/drafting.h>

#include "holo_simd.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace nuski::holo {
namespace {

constexpr float kTau = 6.28318530717958647692f;
constexpr float kInvSqrt2 = 0.70710678118654752440f;
constexpr float kTriCos30 = 0.86602540378443864676f;

struct Pt2 {
    float x{};
    float y{};
};

constexpr Rgb8 toRgb8(Color c) noexcept {
    return {c.r, c.g, c.b};
}

constexpr Color toColor(Rgb8 c) noexcept {
    return {c.r, c.g, c.b, 255u};
}

bool isFinitePt2(Pt2 p) noexcept {
    return std::isfinite(p.x) && std::isfinite(p.y);
}

float sanitizeDpi(float dpiScale) noexcept {
    if (!std::isfinite(dpiScale)) return 1.0f;
    return std::clamp(dpiScale, 0.75f, 4.0f);
}

float sanitizeAlpha(float alpha) noexcept {
    if (!std::isfinite(alpha) || alpha <= 0.0f) return 0.0f;
    return std::clamp(alpha, 0.0f, 1.0f);
}

unsigned clampFloorU(float v, unsigned limit) noexcept {
    const float f = std::floor(v);
    if (!std::isfinite(f) || f <= 0.0f) return 0u;
    const float lim = static_cast<float>(limit);
    return f >= lim ? limit : static_cast<unsigned>(f);
}

unsigned clampCeilU(float v, unsigned limit) noexcept {
    const float f = std::ceil(v);
    if (!std::isfinite(f) || f <= 0.0f) return 0u;
    const float lim = static_cast<float>(limit);
    return f >= lim ? limit : static_cast<unsigned>(f);
}

int rgbDistSq(Rgb8 a, Rgb8 b) noexcept {
    const int dr = int(a.r) - int(b.r);
    const int dg = int(a.g) - int(b.g);
    const int db = int(a.b) - int(b.b);
    return dr * dr + dg * dg + db * db;
}

std::size_t closestSeriesIndex(Rgb8 accent, std::span<const Rgb8> base) noexcept {
    std::size_t bestIdx = 0u;
    int bestDist = rgbDistSq(accent, base[0]);
    for (std::size_t i = 1u; i < base.size(); ++i) {
        const int d = rgbDistSq(accent, base[i]);
        if (d < bestDist) {
            bestDist = d;
            bestIdx = i;
        }
    }
    return bestIdx;
}

std::array<Rgb8, 6> buildSeriesInks(Rgb8 accent, Color paperColor) noexcept {
    static constexpr std::array<Rgb8, 6> kBase{{
        {32, 84, 174},  // cobalt
        {172, 46, 52},  // vermilion
        {20, 110, 100}, // verdigris
        {158, 86, 18},  // ochre
        {102, 58, 146}, // plum
        {46, 108, 58},  // pine
    }};
    std::array<Rgb8, 6> out{};
    out[0] = toRgb8(ensureContrast(toColor(accent), paperColor, 4.8));
    const std::size_t skip = closestSeriesIndex(out[0], kBase);
    std::size_t dst = 1u;
    for (std::size_t i = 0u; i < kBase.size() && dst < out.size(); ++i) {
        if (i == skip) continue;
        out[dst++] = toRgb8(ensureContrast(toColor(kBase[i]), paperColor, 4.8));
    }
    return out;
}

// --- Crisp opaque pigment pen rasterizer (box-filtered capsule SDF, zero glow) ---

float penCoverage(float dist, float cutoff, float peak) noexcept {
    return std::clamp(cutoff - dist, 0.0f, peak);
}

void blendPenPx(std::uint8_t* px, Rgb8 ink, float cov, float aScale) noexcept {
    const auto a256 = std::min(static_cast<std::uint32_t>(cov * aScale + 0.5f), 256u);
    if (a256 != 0u) simd::blendPxOver(px, ink, a256);
}

bool clipAxis(float p, float q, float& t0, float& t1) noexcept {
    if (std::abs(p) < 1e-9f) return q >= 0.0f;
    const float r = q / p;
    if (p < 0.0f) {
        if (r > t1) return false;
        t0 = std::max(t0, r);
        return true;
    }
    if (r < t0) return false;
    t1 = std::min(t1, r);
    return true;
}

bool clipSegmentToBox(Pt2& a, Pt2& b, float x0, float y0, float x1, float y1) noexcept {
    const float dx = b.x - a.x;
    const float dy = b.y - a.y;
    float t0 = 0.0f;
    float t1 = 1.0f;
    const bool ok = clipAxis(-dx, a.x - x0, t0, t1) && clipAxis(dx, x1 - a.x, t0, t1) &&
                    clipAxis(-dy, a.y - y0, t0, t1) && clipAxis(dy, y1 - a.y, t0, t1);
    if (!ok) return false;
    const Pt2 na{a.x + dx * t0, a.y + dy * t0};
    const Pt2 nb{a.x + dx * t1, a.y + dy * t1};
    a = na;
    b = nb;
    return true;
}

void strokePenCap(HoloFb& fb, Pt2 c, float hw, Rgb8 ink, float aScale) noexcept {
    const float cutoff = hw + 0.5f;
    const float peak = std::min(1.0f, 2.0f * hw);
    const unsigned x0 = clampFloorU(c.x - cutoff, fb.width());
    const unsigned x1 = clampCeilU(c.x + cutoff, fb.width());
    const unsigned y0 = clampFloorU(c.y - cutoff, fb.height());
    const unsigned y1 = clampCeilU(c.y + cutoff, fb.height());
    std::uint8_t* rgba = fb.pixelsMut().data();
    const std::size_t stride = static_cast<std::size_t>(fb.width()) * 4u;
    for (unsigned y = y0; y < y1; ++y) {
        const float dy = static_cast<float>(y) + 0.5f - c.y;
        std::uint8_t* px = rgba + static_cast<std::size_t>(y) * stride + x0 * 4u;
        for (unsigned x = x0; x < x1; ++x, px += 4u) {
            const float dx = static_cast<float>(x) + 0.5f - c.x;
            const float cov = penCoverage(std::sqrt(dx * dx + dy * dy), cutoff, peak);
            if (cov > 0.0f) blendPenPx(px, ink, cov, aScale);
        }
    }
}

struct PenSeg {
    Pt2 a{};
    Pt2 b{};
    Pt2 dxy{};
    Pt2 n{};
    float invLen2{};
    float cutoff{};
    float peak{};
    float aScale{};
    Rgb8 ink{};

    static PenSeg build(Pt2 a, Pt2 b, float len2, float hw, float aScale, Rgb8 ink) noexcept {
        const Pt2 dxy{b.x - a.x, b.y - a.y};
        const float invLen = 1.0f / std::sqrt(len2);
        return {a, b, dxy, {-dxy.y * invLen, dxy.x * invLen},
                1.0f / len2, hw + 0.5f, std::min(1.0f, 2.0f * hw), aScale, ink};
    }

    float evalCov(Pt2 p, float perpDist) const noexcept {
        if (perpDist >= cutoff) return 0.0f;
        const float t = ((p.x - a.x) * dxy.x + (p.y - a.y) * dxy.y) * invLen2;
        if (t >= 0.0f && t <= 1.0f) return std::min(cutoff - perpDist, peak);
        const float tc = std::clamp(t, 0.0f, 1.0f);
        const float ex = p.x - (a.x + dxy.x * tc);
        const float ey = p.y - (a.y + dxy.y * tc);
        return penCoverage(std::sqrt(ex * ex + ey * ey), cutoff, peak);
    }
};

void rasterPenXColInterior(std::uint8_t* px, std::size_t rowStride, int count,
                           const PenSeg& seg, float d) noexcept {
    for (int i = 0; i < count; ++i, px += rowStride, d += seg.n.y) {
        const float ad = std::abs(d);
        if (ad < seg.cutoff) {
            blendPenPx(px, seg.ink, std::min(seg.cutoff - ad, seg.peak), seg.aScale);
        }
    }
}

void rasterPenXColCap(std::uint8_t* px, std::size_t rowStride, int y0, int y1,
                      float fx, const PenSeg& seg, float d) noexcept {
    for (int y = y0; y <= y1; ++y, px += rowStride, d += seg.n.y) {
        const float cov = seg.evalCov({fx, static_cast<float>(y) + 0.5f}, std::abs(d));
        if (cov > 0.0f) blendPenPx(px, seg.ink, cov, seg.aScale);
    }
}

void rasterPenX(HoloFb& fb, const PenSeg& seg) noexcept {
    Pt2 p0 = seg.a;
    Pt2 p1 = seg.b;
    if (p0.x > p1.x) std::swap(p0, p1);
    const float slope = (p1.y - p0.y) / std::max(p1.x - p0.x, 1e-6f);
    const int xs = std::max(static_cast<int>(std::floor(p0.x - seg.cutoff)), 0);
    const int xe = std::min(static_cast<int>(std::ceil(p1.x + seg.cutoff)),
                            static_cast<int>(fb.width()) - 1);
    const int reach = static_cast<int>(std::ceil(seg.cutoff / std::max(std::abs(seg.n.y), 0.5f))) + 1;
    const int limH = static_cast<int>(fb.height()) - 1;
    const float innerLo = p0.x + seg.cutoff;
    const float innerHi = p1.x - seg.cutoff;
    const std::size_t rowStride = static_cast<std::size_t>(fb.width()) * 4u;
    std::uint8_t* rgba = fb.pixelsMut().data();
    for (int x = xs; x <= xe; ++x) {
        const float fx = static_cast<float>(x) + 0.5f;
        const float cx = std::clamp(fx, p0.x, p1.x);
        const int yc = static_cast<int>(std::floor(p0.y + (cx - p0.x) * slope));
        const int y0 = std::max(yc - reach, 0);
        const int y1 = std::min(yc + reach, limH);
        const float d = (fx - seg.a.x) * seg.n.x + (static_cast<float>(y0) + 0.5f - seg.a.y) * seg.n.y;
        std::uint8_t* px = rgba + static_cast<std::size_t>(y0) * rowStride +
                           static_cast<std::size_t>(x) * 4u;
        if (fx >= innerLo && fx <= innerHi) {
            rasterPenXColInterior(px, rowStride, y1 - y0 + 1, seg, d);
        } else {
            rasterPenXColCap(px, rowStride, y0, y1, fx, seg, d);
        }
    }
}

void rasterPenYRowInterior(std::uint8_t* px, int count, const PenSeg& seg, float d) noexcept {
    for (int i = 0; i < count; ++i, px += 4u, d += seg.n.x) {
        const float ad = std::abs(d);
        if (ad < seg.cutoff) {
            blendPenPx(px, seg.ink, std::min(seg.cutoff - ad, seg.peak), seg.aScale);
        }
    }
}

void rasterPenYRowCap(std::uint8_t* px, int x0, int x1, float fy,
                      const PenSeg& seg, float d) noexcept {
    for (int x = x0; x <= x1; ++x, px += 4u, d += seg.n.x) {
        const float cov = seg.evalCov({static_cast<float>(x) + 0.5f, fy}, std::abs(d));
        if (cov > 0.0f) blendPenPx(px, seg.ink, cov, seg.aScale);
    }
}

void rasterPenY(HoloFb& fb, const PenSeg& seg) noexcept {
    Pt2 p0 = seg.a;
    Pt2 p1 = seg.b;
    if (p0.y > p1.y) std::swap(p0, p1);
    const float slope = (p1.x - p0.x) / std::max(p1.y - p0.y, 1e-6f);
    const int ys = std::max(static_cast<int>(std::floor(p0.y - seg.cutoff)), 0);
    const int ye = std::min(static_cast<int>(std::ceil(p1.y + seg.cutoff)),
                            static_cast<int>(fb.height()) - 1);
    const int reach = static_cast<int>(std::ceil(seg.cutoff / std::max(std::abs(seg.n.x), 0.5f))) + 1;
    const int limW = static_cast<int>(fb.width()) - 1;
    const float innerLo = p0.y + seg.cutoff;
    const float innerHi = p1.y - seg.cutoff;
    const std::size_t rowStride = static_cast<std::size_t>(fb.width()) * 4u;
    std::uint8_t* rgba = fb.pixelsMut().data();
    for (int y = ys; y <= ye; ++y) {
        const float fy = static_cast<float>(y) + 0.5f;
        const float cy = std::clamp(fy, p0.y, p1.y);
        const int xc = static_cast<int>(std::floor(p0.x + (cy - p0.y) * slope));
        const int x0 = std::max(xc - reach, 0);
        const int x1 = std::min(xc + reach, limW);
        const float d = (static_cast<float>(x0) + 0.5f - seg.a.x) * seg.n.x + (fy - seg.a.y) * seg.n.y;
        std::uint8_t* px = rgba + static_cast<std::size_t>(y) * rowStride +
                           static_cast<std::size_t>(x0) * 4u;
        if (fy >= innerLo && fy <= innerHi) {
            rasterPenYRowInterior(px, x1 - x0 + 1, seg, d);
        } else {
            rasterPenYRowCap(px, x0, x1, fy, seg, d);
        }
    }
}

void strokePenLine(HoloFb& fb, Pt2 a, Pt2 b, Rgb8 ink, float hw, float alpha) noexcept {
    const float aClamp = sanitizeAlpha(alpha);
    if (fb.empty() || aClamp <= 0.0f || !isFinitePt2(a) || !isFinitePt2(b)) return;
    const float pad = hw + 1.5f;
    if (!clipSegmentToBox(a, b, -pad, -pad,
                          static_cast<float>(fb.width()) + pad,
                          static_cast<float>(fb.height()) + pad)) {
        return;
    }
    const float dx = b.x - a.x;
    const float dy = b.y - a.y;
    const float len2 = dx * dx + dy * dy;
    const float aScale = aClamp * 256.0f;
    if (len2 < 1e-6f) {
        strokePenCap(fb, a, hw, ink, aScale);
        return;
    }
    const PenSeg seg = PenSeg::build(a, b, len2, hw, aScale, ink);
    if (std::abs(dx) >= std::abs(dy)) {
        rasterPenX(fb, seg);
    } else {
        rasterPenY(fb, seg);
    }
}

// --- Arc-length continuous dash state machine ---

struct DashState {
    std::array<float, 8> lens{};
    std::size_t n{0};
    float period{0.0f};
    std::size_t idx{0};
    float rem{0.0f};
    bool valid{false};
};

bool populateDashLengths(const DashPattern& pattern, float scale, DashState& st) noexcept {
    const std::size_t rawCount = std::min<std::size_t>(pattern.count, pattern.segs.size());
    if (rawCount == 0u) return false;
    const std::size_t repeats = (rawCount & 1u) != 0u ? 2u : 1u;
    for (std::size_t r = 0u; r < repeats; ++r) {
        for (std::size_t i = 0u; i < rawCount; ++i) {
            const float len = pattern.segs[i] * scale;
            if (!std::isfinite(len) || len <= 1e-4f) return false;
            st.lens[st.n++] = len;
            st.period += len;
        }
    }
    return st.period > 1e-4f;
}

void applyDashPhase(float phase, float scale, DashState& st) noexcept {
    float p = std::isfinite(phase) ? std::fmod(phase * scale, st.period) : 0.0f;
    if (p < 0.0f) p += st.period;
    while (p >= st.lens[st.idx] && st.idx + 1u < st.n) {
        p -= st.lens[st.idx++];
    }
    st.rem = std::max(st.lens[st.idx] - p, 1e-5f);
    st.valid = true;
}

DashState buildDashState(const DashPattern& pattern, float dpiScale) noexcept {
    DashState st{};
    const float scale = sanitizeDpi(dpiScale);
    if (!populateDashLengths(pattern, scale, st)) return {};
    applyDashPhase(pattern.phase, scale, st);
    return st;
}

void strokeDashedSegment(HoloFb& fb, Pt2 a, Pt2 b, DashState& st,
                         Rgb8 ink, float hw, float alpha) noexcept {
    if (!isFinitePt2(a) || !isFinitePt2(b)) return;
    const float segLen = std::hypot(b.x - a.x, b.y - a.y);
    if (segLen <= 1e-5f) return;
    const float invLen = 1.0f / segLen;
    const float ux = (b.x - a.x) * invLen;
    const float uy = (b.y - a.y) * invLen;
    float pos = 0.0f;
    while (pos < segLen - 1e-5f) {
        const float step = std::min(st.rem, segLen - pos);
        if ((st.idx & 1u) == 0u) {
            const Pt2 p0{a.x + ux * pos, a.y + uy * pos};
            const Pt2 p1{a.x + ux * (pos + step), a.y + uy * (pos + step)};
            strokePenLine(fb, p0, p1, ink, hw, alpha);
        }
        pos += step;
        st.rem -= step;
        if (st.rem <= 1e-5f) {
            st.idx = (st.idx + 1u) % st.n;
            st.rem = st.lens[st.idx];
        }
    }
}

// --- Rings & dashed rings ---

float arcDistToDashOn(float u, const DashState& st) noexcept {
    float acc = 0.0f;
    for (std::size_t i = 0u; i < st.n; ++i) {
        const float next = acc + st.lens[i];
        if (u < next || i + 1u == st.n) {
            if ((i & 1u) == 0u) return 0.0f;
            const float off = std::clamp(u - acc, 0.0f, st.lens[i]);
            return std::min(off, st.lens[i] - off);
        }
        acc = next;
    }
    return 0.0f;
}

float wrapPeriod(float v, float period) noexcept {
    float r = std::fmod(v, period);
    return r < 0.0f ? r + period : r;
}

void drawPenRingSpan(std::uint8_t* rgba, unsigned w, unsigned y, unsigned x0, unsigned x1,
                     float cx, float dy, float radius, float hw, float aScale,
                     Rgb8 ink, const DashState* dash, float phaseOff) noexcept {
    const float dy2 = dy * dy;
    const float cutoff = hw + 0.5f;
    const float peak = std::min(1.0f, 2.0f * hw);
    std::uint8_t* px = rgba + (static_cast<std::size_t>(y) * w + x0) * 4u;
    for (unsigned x = x0; x < x1; ++x, px += 4u) {
        const float dx = static_cast<float>(x) + 0.5f - cx;
        const float radErr = std::abs(std::sqrt(dx * dx + dy2) - radius);
        float dist = radErr;
        if (dash != nullptr && radErr < cutoff) {
            float theta = std::atan2(dy, dx);
            if (theta < 0.0f) theta += kTau;
            const float u = wrapPeriod(theta * radius + phaseOff, dash->period);
            const float arcErr = arcDistToDashOn(u, *dash);
            dist = arcErr > 0.0f ? std::sqrt(radErr * radErr + arcErr * arcErr) : radErr;
        }
        const float cov = penCoverage(dist, cutoff, peak);
        if (cov > 0.0f) blendPenPx(px, ink, cov, aScale);
    }
}

void drawPenRingImpl(HoloFb& fb, float cx, float cy, float radius, Rgb8 ink,
                     float hw, float alpha, const DashState* dash, float phaseOff) noexcept {
    const float aClamp = sanitizeAlpha(alpha);
    if (fb.empty() || aClamp <= 0.0f || !isFinitePt2({cx, cy}) ||
        !std::isfinite(radius) || radius <= 0.0f) {
        return;
    }
    const float cutoff = hw + 0.5f;
    const float rOut = radius + cutoff;
    const float rIn = std::max(radius - cutoff, 0.0f);
    const float rOut2 = rOut * rOut;
    const float rIn2 = rIn * rIn;
    const unsigned y0 = clampFloorU(cy - rOut, fb.height());
    const unsigned y1 = clampCeilU(cy + rOut, fb.height());
    const float aScale = aClamp * 256.0f;
    std::uint8_t* rgba = fb.pixelsMut().data();
    const unsigned w = fb.width();
    for (unsigned y = y0; y < y1; ++y) {
        const float dy = static_cast<float>(y) + 0.5f - cy;
        const float dy2 = dy * dy;
        if (dy2 >= rOut2) continue;
        const float ox = std::sqrt(rOut2 - dy2);
        const unsigned lx0 = clampFloorU(cx - ox, w);
        const unsigned rx1 = clampCeilU(cx + ox, w);
        if (dy2 < rIn2) {
            const float ix = std::sqrt(rIn2 - dy2);
            const unsigned lx1 = std::clamp(clampCeilU(cx - ix, w), lx0, rx1);
            const unsigned rx0 = std::clamp(clampFloorU(cx + ix, w), lx1, rx1);
            drawPenRingSpan(rgba, w, y, lx0, lx1, cx, dy, radius, hw, aScale, ink, dash, phaseOff);
            drawPenRingSpan(rgba, w, y, rx0, rx1, cx, dy, radius, hw, aScale, ink, dash, phaseOff);
        } else {
            drawPenRingSpan(rgba, w, y, lx0, rx1, cx, dy, radius, hw, aScale, ink, dash, phaseOff);
        }
    }
}

// --- Markers (6 shapes via table dispatch) ---

struct MarkerCtx {
    float cx{};
    float cy{};
    float r{};
    Rgb8 stroke{};
    Rgb8 fill{};
    float alpha{};
    float dpi{};
};

void markerHollowCircle(HoloFb& fb, const MarkerCtx& m) {
    penDiscAA(fb, m.cx, m.cy, m.r, m.fill, m.alpha);
    penRingAA(fb, m.cx, m.cy, m.r, m.stroke, PenNib::Fine, m.alpha, m.dpi);
}

void markerSolidDot(HoloFb& fb, const MarkerCtx& m) {
    penDiscAA(fb, m.cx, m.cy, m.r, m.stroke, m.alpha);
}

void markerDiamond(HoloFb& fb, const MarkerCtx& m) {
    const std::array<float, 8> pts{
        m.cx, m.cy - m.r, m.cx + m.r, m.cy, m.cx, m.cy + m.r, m.cx - m.r, m.cy};
    fb.fillTriangle(pts[0], pts[1], pts[2], pts[3], pts[4], pts[5], m.fill, m.alpha);
    fb.fillTriangle(pts[0], pts[1], pts[4], pts[5], pts[6], pts[7], m.fill, m.alpha);
    penPolylineAA(fb, pts, m.stroke, PenNib::Fine, m.alpha, true, m.dpi);
}

void markerCrosshair(HoloFb& fb, const MarkerCtx& m) {
    penLineAA(fb, m.cx - m.r, m.cy, m.cx + m.r, m.cy, m.stroke, PenNib::Fine, m.alpha, m.dpi);
    penLineAA(fb, m.cx, m.cy - m.r, m.cx, m.cy + m.r, m.stroke, PenNib::Fine, m.alpha, m.dpi);
}

void markerSquare(HoloFb& fb, const MarkerCtx& m) {
    const std::array<float, 8> pts{
        m.cx - m.r, m.cy - m.r, m.cx + m.r, m.cy - m.r,
        m.cx + m.r, m.cy + m.r, m.cx - m.r, m.cy + m.r};
    fb.fillTriangle(pts[0], pts[1], pts[2], pts[3], pts[4], pts[5], m.fill, m.alpha);
    fb.fillTriangle(pts[0], pts[1], pts[4], pts[5], pts[6], pts[7], m.fill, m.alpha);
    penPolylineAA(fb, pts, m.stroke, PenNib::Fine, m.alpha, true, m.dpi);
}

void markerTriangle(HoloFb& fb, const MarkerCtx& m) {
    const float dx = m.r * kTriCos30;
    const float dy = m.r * 0.5f;
    const std::array<float, 6> pts{
        m.cx, m.cy - m.r, m.cx + dx, m.cy + dy, m.cx - dx, m.cy + dy};
    fb.fillTriangle(pts[0], pts[1], pts[2], pts[3], pts[4], pts[5], m.fill, m.alpha);
    penPolylineAA(fb, pts, m.stroke, PenNib::Fine, m.alpha, true, m.dpi);
}

// --- Direct analytical scanline anti-aliased architectural pen hatching ---

struct HatchParams {
    HatchStyle style{HatchStyle::Diag45};
    float spacing{5.0f};
    float invSpacing{0.2f};
    float cutoff{0.88f};
    float fracCut{0.176f};
    float peak{0.76f};
    float aScale{64.0f};
    Rgb8 ink{};
};

HatchParams makeHatchParams(HatchStyle style, float spacingPx, Rgb8 ink,
                            float alpha, float dpiScale) noexcept {
    const float spacing = std::max(spacingPx, 1.5f);
    const float invSpacing = 1.0f / spacing;
    const float hw = penHalfWidth(PenNib::Hairline, dpiScale);
    const float cutoff = hw + 0.5f;
    return {style, spacing, invSpacing, cutoff, cutoff * invSpacing,
            std::min(1.0f, 2.0f * hw), alpha * 256.0f, ink};
}

float wrapPhase01(float v) noexcept {
    const float f = v - std::floor(v);
    return f >= 1.0f ? 0.0f : f;
}

void stampHatchLinear(std::uint8_t* px, unsigned count, float f0, float step,
                      const HatchParams& hp) noexcept {
    float f = wrapPhase01(f0);
    for (unsigned i = 0u; i < count; ++i, px += 4u) {
        const float dFrac = std::min(f, 1.0f - f);
        if (dFrac < hp.fracCut) {
            blendPenPx(px, hp.ink, std::min(hp.cutoff - dFrac * hp.spacing, hp.peak), hp.aScale);
        }
        f += step;
        if (f >= 1.0f) f -= 1.0f;
    }
}

void stampHatchCross(std::uint8_t* px, unsigned count, float f0, float f1,
                     float step, const HatchParams& hp) noexcept {
    float a = wrapPhase01(f0);
    float b = wrapPhase01(f1);
    for (unsigned i = 0u; i < count; ++i, px += 4u) {
        const float dFrac = std::min(std::min(a, 1.0f - a), std::min(b, 1.0f - b));
        if (dFrac < hp.fracCut) {
            blendPenPx(px, hp.ink, std::min(hp.cutoff - dFrac * hp.spacing, hp.peak), hp.aScale);
        }
        a += step;
        if (a >= 1.0f) a -= 1.0f;
        b += step;
        if (b >= 1.0f) b -= 1.0f;
    }
}

void stampHatchSpan(std::uint8_t* row, unsigned x0, unsigned x1, unsigned y,
                    const HatchParams& hp) noexcept {
    if (x0 >= x1) return;
    const unsigned count = x1 - x0;
    std::uint8_t* px = row + static_cast<std::size_t>(x0) * 4u;
    const float fx = static_cast<float>(x0) + 0.5f;
    const float fy = static_cast<float>(y) + 0.5f;
    const float diagStep = kInvSqrt2 * hp.invSpacing;
    if (hp.style == HatchStyle::Diag45) {
        stampHatchLinear(px, count, ((fx + fy) * kInvSqrt2 - 0.5f) * hp.invSpacing, diagStep, hp);
    } else if (hp.style == HatchStyle::Diag135) {
        stampHatchLinear(px, count, ((fx - fy) * kInvSqrt2 - 0.5f) * hp.invSpacing, diagStep, hp);
    } else if (hp.style == HatchStyle::Cross) {
        const float f0 = ((fx + fy) * kInvSqrt2 - 0.5f) * hp.invSpacing;
        const float f1 = ((fx - fy) * kInvSqrt2 - 0.5f) * hp.invSpacing;
        stampHatchCross(px, count, f0, f1, diagStep, hp);
    } else if (hp.style == HatchStyle::Vertical) {
        stampHatchLinear(px, count, (fx - 0.5f) * hp.invSpacing, hp.invSpacing, hp);
    } else {
        const float f = wrapPhase01((fy - 0.5f) * hp.invSpacing);
        const float dFrac = std::min(f, 1.0f - f);
        if (dFrac < hp.fracCut) {
            const float cov = std::min(hp.cutoff - dFrac * hp.spacing, hp.peak);
            const auto a256 = std::min(static_cast<std::uint32_t>(cov * hp.aScale + 0.5f), 256u);
            if (a256 != 0u) simd::activeOps().blendSpanOver(px, count, hp.ink, a256);
        }
    }
}

struct AetEdge {
    float yMin{};
    float yMax{};
    float xAtMin{};
    float dxDy{};
};

bool collectPolyVerts(std::span<const float> xyPairs, std::vector<Pt2>& verts) {
    const std::size_t n = xyPairs.size() / 2u;
    if (n < 3u) return false;
    verts.clear();
    verts.reserve(n);
    for (std::size_t i = 0u; i < n; ++i) {
        const Pt2 p{xyPairs[i * 2u], xyPairs[i * 2u + 1u]};
        if (!isFinitePt2(p)) return false;
        verts.push_back(p);
    }
    return true;
}

void buildHorizEdges(const std::vector<Pt2>& verts, std::vector<AetEdge>& edges,
                     float& yLo, float& yHi) {
    edges.clear();
    yLo = verts[0].y;
    yHi = yLo;
    const std::size_t n = verts.size();
    for (std::size_t i = 0u; i < n; ++i) {
        const Pt2 a = verts[i];
        const Pt2 b = verts[(i + 1u) % n];
        yLo = std::min(yLo, a.y);
        yHi = std::max(yHi, a.y);
        if (std::abs(b.y - a.y) < 1e-6f) continue;
        const bool swapAB = a.y > b.y;
        const float ey0 = swapAB ? b.y : a.y;
        const float ey1 = swapAB ? a.y : b.y;
        const float ex0 = swapAB ? b.x : a.x;
        const float ex1 = swapAB ? a.x : b.x;
        edges.push_back({ey0, ey1, ex0, (ex1 - ex0) / (ey1 - ey0)});
    }
    std::sort(edges.begin(), edges.end(),
              [](const AetEdge& e0, const AetEdge& e1) noexcept { return e0.yMin < e1.yMin; });
}

void advanceActiveEdges(const std::vector<AetEdge>& edges, std::size_t& nextIdx,
                        float fy, std::vector<AetEdge>& active,
                        std::vector<float>& hits) {
    while (nextIdx < edges.size() && edges[nextIdx].yMin <= fy) {
        if (edges[nextIdx].yMax > fy) active.push_back(edges[nextIdx]);
        ++nextIdx;
    }
    std::erase_if(active, [fy](const AetEdge& e) noexcept { return e.yMax <= fy; });
    hits.clear();
    for (const AetEdge& e : active) {
        hits.push_back(e.xAtMin + (fy - e.yMin) * e.dxDy);
    }
    std::sort(hits.begin(), hits.end());
}

bool finitePositiveRect(float x0, float y0, float w, float h) noexcept {
    return std::isfinite(x0) && std::isfinite(y0) &&
           std::isfinite(w) && std::isfinite(h) && w > 0.0f && h > 0.0f;
}

bool isFiniteSample(float x, float y) noexcept {
    return std::isfinite(x) && std::isfinite(y);
}

void hatchCurveRun(HoloFb& fb, std::span<const float> xs, std::span<const float> ys,
                   std::size_t start, std::size_t end, float baselineY,
                   HatchStyle style, float spacingPx, Rgb8 ink, float alpha, float dpiScale) {
    if (end - start < 2u) return;
    std::vector<float> poly;
    poly.reserve((end - start + 2u) * 2u);
    for (std::size_t i = start; i < end; ++i) {
        poly.push_back(xs[i]);
        poly.push_back(ys[i]);
    }
    poly.push_back(xs[end - 1u]);
    poly.push_back(baselineY);
    poly.push_back(xs[start]);
    poly.push_back(baselineY);
    fillHatchPoly(fb, poly, style, spacingPx, ink, alpha, dpiScale);
}

} // namespace

DraftingPalette draftingPaletteFromTheme(const ThemeTokens& tokens) noexcept {
    const bool isLight = relativeLuminance(tokens.surface) >= 0.55;
    const ThemeTokens base = isLight ? tokens : themeTokens(Theme::Daylight);
    const Color paperColor = base.surface;
    const Rgb8 paper = toRgb8(paperColor);
    const Rgb8 ink = toRgb8(ensureContrast(base.text, paperColor, 10.5));
    const Rgb8 accent = toRgb8(ensureContrast(tokens.accent, paperColor, 4.8));
    DraftingPalette pal{};
    pal.paper = paper;
    pal.canvas = toRgb8(base.window);
    pal.ink = ink;
    pal.inkSecondary = toRgb8(ensureContrast(base.textSecondary, paperColor, 6.0));
    pal.inkMuted = toRgb8(ensureContrast(base.textMuted, paperColor, 5.2));
    pal.rule = toRgb8(base.border);
    pal.landWash = lerpRgb(paper, {200, 184, 152}, 0.18f);
    pal.waterWash = lerpRgb(paper, {156, 192, 228}, 0.22f);
    pal.shadeCool = lerpRgb(paper, {112, 134, 166}, 0.22f);
    pal.shadeWarm = lerpRgb(paper, {224, 194, 136}, 0.22f);
    pal.accent = accent;
    pal.warn = toRgb8(ensureContrast(base.warning, paperColor, 4.8));
    pal.alert = toRgb8(ensureContrast(base.danger, paperColor, 4.8));
    pal.seriesInks = buildSeriesInks(accent, paperColor);
    return pal;
}

DraftingPalette draftingPaletteBlueprint() noexcept {
    DraftingPalette pal{};
    pal.paper = {248, 250, 253};
    pal.canvas = {237, 242, 248};
    pal.ink = {19, 54, 98};
    pal.inkSecondary = {44, 82, 128};
    pal.inkMuted = {64, 94, 130};
    pal.rule = {206, 218, 232};
    pal.landWash = {234, 238, 244};
    pal.waterWash = {225, 236, 248};
    pal.shadeCool = {214, 224, 238};
    pal.shadeWarm = {241, 237, 226};
    pal.accent = {176, 48, 48};
    pal.warn = {152, 88, 20};
    pal.alert = {172, 34, 42};
    pal.seriesInks = {{
        {24, 68, 126},
        {172, 46, 52},
        {22, 104, 102},
        {148, 86, 24},
        {96, 62, 138},
        {54, 104, 56},
    }};
    return pal;
}

DraftingPalette draftingPaletteIndiaInk() noexcept {
    DraftingPalette pal{};
    pal.paper = {255, 255, 255};
    pal.canvas = {243, 244, 246};
    pal.ink = {17, 17, 17};
    pal.inkSecondary = {62, 62, 64};
    pal.inkMuted = {92, 92, 96};
    pal.rule = {210, 212, 216};
    pal.landWash = {243, 243, 241};
    pal.waterWash = {237, 239, 242};
    pal.shadeCool = {224, 226, 230};
    pal.shadeWarm = {243, 241, 235};
    pal.accent = {24, 24, 26};
    pal.warn = {78, 78, 82};
    pal.alert = {12, 12, 14};
    pal.seriesInks = {{
        {17, 17, 17},
        {52, 52, 56},
        {82, 82, 88},
        {34, 38, 44},
        {68, 72, 78},
        {100, 102, 108},
    }};
    return pal;
}

HoloPalette holoPaletteFromDrafting(const DraftingPalette& pal) noexcept {
    HoloPalette out{};
    out.bg = pal.paper;
    out.grid = pal.rule;
    out.dim = pal.inkMuted;
    out.primary = pal.ink;
    out.secondary = pal.inkSecondary;
    out.accent = pal.accent;
    out.warn = pal.warn;
    out.alert = pal.alert;
    out.text = pal.ink;
    out.light = true;
    return out;
}

float penHalfWidth(PenNib nib, float dpiScale) noexcept {
    static constexpr std::array<float, 4> kHalfWidths{0.38f, 0.55f, 0.82f, 1.18f};
    const auto idx = static_cast<std::size_t>(nib);
    const float base = idx < kHalfWidths.size() ? kHalfWidths[idx] : kHalfWidths[1];
    return base * sanitizeDpi(dpiScale);
}

void penLineAA(HoloFb& fb, float x0, float y0, float x1, float y1, Rgb8 ink,
               PenNib nib, float alpha, float dpiScale) {
    strokePenLine(fb, {x0, y0}, {x1, y1}, ink, penHalfWidth(nib, dpiScale), alpha);
}

void penPolylineAA(HoloFb& fb, std::span<const float> xyPairs, Rgb8 ink,
                   PenNib nib, float alpha, bool closed, float dpiScale) {
    const std::size_t count = xyPairs.size() / 2u;
    if (fb.empty() || count < 2u || sanitizeAlpha(alpha) <= 0.0f) return;
    const float hw = penHalfWidth(nib, dpiScale);
    for (std::size_t i = 0u; i + 1u < count; ++i) {
        const Pt2 a{xyPairs[i * 2u], xyPairs[i * 2u + 1u]};
        const Pt2 b{xyPairs[(i + 1u) * 2u], xyPairs[(i + 1u) * 2u + 1u]};
        strokePenLine(fb, a, b, ink, hw, alpha);
    }
    if (closed && count >= 3u) {
        const Pt2 last{xyPairs[(count - 1u) * 2u], xyPairs[(count - 1u) * 2u + 1u]};
        strokePenLine(fb, last, {xyPairs[0], xyPairs[1]}, ink, hw, alpha);
    }
}

void penPolylineDashedAA(HoloFb& fb, std::span<const float> xyPairs, Rgb8 ink,
                         PenNib nib, const DashPattern& pattern,
                         float alpha, bool closed, float dpiScale) {
    const std::size_t count = xyPairs.size() / 2u;
    if (fb.empty() || count < 2u || sanitizeAlpha(alpha) <= 0.0f) return;
    DashState st = buildDashState(pattern, dpiScale);
    if (!st.valid) {
        penPolylineAA(fb, xyPairs, ink, nib, alpha, closed, dpiScale);
        return;
    }
    const float hw = penHalfWidth(nib, dpiScale);
    for (std::size_t i = 0u; i + 1u < count; ++i) {
        const Pt2 a{xyPairs[i * 2u], xyPairs[i * 2u + 1u]};
        const Pt2 b{xyPairs[(i + 1u) * 2u], xyPairs[(i + 1u) * 2u + 1u]};
        strokeDashedSegment(fb, a, b, st, ink, hw, alpha);
    }
    if (closed && count >= 3u) {
        const Pt2 last{xyPairs[(count - 1u) * 2u], xyPairs[(count - 1u) * 2u + 1u]};
        strokeDashedSegment(fb, last, {xyPairs[0], xyPairs[1]}, st, ink, hw, alpha);
    }
}

void penRingAA(HoloFb& fb, float cx, float cy, float radius, Rgb8 ink,
               PenNib nib, float alpha, float dpiScale) {
    drawPenRingImpl(fb, cx, cy, radius, ink, penHalfWidth(nib, dpiScale), alpha, nullptr, 0.0f);
}

void penRingDashedAA(HoloFb& fb, float cx, float cy, float radius, Rgb8 ink,
                     PenNib nib, const DashPattern& pattern,
                     float alpha, float dpiScale) {
    const DashState st = buildDashState(pattern, dpiScale);
    const float hw = penHalfWidth(nib, dpiScale);
    if (!st.valid) {
        drawPenRingImpl(fb, cx, cy, radius, ink, hw, alpha, nullptr, 0.0f);
        return;
    }
    const float scale = sanitizeDpi(dpiScale);
    const float phaseOff = std::isfinite(pattern.phase) ? pattern.phase * scale : 0.0f;
    drawPenRingImpl(fb, cx, cy, radius, ink, hw, alpha, &st, phaseOff);
}

void penDiscAA(HoloFb& fb, float cx, float cy, float radius, Rgb8 fill, float alpha) {
    const float aClamp = sanitizeAlpha(alpha);
    if (fb.empty() || aClamp <= 0.0f || !std::isfinite(radius) || radius <= 0.0f) return;
    fb.discAA(cx, cy, radius, fill, aClamp);
}

void penMarker(HoloFb& fb, float cx, float cy, float radius, MarkerShape shape,
               Rgb8 strokeInk, Rgb8 fillRgb, float alpha, float dpiScale) {
    const float aClamp = sanitizeAlpha(alpha);
    if (fb.empty() || aClamp <= 0.0f || !isFinitePt2({cx, cy}) ||
        !std::isfinite(radius) || radius <= 0.0f) {
        return;
    }
    using MarkerFn = void (*)(HoloFb&, const MarkerCtx&);
    static constexpr std::array<MarkerFn, 6> kMarkers{{
        markerHollowCircle,
        markerSolidDot,
        markerDiamond,
        markerCrosshair,
        markerSquare,
        markerTriangle,
    }};
    const auto idx = static_cast<std::size_t>(shape);
    const MarkerCtx ctx{cx, cy, radius, strokeInk, fillRgb, aClamp, dpiScale};
    kMarkers[idx < kMarkers.size() ? idx : 0u](fb, ctx);
}

void fillHatchRect(HoloFb& fb, float x0, float y0, float w, float h,
                   HatchStyle style, float spacingPx, Rgb8 ink,
                   float alpha, float dpiScale) {
    const float aClamp = sanitizeAlpha(alpha);
    if (fb.empty() || aClamp <= 0.0f || !std::isfinite(spacingPx) ||
        !finitePositiveRect(x0, y0, w, h)) {
        return;
    }
    const unsigned sx0 = clampCeilU(x0 - 0.5f, fb.width());
    const unsigned sx1 = clampCeilU(x0 + w - 0.5f, fb.width());
    const unsigned sy0 = clampCeilU(y0 - 0.5f, fb.height());
    const unsigned sy1 = clampCeilU(y0 + h - 0.5f, fb.height());
    if (sx0 >= sx1 || sy0 >= sy1) return;
    const HatchParams hp = makeHatchParams(style, spacingPx, ink, aClamp, dpiScale);
    const std::size_t rowStride = static_cast<std::size_t>(fb.width()) * 4u;
    std::uint8_t* row = fb.pixelsMut().data() + static_cast<std::size_t>(sy0) * rowStride;
    for (unsigned y = sy0; y < sy1; ++y, row += rowStride) {
        stampHatchSpan(row, sx0, sx1, y, hp);
    }
}

void fillHatchPoly(HoloFb& fb, std::span<const float> xyPairs,
                   HatchStyle style, float spacingPx, Rgb8 ink,
                   float alpha, float dpiScale) {
    const float aClamp = sanitizeAlpha(alpha);
    if (fb.empty() || aClamp <= 0.0f || !std::isfinite(spacingPx)) return;
    std::vector<Pt2> verts;
    if (!collectPolyVerts(xyPairs, verts)) return;
    std::vector<AetEdge> edges;
    float yLo{};
    float yHi{};
    buildHorizEdges(verts, edges, yLo, yHi);
    const unsigned sy0 = clampCeilU(yLo - 0.5f, fb.height());
    const unsigned sy1 = clampCeilU(yHi - 0.5f, fb.height());
    if (edges.empty() || sy0 >= sy1) return;
    const HatchParams hp = makeHatchParams(style, spacingPx, ink, aClamp, dpiScale);
    const unsigned fbW = fb.width();
    const std::size_t rowStride = static_cast<std::size_t>(fbW) * 4u;
    std::uint8_t* row = fb.pixelsMut().data() + static_cast<std::size_t>(sy0) * rowStride;
    std::vector<AetEdge> active;
    std::vector<float> hits;
    std::size_t nextIdx = 0u;
    for (unsigned y = sy0; y < sy1; ++y, row += rowStride) {
        advanceActiveEdges(edges, nextIdx, static_cast<float>(y) + 0.5f, active, hits);
        for (std::size_t i = 0u; i + 1u < hits.size(); i += 2u) {
            const unsigned sx0 = clampCeilU(hits[i] - 0.5f + 1e-4f, fbW);
            const unsigned sx1 = clampCeilU(hits[i + 1u] - 0.5f - 1e-4f, fbW);
            if (sx0 < sx1) stampHatchSpan(row, sx0, sx1, y, hp);
        }
    }
}

void fillHatchUnderCurve(HoloFb& fb, std::span<const float> xs, std::span<const float> ys,
                         float baselineY, HatchStyle style, float spacingPx, Rgb8 ink,
                         float alpha, float dpiScale) {
    const std::size_t n = std::min(xs.size(), ys.size());
    if (fb.empty() || n < 2u || !std::isfinite(baselineY)) return;
    std::size_t i = 0u;
    while (i < n) {
        while (i < n && !isFiniteSample(xs[i], ys[i])) ++i;
        const std::size_t start = i;
        while (i < n && isFiniteSample(xs[i], ys[i])) ++i;
        hatchCurveRun(fb, xs, ys, start, i, baselineY, style, spacingPx, ink, alpha, dpiScale);
    }
}

} // namespace nuski::holo
