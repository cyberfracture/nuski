// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/gfx/bidi.h>
#include <nuski/gfx/line_break.h>
#include <nuski/gfx/unicode_props.h>

#include <array>
#include <cstdlib>
#include <initializer_list>
#include <iostream>
#include <source_location>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace nuski::gfx;

namespace {

void check(bool condition, std::source_location where = std::source_location::current()) {
    if (condition) return;
    std::cerr << where.file_name() << ':' << where.line() << " failed\n";
    std::exit(1);
}

void checkTableBudget() {
    const size_t bytes = unicodeTableBytes();
    check(bytes > 0);
    check(bytes <= 49152);
}

void checkBidiPropertyClasses() {
    check(bidiClass(U'A') == BidiClass::L);
    check(bidiClass(0x05D0) == BidiClass::R);
    check(bidiClass(0x0627) == BidiClass::AL);
    check(bidiClass(U'5') == BidiClass::EN);
    check(bidiClass(U'+') == BidiClass::ES);
    check(bidiClass(U'$') == BidiClass::ET);
    check(bidiClass(0x0660) == BidiClass::AN);
    check(bidiClass(U',') == BidiClass::CS);
    check(bidiClass(0x0301) == BidiClass::NSM);
    check(bidiClass(0x200B) == BidiClass::BN);
    check(bidiClass(U'\n') == BidiClass::B);
    check(bidiClass(U'\t') == BidiClass::S);
    check(bidiClass(U' ') == BidiClass::WS);
    check(bidiClass(U'(') == BidiClass::ON);
    check(bidiClass(0x202A) == BidiClass::LRE);
    check(bidiClass(0x202D) == BidiClass::LRO);
    check(bidiClass(0x202B) == BidiClass::RLE);
    check(bidiClass(0x202E) == BidiClass::RLO);
    check(bidiClass(0x202C) == BidiClass::PDF);
    check(bidiClass(0x2066) == BidiClass::LRI);
    check(bidiClass(0x2067) == BidiClass::RLI);
    check(bidiClass(0x2068) == BidiClass::FSI);
    check(bidiClass(0x2069) == BidiClass::PDI);
    // Regional Indicators U+1F1E6..U+1F1FF must resolve to ON (not fall through to L)
    check(bidiClass(0x1F1E6) == BidiClass::ON);
    check(bidiClass(0x1F1FF) == BidiClass::ON);
}

void checkBracketsAndMirroring() {
    const auto open_paren = bidiBracket(U'(');
    check(open_paren.type == BidiBracketType::Open);
    check(open_paren.paired == U')');
    check(open_paren.canonical == U')');

    const auto close_paren = bidiBracket(U')');
    check(close_paren.type == BidiBracketType::Close);
    check(close_paren.paired == U'(');
    check(close_paren.canonical == U')');

    // Asymmetric pair U+298D / U+2990
    const auto asym = bidiBracket(0x298D);
    check(asym.type == BidiBracketType::Open);
    check(asym.paired == 0x2990);
    check(asym.canonical == 0x2990);

    // Canonical equivalence U+2329/U+232A <-> U+3008/U+3009
    check(bidiBracket(0x2329).canonical == 0x3009);
    check(bidiBracket(0x232A).canonical == 0x3009);
    check(bidiBracket(0x3008).canonical == 0x3009);
    check(bidiBracket(0x3009).canonical == 0x3009);
    check(bidiBracket(U'A').type == BidiBracketType::None);

    check(bidiMirror(U'(') == U')');
    check(bidiMirror(U'[') == U']');
    check(bidiMirror(U'<') == U'>');
    check(bidiMirror(0x00AB) == 0x00BB);
    check(bidiMirror(0x2264) == 0x2265);
    check(bidiMirror(U'A') == U'A');
    check(isBidiMirrored(U'('));
    check(isBidiMirrored(U'<'));
    check(!isBidiMirrored(U'A'));
}

void checkScriptsAndJoining() {
    check(unicodeScript(U'A') == Script::Latin);
    check(unicodeScript(0x0628) == Script::Arabic);
    check(unicodeScript(0x05D0) == Script::Hebrew);
    check(unicodeScript(0x0710) == Script::Syriac);
    check(unicodeScript(0x07CA) == Script::NKo);
    check(unicodeScript(0x0915) == Script::Devanagari);
    check(unicodeScript(0x0995) == Script::Bengali);
    check(unicodeScript(0x0A15) == Script::Gurmukhi);
    check(unicodeScript(0x0A95) == Script::Gujarati);
    check(unicodeScript(0x0B15) == Script::Oriya);
    check(unicodeScript(0x0B95) == Script::Tamil);
    check(unicodeScript(0x0C15) == Script::Telugu);
    check(unicodeScript(0x0C95) == Script::Kannada);
    check(unicodeScript(0x0D15) == Script::Malayalam);
    check(unicodeScript(0x0E01) == Script::Thai);
    check(unicodeScript(0x6F22) == Script::Han);
    check(unicodeScript(0x3042) == Script::Hiragana);
    check(unicodeScript(0x30A2) == Script::Katakana);
    check(unicodeScript(0xAC00) == Script::Hangul);
    check(unicodeScript(U'1') == Script::Common);
    check(unicodeScript(0x0301) == Script::Inherited);

    check(arabicJoiningType(U'A') == JoiningType::U);
    check(arabicJoiningType(0x064E) == JoiningType::T);
    check(arabicJoiningType(0x0640) == JoiningType::C);
    check(arabicJoiningType(0x200D) == JoiningType::C);
    check(arabicJoiningType(0x0628) == JoiningType::D);
    check(arabicJoiningType(0x0627) == JoiningType::R);
    check(arabicJoiningType(0xA872) == JoiningType::L);
}

void checkHangulAndEastAsianProperties() {
    check(isHangulLV(0xAC00));  // 가 (LV)
    check(!isHangulLVT(0xAC00));
    check(isHangulLVT(0xAC01)); // 각 (LVT)
    check(graphemeBreakClass(0xAC00) == GraphemeBreakClass::LV);
    check(graphemeBreakClass(0xAC01) == GraphemeBreakClass::LVT);
    check(lineBreakClass(0xAC00) == LineBreakClass::H2);
    check(lineBreakClass(0xAC01) == LineBreakClass::H3);
    check(isEastAsianWide(0xAC00));
    check(isEastAsianWide(0x6F22));
    check(isEastAsianWide(0xFF08));
    check(!isEastAsianWide(0xFF62));
    check(!isEastAsianWide(U'('));
    check(!isEastAsianWide(U'A'));
    check(isExtendedPictographic(0x1F9D1));
    check(!isExtendedPictographic(0x1F1E6));
    check(graphemeBreakClass(0x1F1E6) == GraphemeBreakClass::RegionalIndicator);
    check(lineBreakClass(0x1F1E6) == LineBreakClass::RI);
    check(lineBreakClass(0x00B7) == LineBreakClass::BA);
    check(indicConjunctBreak(0x0915) == IndicConjunctBreak::Consonant);
    check(indicConjunctBreak(0x094D) == IndicConjunctBreak::Linker);
    check(indicConjunctBreak(0x0995) == IndicConjunctBreak::Consonant);
    check(indicConjunctBreak(0x09CD) == IndicConjunctBreak::Linker);
    check(indicConjunctBreak(0x0A15) == IndicConjunctBreak::Consonant);
    check(indicConjunctBreak(0x0A4D) == IndicConjunctBreak::Linker);
    check(indicConjunctBreak(0x0A95) == IndicConjunctBreak::Consonant);
    check(indicConjunctBreak(0x0ACD) == IndicConjunctBreak::Linker);
    check(indicConjunctBreak(0x0B15) == IndicConjunctBreak::Consonant);
    check(indicConjunctBreak(0x0B4D) == IndicConjunctBreak::Linker);
    check(indicConjunctBreak(0x0C15) == IndicConjunctBreak::Consonant);
    check(indicConjunctBreak(0x0C4D) == IndicConjunctBreak::Linker);
    check(indicConjunctBreak(0x0C95) == IndicConjunctBreak::Consonant);
    check(indicConjunctBreak(0x0CCD) == IndicConjunctBreak::Linker);
    check(indicConjunctBreak(0x0D15) == IndicConjunctBreak::Consonant);
    check(indicConjunctBreak(0x0D4D) == IndicConjunctBreak::Linker);
    check(indicConjunctBreak(0x200D) == IndicConjunctBreak::Extend);
}

void checkLevelsEqual(const BidiParagraph& para, std::initializer_list<uint8_t> expected) {
    check(para.chars.size() == expected.size());
    size_t i = 0;
    for (uint8_t lvl : expected) {
        check(para.chars[i].level == lvl);
        ++i;
    }
}

void checkBidiParagraphDetection() {
    check(detectParagraphLevel("Hello", BidiDirection::Auto) == 0);
    check(detectParagraphLevel("12345", BidiDirection::Auto) == 0);
    check(detectParagraphLevel("\xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d", BidiDirection::Auto) == 1);
    check(detectParagraphLevel("\xd8\xb9\xd8\xb1\xd8\xa8\xd9\x8a", BidiDirection::Auto) == 1);
    check(detectParagraphLevel("Hello", BidiDirection::Rtl) == 1);
    check(detectParagraphLevel("\xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d", BidiDirection::Ltr) == 0);

    // P2 skips content inside isolates: RLI + Hebrew + PDI + Latin -> LTR (0)
    const std::string iso_ltr = "\xe2\x81\xa7\xd7\x90\xe2\x81\xa9" "A";
    check(detectParagraphLevel(iso_ltr, BidiDirection::Auto) == 0);
    // LRI + Latin + PDI + Arabic -> RTL (1)
    const std::string iso_rtl = "\xe2\x81\xa6" "A" "\xe2\x81\xa9\xd8\xa8";
    check(detectParagraphLevel(iso_rtl, BidiDirection::Auto) == 1);
}

void checkBidiMixedScriptsAndDigits() {
    // LTR paragraph with Hebrew and digits: "a א 1"
    const auto p_heb = resolveBidiParagraph("a \xd7\x90 1", BidiDirection::Auto);
    check(p_heb.base_level == 0);
    checkLevelsEqual(p_heb, {0, 0, 1, 1, 2});

    // RTL Arabic paragraph with European digits (W2 turns EN -> AN, I2 -> level 2)
    const auto p_ara = resolveBidiParagraph("\xd8\xb9\xd8\xb1\xd8\xa8\xd9\x8a 123", BidiDirection::Auto);
    check(p_ara.base_level == 1);
    checkLevelsEqual(p_ara, {1, 1, 1, 1, 1, 2, 2, 2});

    const auto vis = reorderBidiLine(p_ara);
    check(vis.visual_runs.size() == 2);
    check(vis.visual_runs[0].level == 2);
    check(vis.visual_runs[0].start_index == 5);
    check(vis.visual_runs[0].end_index == 8);
    check(vis.visual_runs[1].level == 1);
    check(vis.visual_runs[1].start_index == 0);
    check(vis.visual_runs[1].end_index == 5);

    // W4/W5 numeric separators & terminators in RTL context: "א $1,234+5"
    const auto p_num = resolveBidiParagraph("\xd7\x90 $1,234+5", BidiDirection::Auto);
    check(p_num.base_level == 1);
    checkLevelsEqual(p_num, {1, 1, 2, 2, 2, 2, 2, 2, 2, 2});
}

void checkBidiNestedIsolatesAndStackBounds() {
    // Isolate prevents Hebrew inside RLI..PDI from turning trailing digit into level 2 (W7)
    const std::string with_iso = "a \xe2\x81\xa7\xd7\x90\xe2\x81\xa9 1";
    const auto p_iso = resolveBidiParagraph(with_iso, BidiDirection::Auto);
    check(p_iso.base_level == 0);
    checkLevelsEqual(p_iso, {0, 0, 0, 1, 0, 0, 0});

    // FSI detects RTL inside LTR paragraph and LTR inside RTL paragraph
    const std::string fsi_rtl = "a \xe2\x81\xa8\xd7\x90\xe2\x81\xa9 b";
    checkLevelsEqual(resolveBidiParagraph(fsi_rtl, BidiDirection::Ltr), {0, 0, 0, 1, 0, 0, 0});

    const std::string fsi_ltr = "\xd7\x90 \xe2\x81\xa8" "a" "\xe2\x81\xa9 \xd7\x91";
    checkLevelsEqual(resolveBidiParagraph(fsi_ltr, BidiDirection::Rtl), {1, 1, 1, 2, 1, 1, 1});

    // Nested RLI -> LRI -> RLI
    const std::string nested = "\xe2\x81\xa7\xd7\x90\xe2\x81\xa6" "a"
                               "\xe2\x81\xa7\xd7\x91\xe2\x81\xa9\xe2\x81\xa9\xe2\x81\xa9";
    const auto p_nest = resolveBidiParagraph(nested, BidiDirection::Ltr);
    checkLevelsEqual(p_nest, {0, 1, 1, 2, 2, 3, 2, 1, 0});

    // 125-depth bounded stack overflow check (130 nested LRI + 'a' + 130 PDI)
    std::vector<char32_t> deep;
    for (int i = 0; i < 130; ++i) deep.push_back(0x2067);
    deep.push_back(U'a');
    for (int i = 0; i < 130; ++i) deep.push_back(0x2069);
    deep.push_back(U'b');
    const auto p_deep = resolveBidiParagraph(deep, BidiDirection::Ltr);
    check(p_deep.chars.size() == deep.size());
    check(p_deep.chars[130].level <= 126);
    check(p_deep.chars.back().level == 0);
}

void checkBidiOverridesAndBrackets() {
    // RLO override forces Latin to RTL level 1
    const std::vector<char32_t> rlo{0x202E, U'a', U'b', 0x202C, U'c'};
    const auto p_rlo = resolveBidiParagraph(rlo, BidiDirection::Ltr);
    checkLevelsEqual(p_rlo, {0, 1, 1, 1, 0});

    // N0: LTR base with "(שלום)" -> brackets stay level 0 (not mirrored)
    const auto b_ltr = resolveBidiParagraph("(\xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d)", BidiDirection::Ltr);
    checkLevelsEqual(b_ltr, {0, 1, 1, 1, 1, 0});

    // N0: RTL base with "(abc)" -> brackets resolve to level 1 (mirrored!)
    const auto b_rtl = resolveBidiParagraph("(abc)", BidiDirection::Rtl);
    checkLevelsEqual(b_rtl, {1, 2, 2, 2, 1});
    check(applyBidiMirror(U'(', b_rtl.chars[0].level) == U')');
    check(applyBidiMirror(U')', b_rtl.chars[4].level) == U'(');

    // N0: RTL base with "a (b)" -> prior strong is L, brackets resolve to level 2 (unmirrored)
    const auto b_opp = resolveBidiParagraph("a (b)", BidiDirection::Rtl);
    checkLevelsEqual(b_opp, {2, 2, 2, 2, 2});
    check(applyBidiMirror(U'(', b_opp.chars[2].level) == U'(');

    // N0: Canonical bracket match U+2329 with U+3009
    const std::vector<char32_t> canon{0x2329, U'a', 0x3009};
    checkLevelsEqual(resolveBidiParagraph(canon, BidiDirection::Rtl), {1, 2, 1});

    // N0: 63-entry bracket stack limit (BD16)
    // Exactly 63 nested brackets match and resolve to L (level 2) in RTL base after 'a'
    std::vector<char32_t> exact_63{U'a', U' '};
    for (int i = 0; i < 63; ++i) exact_63.push_back(U'(');
    exact_63.push_back(U'b');
    for (int i = 0; i < 63; ++i) exact_63.push_back(U')');
    const auto p_63 = resolveBidiParagraph(exact_63, BidiDirection::Rtl);
    check(p_63.chars[2].level == 2);
    check(p_63.chars.back().level == 2);

    // 64th unmatched open terminates BD16 while preserving pairs matched before overflow
    std::vector<char32_t> overflow_64{U'a', U' ', U'(', U'b', U')'};
    for (int i = 0; i < 64; ++i) overflow_64.push_back(U'(');
    overflow_64.push_back(U'c');
    for (int i = 0; i < 64; ++i) overflow_64.push_back(U')');
    const auto p_64 = resolveBidiParagraph(overflow_64, BidiDirection::Rtl);
    check(p_64.chars[2].level == 2);
    check(p_64.chars[4].level == 2);
    check(p_64.chars.back().level == 1);
}

void checkBidiL1AndX6EdgeCases() {
    // L1 + UAX #9 §5.2: Retained explicit formatting chars (LRE/RLE/LRO/RLO/PDF) are treated as BN
    // and reset to base_level along with trailing whitespace at line end.
    const std::vector<char32_t> rlo_end{0x202E, U'a', U'b', 0x202C};
    const auto rlo_line = reorderBidiLine(resolveBidiParagraph(rlo_end, BidiDirection::Ltr));
    check(rlo_line.line_levels == std::vector<uint8_t>({0, 1, 1, 0}));

    const std::vector<char32_t> rlo_ws{0x202E, U'a', 0x202C, U' '};
    const auto rlo_ws_line = reorderBidiLine(resolveBidiParagraph(rlo_ws, BidiDirection::Ltr));
    check(rlo_ws_line.line_levels == std::vector<uint8_t>({0, 1, 0, 0}));

    // L1: Isolate formatting chars (LRI/PDI) ARE reset to base_level at wrapped line end
    const std::vector<char32_t> iso_wrap{0x05D0, 0x2066, U'a', 0x2069, 0x05D1};
    const auto iso_para = resolveBidiParagraph(iso_wrap, BidiDirection::Ltr);
    checkLevelsEqual(iso_para, {1, 1, 2, 1, 1});
    const auto iso_line = reorderBidiLine(iso_para, 0, 4);
    check(iso_line.line_levels == std::vector<uint8_t>({1, 1, 2, 0}));

    // X5a/X6a: Enclosing LRO overrides RLI/PDI types to L
    const std::vector<char32_t> lro_iso{
        0x202A, 0x05D0, 0x202C, 0x202D, 0x2067, 0x05D1, 0x2069, 0x202C, 0x202A, U'1', 0x202C,
    };
    const auto p_lro_iso = resolveBidiParagraph(lro_iso, BidiDirection::Ltr);
    check(p_lro_iso.chars[4].level == 2); // RLI overridden to L inside LRO (level 2)
    check(p_lro_iso.chars[6].level == 2); // PDI overridden to L inside LRO (level 2)
    check(p_lro_iso.chars[9].level == 2); // '1' follows strong L -> W7 turns EN to L (level 2)

    // X5b/X6a: Enclosing RLO overrides LRI/PDI types to R
    const std::vector<char32_t> rlo_iso{
        0x202B, U'a', 0x202C, 0x202E, 0x2066, U'b', 0x2069, 0x202C, 0x202B, U'c', 0x202C,
    };
    const auto p_rlo_iso = resolveBidiParagraph(rlo_iso, BidiDirection::Ltr);
    check(p_rlo_iso.chars[4].level == 1); // LRI overridden to R inside RLO (level 1)
    check(p_rlo_iso.chars[6].level == 1); // PDI overridden to R inside RLO (level 1)
}

void checkBidiWrappedLineL1L2AndMultiParagraph() {
    // Paragraph "a אב   ג" (spaces 4..6 are level 1 before wrap, reset to 0 by L1 on wrapped line [0, 7))
    const auto para = resolveBidiParagraph("a \xd7\x90\xd7\x91   \xd7\x92", BidiDirection::Ltr);
    checkLevelsEqual(para, {0, 0, 1, 1, 1, 1, 1, 1});

    const auto line1 = reorderBidiLine(para, 0, 7);
    check(line1.line_levels == std::vector<uint8_t>({0, 0, 1, 1, 0, 0, 0}));
    check(line1.visual_runs.size() == 3);
    check(line1.visual_runs[0].level == 0);
    check(line1.visual_runs[1].level == 1);
    check(line1.visual_runs[2].level == 0);

    // L1 resets whitespace preceding segment separator '\t' to base_level
    const auto tab_para = resolveBidiParagraph("\xd7\x90\xd7\x91 \t\xd7\x92", BidiDirection::Ltr);
    const auto tab_line = reorderBidiLine(tab_para);
    check(tab_line.line_levels == std::vector<uint8_t>({1, 1, 0, 0, 1}));

    // L2 reorderVisualLevels on levels [1, 2, 2, 1] -> [3, 1, 2, 0]
    std::vector<size_t> order;
    const std::array<uint8_t, 4> lvls{1, 2, 2, 1};
    reorderVisualLevels(lvls, order);
    check(order == std::vector<size_t>({3, 1, 2, 0}));

    // P1 multi-paragraph split (CRLF + LF)
    const auto paras = resolveBidiText("Hello\r\n\xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d\nWorld",
                                       BidiDirection::Auto);
    check(paras.size() == 3);
    check(paras[0].base_level == 0);
    check(paras[1].base_level == 1);
    check(paras[2].base_level == 0);
}

void checkGraphemeClusters() {
    check(graphemeBreakOffsets("A\r\nB") == std::vector<size_t>({0, 1, 3, 4}));
    check(graphemeBreakOffsets("e\xcc\x81x") == std::vector<size_t>({0, 3, 4}));

    // ZWJ emoji with skin tone modifier
    const std::string_view tech = "\xf0\x9f\xa7\x91\xf0\x9f\x8f\xbd\xe2\x80\x8d\xf0\x9f\x92\xbb" "x";
    check(graphemeBreakOffsets(tech) == std::vector<size_t>({0, 15, 16}));

    // Family ZWJ chain: man + ZWJ + woman + ZWJ + girl
    const std::string_view fam =
        "\xf0\x9f\x91\xa8\xe2\x80\x8d\xf0\x9f\x91\xa9\xe2\x80\x8d\xf0\x9f\x91\xa7";
    check(segmentGraphemes(fam).size() == 1);

    // Regional indicator pairs (US + FR + lone D)
    const std::string_view flags =
        "\xf0\x9f\x87\xba\xf0\x9f\x87\xb8\xf0\x9f\x87\xab\xf0\x9f\x87\xb7\xf0\x9f\x87\xa9";
    check(graphemeBreakOffsets(flags) == std::vector<size_t>({0, 8, 16, 20}));

    // Indic conjunct (Devanagari Ka + Virama + ZWJ + Ssa) and (Ka + Virama + Ssa)
    const std::string_view indic_zwj = "\xe0\xa4\x95\xe0\xa5\x8d\xe2\x80\x8d\xe0\xa4\xb7" "x";
    check(graphemeBreakOffsets(indic_zwj) == std::vector<size_t>({0, 12, 13}));
    const std::string_view indic_plain = "\xe0\xa4\x95\xe0\xa5\x8d\xe0\xa4\xb7";
    check(segmentGraphemes(indic_plain).size() == 1);

    // Gurmukhi (U+0A15 U+0A4D U+0A16) and Kannada (U+0C95 U+0CCD U+0C96) conjuncts (GB9c)
    const std::string_view gurmukhi = "\xe0\xa8\x95\xe0\xa9\x8d\xe0\xa8\x96";
    check(segmentGraphemes(gurmukhi).size() == 1);
    const std::string_view kannada = "\xe0\xb2\x95\xe0\xb3\x8d\xe0\xb2\x96";
    check(segmentGraphemes(kannada).size() == 1);

    // Hangul Jamo L + V + T
    const std::string_view jamo = "\xe1\x84\x80\xe1\x85\xa1\xe1\x86\xa8" "x";
    check(graphemeBreakOffsets(jamo) == std::vector<size_t>({0, 9, 10}));

    // nextGraphemeCluster / prevGraphemeCluster interior offsets
    check(nextGraphemeCluster("A\r\nB", 1) == 3);
    check(nextGraphemeCluster("A\r\nB", 2) == 3);
    check(prevGraphemeCluster("A\r\nB", 3) == 1);
    check(prevGraphemeCluster("A\r\nB", 2) == 1);
}

void checkBreakPoints(std::string_view text,
                      std::initializer_list<std::pair<size_t, LineBreakOpportunity>> expected) {
    const auto pts = findLineBreakPoints(text);
    check(pts.size() == expected.size());
    size_t i = 0;
    for (const auto& [offset, kind] : expected) {
        check(pts[i].byte_offset == offset);
        check(pts[i].kind == kind);
        ++i;
    }
}

void checkLineBreakMatrix() {
    using Op = LineBreakOpportunity;
    checkBreakPoints("hello world", {{6, Op::Allowed}, {11, Op::Mandatory}});
    checkBreakPoints("A\r\nB", {{3, Op::Mandatory}, {4, Op::Mandatory}});
    checkBreakPoints("a !", {{3, Op::Mandatory}});
    checkBreakPoints("( a", {{3, Op::Mandatory}});
    checkBreakPoints("a\xc2\xa0" "b", {{4, Op::Mandatory}});        // NBSP (GL)
    checkBreakPoints("a\xe2\x81\xa0" "b", {{5, Op::Mandatory}});    // WJ
    checkBreakPoints("foo-bar", {{4, Op::Allowed}, {7, Op::Mandatory}});
    checkBreakPoints("-bar", {{4, Op::Mandatory}});                 // LB20a word-initial hyphen
    checkBreakPoints("$1,234.56%", {{10, Op::Mandatory}});          // LB25 numeric sequence

    // Soft hyphen U+00AD (prohibited before, allowed after)
    checkBreakPoints("super\xc2\xad" "cali", {{7, Op::Allowed}, {11, Op::Mandatory}});

    // CJK ID breaks + CL/OP prohibitions: "漢字。" and "「漢字」"
    checkBreakPoints("\xe6\xbc\xa2\xe5\xad\x97\xe3\x80\x82",
                     {{3, Op::Allowed}, {9, Op::Mandatory}});
    checkBreakPoints("\xe3\x80\x8c\xe6\xbc\xa2\xe5\xad\x97\xe3\x80\x8d",
                     {{6, Op::Allowed}, {12, Op::Mandatory}});

    // Thai SA fallback to AL (no mid-word break) + ZWSP break (LB8)
    const std::string_view thai_word = "\xe0\xb8\xa0\xe0\xb8\xb2\xe0\xb8\xa9\xe0\xb8\xb2";
    checkBreakPoints(thai_word, {{12, Op::Mandatory}});
    const std::string_view thai_zwsp =
        "\xe0\xb8\xa0\xe0\xb8\xb2\xe0\xb8\xa9\xe0\xb8\xb2\xe2\x80\x8b\xe0\xb9\x84\xe0\xb8\x97\xe0\xb8\xa2";
    checkBreakPoints(thai_zwsp, {{15, Op::Allowed}, {24, Op::Mandatory}});

    // ZWJ emoji stays unbroken; RI flags break between pairs only
    const std::string_view emoji = "\xf0\x9f\xa7\x91\xf0\x9f\x8f\xbd\xe2\x80\x8d\xf0\x9f\x92\xbb";
    checkBreakPoints(emoji, {{15, Op::Mandatory}});
    const std::string_view flags =
        "\xf0\x9f\x87\xba\xf0\x9f\x87\xb8\xf0\x9f\x87\xab\xf0\x9f\x87\xb7";
    checkBreakPoints(flags, {{8, Op::Allowed}, {16, Op::Mandatory}});
}

void checkLineBreakRegressions() {
    using Op = LineBreakOpportunity;
    // LB25: "$(" and ")$" allow breaks, while "$1", "$(1)", and "(12)$" prohibit breaks
    const std::array<char32_t, 2> dollar_open{U'$', U'('};
    check(findLineBreaks(dollar_open) == std::vector<Op>({Op::Allowed, Op::Mandatory}));
    const std::array<char32_t, 2> close_dollar{U')', U'$'};
    check(findLineBreaks(close_dollar) == std::vector<Op>({Op::Allowed, Op::Mandatory}));
    const std::array<char32_t, 2> dollar_one{U'$', U'1'};
    check(findLineBreaks(dollar_one) == std::vector<Op>({Op::Prohibited, Op::Mandatory}));
    const std::array<char32_t, 4> dollar_paren_num{U'$', U'(', U'1', U')'};
    check(findLineBreaks(dollar_paren_num) ==
          std::vector<Op>({Op::Prohibited, Op::Prohibited, Op::Prohibited, Op::Mandatory}));
    const std::array<char32_t, 5> paren_num_dollar{U'(', U'1', U'2', U')', U'$'};
    check(findLineBreaks(paren_num_dollar) ==
          std::vector<Op>({Op::Prohibited, Op::Prohibited, Op::Prohibited, Op::Prohibited,
                           Op::Mandatory}));

    // Middle Dot U+00B7 (BA): allow break after middle dot in "a·b"
    const std::array<char32_t, 3> middle_dot{U'a', 0x00B7, U'b'};
    check(findLineBreaks(middle_dot) ==
          std::vector<Op>({Op::Prohibited, Op::Allowed, Op::Mandatory}));

    // LB30: East Asian Halfwidth OP (U+FF62) allows break after AL, while ASCII '(' prohibits it
    const std::array<char32_t, 2> hw_op{U'A', 0xFF62};
    check(findLineBreaks(hw_op) == std::vector<Op>({Op::Allowed, Op::Mandatory}));
    const std::array<char32_t, 2> ascii_op{U'A', U'('};
    check(findLineBreaks(ascii_op) == std::vector<Op>({Op::Prohibited, Op::Mandatory}));
}

void checkMalformedUtf8Safety() {
    const std::array<std::string_view, 7> samples{{
        "\xc0\xaf" "abc",
        "\xe0\x80\x80" "x",
        "\xf0\x9f",
        "\xe2\x82",
        "\x80\xbf\xfe\xff",
        "\xed\xa0\x80\xd7\x90",
        "",
    }};
    for (std::string_view s : samples) {
        (void)detectParagraphLevel(s, BidiDirection::Auto);
        const auto para = resolveBidiParagraph(s, BidiDirection::Auto);
        const auto vis = reorderBidiLine(para);
        check(vis.line_levels.size() == para.chars.size());
        (void)resolveBidiText(s, BidiDirection::Auto);

        const auto offsets = graphemeBreakOffsets(s);
        if (s.empty()) {
            check(offsets.empty());
        } else {
            check(offsets.front() == 0);
            check(offsets.back() == s.size());
            check(nextGraphemeCluster(s, 0) > 0);
            check(prevGraphemeCluster(s, s.size()) < s.size());
        }

        const auto breaks = findLineBreakPoints(s);
        if (s.empty()) {
            check(breaks.empty());
        } else {
            check(breaks.back().byte_offset == s.size());
            check(breaks.back().kind == LineBreakOpportunity::Mandatory);
        }
    }
}

} // namespace

int main() {
    checkTableBudget();
    checkBidiPropertyClasses();
    checkBracketsAndMirroring();
    checkScriptsAndJoining();
    checkHangulAndEastAsianProperties();
    checkBidiParagraphDetection();
    checkBidiMixedScriptsAndDigits();
    checkBidiNestedIsolatesAndStackBounds();
    checkBidiOverridesAndBrackets();
    checkBidiL1AndX6EdgeCases();
    checkBidiWrappedLineL1L2AndMultiParagraph();
    checkGraphemeClusters();
    checkLineBreakMatrix();
    checkLineBreakRegressions();
    checkMalformedUtf8Safety();
    return 0;
}
