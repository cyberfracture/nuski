// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/gfx/draw_list.h>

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
    return std::isfinite(p.x0) && std::isfinite(p.y0) &&
           std::isfinite(p.x1) && std::isfinite(p.y1);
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
    constexpr unsigned maxExactPixels = 1u << 23;
    if (width <= maxExactPixels && height <= maxExactPixels && !list.clipHasRoundedAncestor(p.clip_id)) {
        return {{std::max(scanStart(p.x0, width), clipEdge(clip.x, width)),
                 std::min(scanEnd(p.x1, width), clipEdge(clip.right(), width)),
                 std::max(scanStart(p.y0, height), clipEdge(clip.y, height)),
                 std::min(scanEnd(p.y1, height), clipEdge(clip.bottom(), height))}, true};
    }
    return {{scanStart(std::max(clip.x, p.x0), width), scanEnd(std::min(clip.right(), p.x1), width),
             scanStart(std::max(clip.y, p.y0), height), scanEnd(std::min(clip.bottom(), p.y1), height)}, false};
}

} // namespace nuski::gfx::detail
