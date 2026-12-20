// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/gfx/unicode_props.h>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace nuski::gfx {

enum class BidiDirection : uint8_t {
    Auto = 0,
    Ltr = 1,
    Rtl = 2,
};

struct BidiCodepoint {
    char32_t codepoint{};
    size_t byte_offset{};
    size_t byte_length{};
    BidiClass orig_class{BidiClass::L};
    uint8_t level{};
};

struct BidiRun {
    size_t start_index{}; // Inclusive index into BidiParagraph::chars
    size_t end_index{};   // Exclusive index into BidiParagraph::chars
    size_t start_byte{};  // Inclusive UTF-8 byte offset in paragraph source
    size_t end_byte{};    // Exclusive UTF-8 byte offset in paragraph source
    uint8_t level{};      // Resolved BiDi embedding level (even = LTR, odd = RTL)

    bool isRtl() const noexcept { return (level & 1u) != 0; }
};

struct BidiParagraph {
    size_t start_byte{};
    size_t end_byte{};
    uint8_t base_level{}; // 0 = LTR, 1 = RTL
    std::vector<BidiCodepoint> chars;
    std::vector<BidiRun> logical_runs;

    bool isRtl() const noexcept { return (base_level & 1u) != 0; }
};

struct BidiVisualLine {
    std::vector<BidiRun> visual_runs; // Left-to-right visual order after UAX #9 L1 + L2
    std::vector<uint8_t> line_levels; // Per-char levels after L1 for the requested slice
};

// UAX #9 P2-P3 paragraph embedding level detection.
uint8_t detectParagraphLevel(std::span<const char32_t> codepoints,
                             BidiDirection direction = BidiDirection::Auto) noexcept;
uint8_t detectParagraphLevel(std::string_view utf8,
                             BidiDirection direction = BidiDirection::Auto) noexcept;

// Full UAX #9 resolution (P2-P3, X1-X10, W1-W7, N0-N2, I1-I2) for a single paragraph.
BidiParagraph resolveBidiParagraph(std::string_view utf8,
                                   BidiDirection direction = BidiDirection::Auto);
BidiParagraph resolveBidiParagraph(std::span<const char32_t> codepoints,
                                   BidiDirection direction = BidiDirection::Auto);

// Split UTF-8 text into paragraphs (P1) and resolve each independently.
std::vector<BidiParagraph> resolveBidiText(std::string_view utf8,
                                           BidiDirection direction = BidiDirection::Auto);

// Per-line UAX #9 L1 (whitespace/isolate reset) + L2 (visual reordering) for [start_index, end_index).
BidiVisualLine reorderBidiLine(const BidiParagraph& paragraph,
                               size_t start_index,
                               size_t end_index);
BidiVisualLine reorderBidiLine(const BidiParagraph& paragraph);

// UAX #9 L4: Mirror codepoint when level is odd and Bidi_Mirrored is true.
char32_t applyBidiMirror(char32_t cp, uint8_t level) noexcept;

// UAX #9 L2: Compute visual left-to-right index permutation for arbitrary resolved levels.
void reorderVisualLevels(std::span<const uint8_t> levels, std::vector<size_t>& visual_order);

} // namespace nuski::gfx
