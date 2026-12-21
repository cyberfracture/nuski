// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include "nuski/gfx/types.h"

#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace nuski::gfx {

struct Image {
    unsigned width{}, height{};
    std::vector<std::uint8_t> pixels; // Straight-alpha RGBA8, top row first.
};

struct MaskImage {
    unsigned width{}, height{};
    std::vector<std::uint8_t> pixels; // R8 coverage, top row first.
};

struct PathContour {
    std::vector<Vec2> points;
    bool closed{};
};

enum class LineJoin { Miter, Round, Bevel };
enum class LineCap { Butt, Round, Square };

struct PathStroke {
    float width{};
    LineJoin join{LineJoin::Miter};
    LineCap cap{LineCap::Butt};
    float miterLimit{4};
};

std::optional<Image> decodePng(std::span<const std::uint8_t> png);
// Straight RGBA8. Reject axes above 16384 and images above 16 megapixels.
std::optional<Image> decodeJpeg(std::span<const std::uint8_t> jpeg);
std::vector<std::uint8_t> encodePng(const Image& image);
std::optional<Image> rasterizeSvg(std::string_view svg, unsigned width, unsigned height);
std::optional<MaskImage> rasterizeSvgMask(std::string_view svg, unsigned width, unsigned height);

// Coordinates are viewport pixels. A zero stroke width rasterizes the fill.
std::optional<MaskImage> rasterizePathMask(std::span<const PathContour> path,
                                          unsigned width, unsigned height, PathStroke stroke = {});

} // namespace nuski::gfx
