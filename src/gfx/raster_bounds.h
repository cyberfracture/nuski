// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/gfx/draw_list.h>
#include <nuski/gfx/sdf_common.h>

#include <algorithm>
#include <cmath>
#include <limits>

namespace nuski::gfx::detail {

struct PixelBox {
    int left{}, right{}, top{}, bottom{};

    bool empty() const noexcept { return left >= right || top >= bottom; }
    PixelBox intersected(PixelBox other) const noexcept {
        return {std::max(left, other.left), std::min(right, other.right),
                std::max(top, other.top), std::min(bottom, other.bottom)};
    }
};

inline int clampLimitInt(unsigned limit) noexcept {
    return static_cast<int>(
        std::min<unsigned>(limit, static_cast<unsigned>(std::numeric_limits<int>::max())));
}

inline int scanStart(float value, unsigned limit) noexcept {
    const int maxLimit = clampLimitInt(limit);
    if (!std::isfinite(value)) {
        return !std::isnan(value) && std::signbit(value) ? 0 : maxLimit;
    }
    return static_cast<int>(std::clamp(std::floor(double(value) - 0.5), 0.0, double(maxLimit)));
}

inline int scanEnd(float value, unsigned limit) noexcept {
    const int maxLimit = clampLimitInt(limit);
    if (!std::isfinite(value)) {
        return !std::isnan(value) && !std::signbit(value) ? maxLimit : 0;
    }
    return static_cast<int>(std::clamp(std::ceil(double(value) + 0.5), 0.0, double(maxLimit)));
}

inline int clipEdge(float value, unsigned limit) noexcept {
    const int maxLimit = clampLimitInt(limit);
    if (!std::isfinite(value)) {
        return !std::isnan(value) && !std::signbit(value) ? maxLimit : 0;
    }
    return static_cast<int>(std::clamp(std::ceil(double(value) - 0.5), 0.0, double(maxLimit)));
}

inline bool hasFinitePrimBounds(const DrawPrim& p) noexcept {
    if (!std::isfinite(p.x0) || !std::isfinite(p.y0) ||
        !std::isfinite(p.x1) || !std::isfinite(p.y1)) {
        return false;
    }
    return (p.flags & Rotated) == 0 || (p.x0 < p.x1 && p.y0 < p.y1);
}

inline void primScreenExtent(const DrawPrim& p, float& x0, float& y0,
                             float& x1, float& y1) noexcept {
    if ((p.flags & Rotated) == 0 || p.kind == static_cast<std::uint8_t>(PrimKind::Capsule)) {
        x0 = p.x0;
        y0 = p.y0;
        x1 = p.x1;
        y1 = p.y1;
        return;
    }
    const float c = sdf::unpackRotCos(p.reserved);
    const float s = sdf::unpackRotSin(p.reserved);
    const float rx = sdf::rotatedHalfExtentX((p.x1 - p.x0) * 0.5f, (p.y1 - p.y0) * 0.5f, c, s);
    const float ry = sdf::rotatedHalfExtentY((p.x1 - p.x0) * 0.5f, (p.y1 - p.y0) * 0.5f, c, s);
    const float cx = (p.x0 + p.x1) * 0.5f;
    const float cy = (p.y0 + p.y1) * 0.5f;
    x0 = cx - rx;
    y0 = cy - ry;
    x1 = cx + rx;
    y1 = cy + ry;
}

inline bool hasNanClip(RectF b) noexcept {
    return std::isnan(b.x) || std::isnan(b.y) || std::isnan(b.width) || std::isnan(b.height);
}

struct RasterBounds {
    PixelBox box;
    bool fastClip{};
};

// Tile hashing, binning and rasterization must cover the same pixel centers.
// At larger dimensions a float can no longer represent a half-pixel step.
inline RasterBounds rasterBounds(const DrawList& list, const DrawPrim& p,
                                 unsigned width, unsigned height) noexcept {
    if (!hasFinitePrimBounds(p)) return {};
    const auto clip = list.clipBounds(p.clip_id);
    if (hasNanClip(clip)) return {};
    float bx0{}, by0{}, bx1{}, by1{};
    primScreenExtent(p, bx0, by0, bx1, by1);
    constexpr unsigned maxExactPixels = 1u << 23;
    if (width <= maxExactPixels && height <= maxExactPixels && !list.clipHasRoundedAncestor(p.clip_id)) {
        return {{std::max(scanStart(bx0, width), clipEdge(clip.x, width)),
                 std::min(scanEnd(bx1, width), clipEdge(clip.right(), width)),
                 std::max(scanStart(by0, height), clipEdge(clip.y, height)),
                 std::min(scanEnd(by1, height), clipEdge(clip.bottom(), height))}, true};
    }
    return {{scanStart(std::max(clip.x, bx0), width), scanEnd(std::min(clip.right(), bx1), width),
             scanStart(std::max(clip.y, by0), height), scanEnd(std::min(clip.bottom(), by1), height)}, false};
}

} // namespace nuski::gfx::detail
