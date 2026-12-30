// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "nuski/holo/postfx.h"

#include "holo_simd.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace nuski::holo {
namespace {

struct LoupePatch {
    int x0{};
    int y0{};
    int w{};
    int h{};
    std::vector<std::uint8_t> rgba;
};

LoupePatch captureLoupePatch(const HoloFb& fb, int cx, int cy, int halfExtent) {
    const int x0 = std::max(cx - halfExtent, 0);
    const int y0 = std::max(cy - halfExtent, 0);
    const int x1 = std::min(cx + halfExtent, static_cast<int>(fb.width()) - 1);
    const int y1 = std::min(cy + halfExtent, static_cast<int>(fb.height()) - 1);
    const int w = std::max(x1 - x0 + 1, 1);
    const int h = std::max(y1 - y0 + 1, 1);
    LoupePatch patch{x0, y0, w, h, std::vector<std::uint8_t>(std::size_t(w) * std::size_t(h) * 4u)};
    const auto src = fb.pixels();
    const std::size_t rowBytes = std::size_t(w) * 4u;
    for (int row = 0; row < h; ++row) {
        const std::size_t sy = static_cast<std::size_t>(y0 + row) * fb.width();
        const std::size_t srcOff = (sy + static_cast<std::size_t>(x0)) * 4u;
        const std::size_t dstOff = static_cast<std::size_t>(row) * rowBytes;
        std::memcpy(patch.rgba.data() + dstOff, src.data() + srcOff, rowBytes);
    }
    return patch;
}

std::uint8_t satAddU8(std::uint8_t a, std::uint8_t b) noexcept {
    const unsigned sum = unsigned(a) + unsigned(b);
    return static_cast<std::uint8_t>(sum > 255u ? 255u : sum);
}

int rgbSum(Rgb8 c) noexcept {
    return static_cast<int>(c.r) + static_cast<int>(c.g) + static_cast<int>(c.b);
}

bool isLightLoupeSheet(const LoupePatch& patch) noexcept {
    const int stepX = std::max(1, patch.w / 4);
    const int stepY = std::max(1, patch.h / 4);
    long total = 0;
    int samples = 0;
    for (int y = 0; y < patch.h; y += stepY) {
        for (int x = 0; x < patch.w; x += stepX) {
            const std::size_t off =
                (static_cast<std::size_t>(y) * static_cast<std::size_t>(patch.w) +
                 static_cast<std::size_t>(x)) * 4u;
            total += static_cast<long>(patch.rgba[off]) + patch.rgba[off + 1u] + patch.rgba[off + 2u];
            ++samples;
        }
    }
    return samples > 0 && (total / samples) > 384;
}

Rgb8 resolveLoupeDarkRim(Rgb8 rim, Rgb8 highlight) noexcept {
    if (rgbSum(rim) <= 384) {
        return rim;
    }
    if (rgbSum(highlight) <= 384) {
        return highlight;
    }
    return scaleRgb(rim, 0.18f);
}

Rgb8 resolveLoupePaperSep(Rgb8 highlight) noexcept {
    return (rgbSum(highlight) > 500) ? highlight : Rgb8{252, 252, 250};
}

bool isLoupeCrosshair(int px, int py, int cx, int cy, float dx, float dy) noexcept {
    const float adx = std::abs(dx);
    const float ady = std::abs(dy);
    return (px == cx && ady > 5.0f && ady < 16.0f) ||
           (py == cy && adx > 5.0f && adx < 16.0f);
}

void writeLoupeInteriorPixel(std::uint8_t* dst, const LoupePatch& patch,
                             int cx, int cy, int px, int py,
                             float dx, float dy, float invZoom, Rgb8 rim) noexcept {
    const int sx = static_cast<int>(std::lround(static_cast<float>(cx) + dx * invZoom));
    const int sy = static_cast<int>(std::lround(static_cast<float>(cy) + dy * invZoom));
    const int lx = std::clamp(sx - patch.x0, 0, patch.w - 1);
    const int ly = std::clamp(sy - patch.y0, 0, patch.h - 1);
    const std::size_t sidx = (static_cast<std::size_t>(ly) * static_cast<std::size_t>(patch.w) +
                              static_cast<std::size_t>(lx)) * 4u;
    const std::uint8_t pr = patch.rgba[sidx + 0u];
    const std::uint8_t pg = patch.rgba[sidx + 1u];
    const std::uint8_t pb = patch.rgba[sidx + 2u];
    dst[0] = pr;
    dst[1] = pg;
    dst[2] = pb;
    dst[3] = 255u;
    if (!isLoupeCrosshair(px, py, cx, cy, dx, dy)) {
        return;
    }
    if (static_cast<int>(pr) + static_cast<int>(pg) + static_cast<int>(pb) > 384) {
        const Rgb8 darkInk = (rgbSum(rim) <= 384) ? rim : scaleRgb(rim, 0.18f);
        simd::blendPxOver(dst, darkInk, 212u);
    } else if (rgbSum(rim) <= 384) {
        simd::blendPxOver(dst, rim, 160u);
    } else {
        dst[0] = satAddU8(pr, static_cast<std::uint8_t>(rim.r / 2u));
        dst[1] = satAddU8(pg, static_cast<std::uint8_t>(rim.g / 2u));
        dst[2] = satAddU8(pb, static_cast<std::uint8_t>(rim.b / 2u));
    }
}

void paintLoupeLightRing(std::uint8_t* dst, float dist, float radiusF,
                         Rgb8 inkRim, Rgb8 paperSep) noexcept {
    if (dist < radiusF - 0.25f) {
        dst[0] = paperSep.r;
        dst[1] = paperSep.g;
        dst[2] = paperSep.b;
        dst[3] = 255u;
        const float rimMix = std::clamp(dist - (radiusF - 0.75f), 0.0f, 1.0f);
        simd::blendPxOver(dst, inkRim, static_cast<std::uint32_t>(rimMix * 256.0f));
        return;
    }
    const float outerCov = std::clamp(radiusF + 1.70f - dist, 0.0f, 1.0f);
    simd::blendPxOver(dst, inkRim, static_cast<std::uint32_t>(outerCov * 256.0f));
}

void paintLoupePixel(HoloFb& fb, const LoupePatch& patch, int cx, int cy,
                     int px, int py, float radiusF, float invZoom,
                     Rgb8 rim, Rgb8 highlight, bool lightSheet) noexcept {
    const float dx = static_cast<float>(px - cx);
    const float dy = static_cast<float>(py - cy);
    const float dist = std::hypot(dx, dy);
    if (dist > radiusF + 2.0f) return;

    const std::size_t idx =
        (static_cast<std::size_t>(py) * fb.width() + static_cast<std::size_t>(px)) * 4u;
    std::uint8_t* dst = fb.pixelsMut().data() + idx;
    if (lightSheet) {
        if (dist > radiusF + 1.70f) return;
        const Rgb8 inkRim = resolveLoupeDarkRim(rim, highlight);
        if (dist >= radiusF - 1.65f) {
            paintLoupeLightRing(dst, dist, radiusF, inkRim, resolveLoupePaperSep(highlight));
            return;
        }
        writeLoupeInteriorPixel(dst, patch, cx, cy, px, py, dx, dy, invZoom, inkRim);
        return;
    }
    if (dist >= radiusF - 1.6f) {
        const Rgb8 edge = dist >= radiusF - 0.3f ? rim : highlight;
        dst[0] = edge.r;
        dst[1] = edge.g;
        dst[2] = edge.b;
        dst[3] = 255u;
        return;
    }
    writeLoupeInteriorPixel(dst, patch, cx, cy, px, py, dx, dy, invZoom, rim);
}

bool loupeInBounds(const HoloFb& fb, float cx, float cy) noexcept {
    if (fb.width() < 24u || fb.height() < 24u) return false;
    if (!std::isfinite(cx) || !std::isfinite(cy)) return false;
    return cx >= 0.0f && cy >= 0.0f && cx < static_cast<float>(fb.width()) &&
           cy < static_cast<float>(fb.height());
}

} // namespace

