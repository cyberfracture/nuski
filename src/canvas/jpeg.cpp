// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/canvas/codecs.h>

namespace nuski::canvas {

std::optional<gfx::Image> decodeJpeg(std::span<const std::uint8_t> input) {
    return gfx::decodeJpeg(input);
}

} // namespace nuski::canvas
