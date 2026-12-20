// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include <nuski/gfx/image.h>

namespace nuski::canvas {
// Straight RGBA8. Reject axes above 16384 and images above 16 megapixels.
std::vector<std::uint8_t> encodeQoi(const gfx::Image&);
std::optional<gfx::Image> decodeQoi(std::span<const std::uint8_t>);
std::optional<gfx::Image> decodeJpeg(std::span<const std::uint8_t>);
namespace detail {
inline bool validSize(unsigned w, unsigned h) {
    return w && h && w <= 16384 && h <= 16384 && w * h <= 16777216;
}
} // namespace detail
} // namespace nuski::canvas
