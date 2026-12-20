// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/gfx/font.h>
#include <string_view>

namespace nuski::gfx {

struct OpenTypeFeature {
    uint32_t tag{};
    uint16_t value{1}; // Zero disables the feature. Alternates are one-based.
    bool operator==(const OpenTypeFeature&) const = default;
};

struct ShapingOptions {
    uint32_t script{}, language{}; // OpenType tags. Zero selects automatic script and default language.
    std::vector<OpenTypeFeature> features;
    FontInstanceKey instance;
    bool right_to_left{};
};

struct OpenTypeGlyph {
    uint16_t glyph_id{};
    size_t cluster{}; // Original scalar index, or byte offset for UTF-8 input.
    int64_t advance{}, advance_y{}, offset_x{}, offset_y{}; // Font units, positive Y up.
    std::vector<size_t> components; // Original clusters of ligature components.
};

// Shapes one script run. Output remains in logical order for subsequent bidi layout.
// Invalid layout data falls back to nominal glyphs. Oversized runs (>65536) return empty.
std::vector<OpenTypeGlyph> shapeOpenType(const FontFace&, std::u32string_view,
                                        const ShapingOptions& = {});
std::vector<OpenTypeGlyph> shapeOpenType(const FontFace&, std::string_view,
                                        const ShapingOptions& = {});

} // namespace nuski::gfx
