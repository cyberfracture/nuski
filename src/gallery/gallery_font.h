// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/gfx/font.h>
#include <optional>

namespace nuski::gallery {

// Distribution builds must not retain a path to the builder's test fixtures.
inline std::optional<gfx::FontFace> loadFont([[maybe_unused]] bool headless) {
#ifdef NUSKI_TEST_FONT
    if (headless) {
        if (auto font = gfx::FontFace::loadFile(NUSKI_TEST_FONT)) return font;
    }
#endif
    if (auto font = gfx::defaultSystemFont())
        return gfx::FontFace::loadFile(font->path, font->face_index);
    return {};
}

} // namespace nuski::gallery
