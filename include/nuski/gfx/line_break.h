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

enum class LineBreakOpportunity : uint8_t {
    Prohibited = 0, // No line break allowed
    Allowed = 1,    // Line break opportunity
    Mandatory = 2,  // Mandatory line break
};

struct GraphemeCluster {
    size_t start_byte{};
    size_t end_byte{};
};

struct LineBreakPoint {
    size_t byte_offset{};
    LineBreakOpportunity kind{LineBreakOpportunity::Allowed};
};

struct LineBreakScanEntry {
    size_t end_byte{};
    LineBreakOpportunity kind{LineBreakOpportunity::Prohibited};
};

// UAX #29 Extended Grapheme Cluster boundaries (including GB3-GB13, ZWJ emoji, RI pairs, Hangul, InCB).
std::vector<size_t> graphemeBreakOffsets(std::string_view utf8);
std::vector<GraphemeCluster> segmentGraphemes(std::string_view utf8);
size_t nextGraphemeCluster(std::string_view utf8, size_t byte_offset);
size_t prevGraphemeCluster(std::string_view utf8, size_t byte_offset);

// UAX #14 Line Breaking: returns one break opportunity after each codepoint (last is Mandatory per LB3).
std::vector<LineBreakOpportunity> findLineBreaks(std::span<const char32_t> codepoints);

// UAX #14 Line Breaking over UTF-8: returns Allowed and Mandatory break byte offsets in ascending order.
std::vector<LineBreakPoint> findLineBreakPoints(std::string_view utf8);

// UAX #14 Line Breaking over UTF-8: returns one entry per decoded scalar with its end byte and opportunity.
std::vector<LineBreakScanEntry> scanLineBreaks(std::string_view utf8);

} // namespace nuski::gfx