void applyAfterglow(std::span<std::uint8_t> curr, std::vector<std::uint8_t>& prev,
                    Rgb8 bg, std::uint8_t decayQ8) {
    const std::size_t pixelCount = curr.size() / 4u;
    if (pixelCount == 0u) return;
    const std::size_t byteCount = pixelCount * 4u;
    if (prev.size() != byteCount) {
        prev.assign(curr.data(), curr.data() + byteCount);
        return;
    }
    simd::activeOps().afterglowRow(curr.data(), prev.data(), pixelCount, bg, decayQ8);
}

void applyLoupe(HoloFb& fb, float cx, float cy, Rgb8 rim, Rgb8 highlight, float zoom) {
    if (!loupeInBounds(fb, cx, cy)) return;
    const float safeZoom = std::isfinite(zoom) ? std::clamp(zoom, 1.1f, 8.0f) : 2.5f;
    const float invZoom = 1.0f / safeZoom;
    const int icx = std::clamp(static_cast<int>(std::lround(cx)), 0, static_cast<int>(fb.width()) - 1);
    const int icy = std::clamp(static_cast<int>(std::lround(cy)), 0, static_cast<int>(fb.height()) - 1);
    const int minDim = static_cast<int>(std::min(fb.width(), fb.height()));
    const int radius = std::clamp(minDim / 5, 16, 86);
    const int halfExtent = static_cast<int>(std::ceil(static_cast<float>(radius) * invZoom)) + 4;
    const LoupePatch patch = captureLoupePatch(fb, icx, icy, halfExtent);
    const bool lightSheet = isLightLoupeSheet(patch);

    const int x0 = std::max(icx - radius - 2, 0);
    const int y0 = std::max(icy - radius - 2, 0);
    const int x1 = std::min(icx + radius + 2, static_cast<int>(fb.width()) - 1);
    const int y1 = std::min(icy + radius + 2, static_cast<int>(fb.height()) - 1);
    const auto radiusF = static_cast<float>(radius);
    for (int py = y0; py <= y1; ++py) {
        for (int px = x0; px <= x1; ++px) {
            paintLoupePixel(fb, patch, icx, icy, px, py, radiusF, invZoom, rim, highlight,
                            lightSheet);
        }
    }
}

void applyPostFx(HoloFb& fb, std::vector<std::uint8_t>& afterglowBuf,
                 const PostFxConfig& cfg, const HoloPalette& pal) {
    if (fb.empty()) return;
    if (cfg.afterglow) {
        applyAfterglow(fb.pixelsMut(), afterglowBuf, pal.bg, cfg.decayQ8);
    } else if (!afterglowBuf.empty()) {
        afterglowBuf.clear();
    }
    if (cfg.scanlines) {
        fb.applyMicroScanlines(pal.bg, cfg.scanlineMul);
    }
    if (cfg.loupe && cfg.loupeX >= 0.0f && cfg.loupeY >= 0.0f) {
        applyLoupe(fb, cfg.loupeX, cfg.loupeY, pal.primary, pal.text, cfg.loupeZoom);
    }
}

} // namespace nuski::holo
