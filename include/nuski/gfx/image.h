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
// Straight RGBA8. Limits apply to the logical GIF screen, each candidate
// icon, and the native image dimensions before decoding, including PNG/JPEG.
std::optional<Image> decodeGif(std::span<const std::uint8_t> gif, std::uint32_t maxSide = 4096,
                               std::uint64_t maxPixels = 16777216);
std::optional<Image> decodeBmp(std::span<const std::uint8_t> bmp, std::uint32_t maxSide = 4096,
                               std::uint64_t maxPixels = 16777216);
std::optional<Image> decodeIco(std::span<const std::uint8_t> ico, std::uint32_t maxSide = 4096,
                               std::uint64_t maxPixels = 16777216);
// Detect PNG, JPEG, GIF (first frame), BMP or ICO by signature.
std::optional<Image> decodeImage(std::span<const std::uint8_t> bytes, std::uint32_t maxSide = 4096,
                                 std::uint64_t maxPixels = 16777216);
std::vector<std::uint8_t> encodePng(const Image& image);
std::optional<Image> rasterizeSvg(std::string_view svg, unsigned width, unsigned height);
std::optional<MaskImage> rasterizeSvgMask(std::string_view svg, unsigned width, unsigned height);

// Coordinates are viewport pixels. A zero stroke width rasterizes the fill.
std::optional<MaskImage> rasterizePathMask(std::span<const PathContour> path,
                                          unsigned width, unsigned height, PathStroke stroke = {});

} // namespace nuski::gfx
