// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace nuski::gfx {

struct Vec2 {
    float x{}, y{};
    constexpr Vec2 operator+(Vec2 other) const { return {x + other.x, y + other.y}; }
    constexpr Vec2 operator-(Vec2 other) const { return {x - other.x, y - other.y}; }
    constexpr Vec2 operator*(float scale) const { return {x * scale, y * scale}; }
};

struct SizeF {
    float width{}, height{};
};

struct RectF {
    float x{}, y{}, width{}, height{};

    constexpr float right() const { return x + width; }
    constexpr float bottom() const { return y + height; }
    constexpr bool empty() const { return !(width > 0 && height > 0); }

    constexpr RectF intersected(RectF other) const {
        const float left = std::max(x, other.x);
        const float top = std::max(y, other.y);
        return {left, top, std::max(0.0f, std::min(right(), other.right()) - left),
                std::max(0.0f, std::min(bottom(), other.bottom()) - top)};
    }
};

struct EdgeInsets {
    float left{}, top{}, right{}, bottom{};
};

struct CornerRadii {
    float tl{}, tr{}, br{}, bl{};

    static constexpr CornerRadii uniform(float radius) { return {radius, radius, radius, radius}; }

    constexpr CornerRadii fitted(RectF box) const {
        const float limit = std::min(box.width, box.height) * 0.5f;
        if (!(limit > 0)) return {};
        const auto fit = [limit](float radius) { return std::min(std::max(0.0f, radius), limit); };
        return {fit(tl), fit(tr), fit(br), fit(bl)};
    }
};

struct Rgba8 {
    std::uint8_t r{}, g{}, b{}, a{};

    static constexpr std::uint8_t multiply(std::uint8_t value, std::uint8_t alpha) {
        return static_cast<std::uint8_t>((unsigned(value) * alpha + 127) / 255);
    }

    static constexpr std::uint8_t divide(std::uint8_t value, std::uint8_t alpha) {
        if (alpha == 0) return 0;
        return static_cast<std::uint8_t>(std::min(255u, (unsigned(value) * 255 + alpha / 2) / alpha));
    }

    constexpr Rgba8 premultiply() const { return {multiply(r, a), multiply(g, a), multiply(b, a), a}; }
    constexpr Rgba8 unpremultiply() const { return {divide(r, a), divide(g, a), divide(b, a), a}; }

    constexpr std::uint32_t pack() const {
        return std::uint32_t(r) | (std::uint32_t(g) << 8) | (std::uint32_t(b) << 16) |
               (std::uint32_t(a) << 24);
    }

    static constexpr Rgba8 unpack(std::uint32_t packed) {
        return {std::uint8_t(packed), std::uint8_t(packed >> 8),
                std::uint8_t(packed >> 16), std::uint8_t(packed >> 24)};
    }

    constexpr bool operator==(const Rgba8&) const = default;
};

} // namespace nuski::gfx
