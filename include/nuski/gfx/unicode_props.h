// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <cstddef>
#include <cstdint>

namespace nuski::gfx {

// UAX #9 BiDi_Class
enum class BidiClass : uint8_t {
    L = 0, // Left_To_Right
    R,     // Right_To_Left
    AL,    // Arabic_Letter
    EN,    // European_Number
    ES,    // European_Separator
    ET,    // European_Terminator
    AN,    // Arabic_Number
    CS,    // Common_Separator
    NSM,   // Nonspacing_Mark
    BN,    // Boundary_Neutral
    B,     // Paragraph_Separator
    S,     // Segment_Separator
    WS,    // White_Space
    ON,    // Other_Neutral
    LRE,   // Left_To_Right_Embedding
    LRO,   // Left_To_Right_Override
    RLE,   // Right_To_Left_Embedding
    RLO,   // Right_To_Left_Override
    PDF,   // Pop_Directional_Format
    LRI,   // Left_To_Right_Isolate
    RLI,   // Right_To_Left_Isolate
    FSI,   // First_Strong_Isolate
    PDI,   // Pop_Directional_Isolate
};

// UAX #9 Bidi_Paired_Bracket_Type
enum class BidiBracketType : uint8_t {
    None = 0,
    Open = 1,
    Close = 2,
};

struct BidiBracketInfo {
    char32_t paired{};    // Paired bracket codepoint, or 0 when type == None.
    char32_t canonical{}; // Canonical closing bracket for N0 matching, or 0 when type == None.
    BidiBracketType type{BidiBracketType::None};
};

// UAX #14 Line_Break property
enum class LineBreakClass : uint8_t {
    XX = 0,
    BK, CR, LF, CM, NL, SG, WJ, ZW, GL, SP, ZWJ,
    B2, BA, BB, HY, CB, CL, CP, EX, IN, NS, OP, QU,
    IS, NU, PO, PR, SY,
    AI, AK, AL, AP, AS, CJ, EB, EM, H2, H3, HL, ID, JL, JT, JV, RI, SA, VF, VI, HH,
};

// UAX #29 Grapheme_Cluster_Break property
enum class GraphemeBreakClass : uint8_t {
    Other = 0,
    Control,
    CR,
    LF,
    Extend,
    ZWJ,
    RegionalIndicator,
    Prepend,
    SpacingMark,
    L,
    V,
    T,
    LV,
    LVT,
};

// UAX #29 Indic_Conjunct_Break (InCB)
enum class IndicConjunctBreak : uint8_t {
    None = 0,
    Consonant = 1,
    Extend = 2,
    Linker = 3,
};

// UAX #24 Script
enum class Script : uint8_t {
    Common = 0,
    Inherited,
    Unknown,
    Latin,
    Greek,
    Cyrillic,
    Armenian,
    Georgian,
    Arabic,
    Hebrew,
    Syriac,
    Thaana,
    NKo,
    Devanagari,
    Bengali,
    Gurmukhi,
    Gujarati,
    Oriya,
    Tamil,
    Telugu,
    Kannada,
    Malayalam,
    Sinhala,
    Thai,
    Lao,
    Tibetan,
    Myanmar,
    Khmer,
    Ethiopic,
    Cherokee,
    Han,
    Hiragana,
    Katakana,
    Hangul,
    Bopomofo,
    Braille,
};

// Arabic Shaping Joining_Type
enum class JoiningType : uint8_t {
    U = 0, // Non_Joining
    T,     // Transparent
    C,     // Join_Causing
    D,     // Dual_Joining
    R,     // Right_Joining
    L,     // Left_Joining
};

BidiClass bidiClass(char32_t cp) noexcept;
BidiBracketInfo bidiBracket(char32_t cp) noexcept;
// Returns the mirrored codepoint if cp has Bidi_Mirrored=Y, otherwise returns cp unchanged.
char32_t bidiMirror(char32_t cp) noexcept;
bool isBidiMirrored(char32_t cp) noexcept;

LineBreakClass lineBreakClass(char32_t cp) noexcept;
bool isEastAsianWide(char32_t cp) noexcept;
int eastAsianCellWidth(char32_t cp) noexcept;

GraphemeBreakClass graphemeBreakClass(char32_t cp) noexcept;
bool isExtendedPictographic(char32_t cp) noexcept;
IndicConjunctBreak indicConjunctBreak(char32_t cp) noexcept;

Script unicodeScript(char32_t cp) noexcept;
JoiningType arabicJoiningType(char32_t cp) noexcept;

// Algorithmic Hangul classification (U+AC00..U+D7A3)
constexpr bool isHangulSyllable(char32_t cp) noexcept {
    return cp >= 0xAC00 && cp <= 0xD7A3;
}

constexpr bool isHangulLV(char32_t cp) noexcept {
    return isHangulSyllable(cp) && ((cp - 0xAC00) % 28 == 0);
}

constexpr bool isHangulLVT(char32_t cp) noexcept {
    return isHangulSyllable(cp) && ((cp - 0xAC00) % 28 != 0);
}

// Total static storage bytes used by all Unicode property tables (strictly <= 49152).
size_t unicodeTableBytes() noexcept;

} // namespace nuski::gfx
