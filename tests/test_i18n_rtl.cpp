// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/gfx/text_layout.h>
#include <nuski/i18n/i18n.h>
#include <nuski/ui/overlays.h>
#include <nuski/ui/text_controls.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <source_location>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace nuski;
using namespace nuski::gfx;
using namespace nuski::i18n;
using namespace nuski::ui;

// Compile-time verification of constexpr CLDR plural rules and localeIsRtl
static_assert(supportedPluralLocaleCount() >= 50);
static_assert(pluralCardinal("en", DecimalOperand::fromInt(1)) == PluralCategory::One);
static_assert(pluralCardinal("en", DecimalOperand::parse("1.0")) == PluralCategory::Other);
static_assert(pluralCardinal("ru", 1) == PluralCategory::One);
static_assert(pluralCardinal("ru", 2) == PluralCategory::Few);
static_assert(pluralCardinal("ru", 5) == PluralCategory::Many);
static_assert(pluralCardinal("ru", 21) == PluralCategory::One);
static_assert(pluralCardinal("ar", 0) == PluralCategory::Zero);
static_assert(pluralCardinal("ar", 1) == PluralCategory::One);
static_assert(pluralCardinal("ar", 2) == PluralCategory::Two);
static_assert(pluralCardinal("ar", 3) == PluralCategory::Few);
static_assert(pluralCardinal("ar", 11) == PluralCategory::Many);
static_assert(pluralCardinal("ar", 100) == PluralCategory::Other);
static_assert(pluralCardinal("he", 0) == PluralCategory::Other);
static_assert(pluralCardinal("he", 1) == PluralCategory::One);
static_assert(pluralCardinal("he", 2) == PluralCategory::Two);
static_assert(pluralCardinal("he", DecimalOperand::parse("0.5")) == PluralCategory::One);
static_assert(pluralCardinal("pa", 0) == PluralCategory::One);
static_assert(pluralCardinal("pa", 1) == PluralCategory::One);
static_assert(pluralCardinal("pa", DecimalOperand::parse("0.5")) == PluralCategory::Other);
static_assert(pluralCardinal("pa", 2) == PluralCategory::Other);
static_assert(pluralCardinal("zu", 0) == PluralCategory::One);
static_assert(pluralCardinal("zz", 0) == PluralCategory::Other);
static_assert(pluralOrdinal("en", 1) == PluralCategory::One);
static_assert(pluralOrdinal("en", 2) == PluralCategory::Two);
static_assert(pluralOrdinal("en", 3) == PluralCategory::Few);
static_assert(pluralOrdinal("en", 11) == PluralCategory::Other);
static_assert(pluralOrdinal("zz", 1) == PluralCategory::Other);
static_assert(localeIsRtl("ar-EG"));
static_assert(localeIsRtl("he-IL"));
static_assert(!localeIsRtl("en-US"));
static_assert(!localeIsRtl("az-Latn"));
static_assert(localeIsRtl("az-Arab"));

namespace {

using Bytes = std::vector<uint8_t>;
using Table = std::pair<std::string_view, Bytes>;

void check(bool condition, std::source_location where = std::source_location::current()) {
    if (condition) return;
    std::cerr << where.file_name() << ':' << where.line() << " failed\n";
    std::exit(1);
}

void putU16(Bytes& out, uint16_t v) {
    out.push_back(uint8_t(v >> 8));
    out.push_back(uint8_t(v));
}

void putU32(Bytes& out, uint32_t v) {
    putU16(out, uint16_t(v >> 16));
    putU16(out, uint16_t(v & 0xffff));
}

void setU16(Bytes& out, size_t at, uint16_t v) {
    out[at] = uint8_t(v >> 8);
    out[at + 1] = uint8_t(v);
}

void setU32(Bytes& out, size_t at, uint32_t v) {
    setU16(out, at, uint16_t(v >> 16));
    setU16(out, at + 2, uint16_t(v & 0xffff));
}

void appendBytes(Bytes& dst, const Bytes& src) {
    dst.insert(dst.end(), src.begin(), src.end());
}

Bytes packSfnt(std::span<const Table> tables) {
    Bytes out(12 + tables.size() * 16, 0);
    setU32(out, 0, 0x00010000u);
    setU16(out, 4, uint16_t(tables.size()));
    for (size_t i = 0; i < tables.size(); ++i) {
        const size_t rec = 12 + i * 16;
        std::copy(tables[i].first.begin(), tables[i].first.end(), out.begin() + rec);
        setU32(out, rec + 8, uint32_t(out.size()));
        setU32(out, rec + 12, uint32_t(tables[i].second.size()));
        appendBytes(out, tables[i].second);
        while (out.size() % 4) out.push_back(0);
    }
    return out;
}

Bytes makeRectGlyph() {
    Bytes glyf;
    for (int w : {1, 0, 0, 400, 600, 3, 0}) putU16(glyf, uint16_t(w));
    glyf.insert(glyf.end(), {0x31, 0x21, 0x11, 0x21});
    for (int w : {400, -400, 600}) putU16(glyf, uint16_t(w));
    while (glyf.size() % 4) glyf.push_back(0);
    return glyf;
}

Bytes makeBidiCmap12() {
    struct Group {
        uint32_t lo, hi, gid;
    };
    constexpr std::array<Group, 7> groups{{
        {0x0020, 0x0020, 1},
        {0x0028, 0x0029, 2},
        {0x002d, 0x002d, 105},
        {0x0030, 0x0039, 4},
        {0x0061, 0x007a, 14},
        {0x05d0, 0x05ea, 40},
        {0x0627, 0x064a, 67},
    }};
    Bytes out;
    for (uint16_t w : {uint16_t(0), uint16_t(1), uint16_t(3), uint16_t(10)}) putU16(out, w);
    putU32(out, 12);
    putU16(out, 12);
    putU16(out, 0);
    putU32(out, uint32_t(16 + groups.size() * 12));
    putU32(out, 0);
    putU32(out, uint32_t(groups.size()));
    for (const auto& g : groups) {
        putU32(out, g.lo);
        putU32(out, g.hi);
        putU32(out, g.gid);
    }
    return out;
}

Bytes makeSingleSubstLookup(uint16_t fromGlyph, uint16_t toGlyph) {
    Bytes out;
    // Lookup header: type=1, flag=0, subtableCount=1, subtableOffset=8
    for (uint16_t w : {uint16_t(1), uint16_t(0), uint16_t(1), uint16_t(8)}) putU16(out, w);
    // SingleSubst format 2: format=2, coverageOffset=8, glyphCount=1, subst=toGlyph
    for (uint16_t w : {uint16_t(2), uint16_t(8), uint16_t(1), toGlyph}) putU16(out, w);
    // Coverage format 1: format=1, glyphCount=1, glyph=fromGlyph
    for (uint16_t w : {uint16_t(1), uint16_t(1), fromGlyph}) putU16(out, w);
    return out;
}

Bytes makeArabicGsub() {
    Bytes scripts;
    putU16(scripts, 1);
    putU32(scripts, otTag("arab"));
    putU16(scripts, 8);
    // Script table at 8: defaultLangSysOffset=4, langSysCount=0
    putU16(scripts, 4);
    putU16(scripts, 0);
    // LangSys at 12: lookupOrder=0, req=0xffff, featureCount=2, indices={0, 1}
    for (uint16_t w : {uint16_t(0), uint16_t(0xffff), uint16_t(2), uint16_t(0), uint16_t(1)}) {
        putU16(scripts, w);
    }

    Bytes features;
    putU16(features, 2);
    putU32(features, otTag("fina"));
    putU16(features, 14);
    putU32(features, otTag("init"));
    putU16(features, 20);
    // Feature 0 ("fina") -> lookup 1
    for (uint16_t w : {uint16_t(0), uint16_t(1), uint16_t(1)}) putU16(features, w);
    // Feature 1 ("init") -> lookup 0
    for (uint16_t w : {uint16_t(0), uint16_t(1), uint16_t(0)}) putU16(features, w);

    const Bytes l0 = makeSingleSubstLookup(68, 103); // Beh -> Beh_init
    const Bytes l1 = makeSingleSubstLookup(68, 104); // Beh -> Beh_fina
    Bytes lookups;
    putU16(lookups, 2);
    putU16(lookups, 6);
    putU16(lookups, uint16_t(6 + l0.size()));
    appendBytes(lookups, l0);
    appendBytes(lookups, l1);

    Bytes gsub;
    putU16(gsub, 1);
    putU16(gsub, 0);
    putU16(gsub, 10);
    putU16(gsub, uint16_t(10 + scripts.size()));
    putU16(gsub, uint16_t(10 + scripts.size() + features.size()));
    appendBytes(gsub, scripts);
    appendBytes(gsub, features);
    appendBytes(gsub, lookups);
    return gsub;
}

FontFace makeBidiTestFace() {
    constexpr uint16_t kGlyphCount = 106;
    Bytes head(54, 0), hhea(36, 0), maxp, hmtx, loca, glyf;
    setU32(head, 12, 0x5f0f3cf5u);
    setU16(head, 18, 1000);
    setU16(hhea, 4, 800);
    setU16(hhea, 6, uint16_t(-200));
    setU16(hhea, 34, 1); // 1 long hor metric -> every glyph gets advance 500
    putU32(maxp, 0x00010000u);
    putU16(maxp, kGlyphCount);
    putU16(hmtx, 500);
    putU16(hmtx, 0);
    for (uint16_t i = 1; i < kGlyphCount; ++i) putU16(hmtx, 0);

    const Bytes rect = makeRectGlyph();
    uint16_t wordOffset = 0;
    for (uint16_t i = 0; i < kGlyphCount; ++i) {
        putU16(loca, wordOffset);
        if (i >= 2) {
            appendBytes(glyf, rect);
            wordOffset = uint16_t(wordOffset + rect.size() / 2);
        }
    }
    putU16(loca, wordOffset);

    std::vector<Table> tables{
        {"head", head}, {"hhea", hhea}, {"maxp", maxp}, {"hmtx", hmtx},
        {"cmap", makeBidiCmap12()}, {"loca", loca}, {"glyf", glyf}, {"GSUB", makeArabicGsub()},
    };
    auto face = FontFace::load(packSfnt(tables));
    check(face.has_value());
    return std::move(*face);
}

// ---------------------------------------------------------------------------
// 1. Mixed Arabic/Hebrew/Latin BiDi shaping, L4 mirroring & wrapped L1-L2
// ---------------------------------------------------------------------------

void testArabicAndHebrewShaping(const FontFace& face) {
    // Two Arabic Behs (U+0628 U+0628): GSUB produces [init=103, fina=104], then RTL reverses to [104, 103]
    const std::string twoBeh = "\xd8\xa8\xd8\xa8";
    const auto arRun = TextLayout::shape(twoBeh, face, 20.0);
    check(arRun.isRtl());
    check(arRun.base_level == 1);
    check(arRun.glyphs.size() == 2);
    check(arRun.glyphs[0].glyph_id == 104 && arRun.glyphs[0].cluster_byte == 2);
    check(arRun.glyphs[1].glyph_id == 103 && arRun.glyphs[1].cluster_byte == 0);
    check(std::abs(arRun.width() - 20.0) < 0.01);

    // Pure Hebrew "שלום" (4 chars, 8 bytes): visual left-to-right is ם(53), ו(45), ל(52), ש(65)
    const std::string shalom = "\xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d";
    const auto hebRun = TextLayout::shape(shalom, face, 20.0);
    check(hebRun.isRtl());
    check(hebRun.glyphs.size() == 4);
    check(hebRun.glyphs[0].glyph_id == 53 && hebRun.glyphs[0].cluster_byte == 6);
    check(hebRun.glyphs[1].glyph_id == 45 && hebRun.glyphs[1].cluster_byte == 4);
    check(hebRun.glyphs[2].glyph_id == 52 && hebRun.glyphs[2].cluster_byte == 2);
    check(hebRun.glyphs[3].glyph_id == 65 && hebRun.glyphs[3].cluster_byte == 0);
    // Visual left is logical end (byte 8 at x=0); visual right is logical start (byte 0 at x=40)
    check(hebRun.caretX26_6(8, CaretAffinity::Upstream) == 0);
    check(hebRun.caretX26_6(0, CaretAffinity::Downstream) == 40 * 64);

    // L4 mirroring: "(abc)" under forced BidiDirection::Rtl mirrors '(' -> ')' and ')' -> '('
    TextShapeParams rtlParams;
    rtlParams.direction = BidiDirection::Rtl;
    const auto mirRun = TextLayout::shape("(abc)", face, 20.0, rtlParams);
    check(mirRun.isRtl());
    check(mirRun.glyphs.size() == 5);
    // Visual order: mirrored ')' (glyph 2, '(') at left, then 'a','b','c' (LTR level 2), then mirrored '(' (glyph 3, ')') at right
    check(mirRun.glyphs[0].glyph_id == face.glyphId(U'('));
    check(mirRun.glyphs[1].glyph_id == face.glyphId(U'a'));
    check(mirRun.glyphs[2].glyph_id == face.glyphId(U'b'));
    check(mirRun.glyphs[3].glyph_id == face.glyphId(U'c'));
    check(mirRun.glyphs[4].glyph_id == face.glyphId(U')'));
}

void testMixedBidiRunsAndWrapping(const FontFace& face) {
    // Mixed LTR base: "ab שלום cd" (14 bytes: "ab " [0..3), "שלום" [3..11), " cd" [11..14))
    const std::string mixed = "ab \xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d cd";
    const auto run = TextLayout::shape(mixed, face, 20.0);
    check(!run.isRtl());
    check(run.glyphs.size() == 10);
    check(run.glyphs[0].glyph_id == face.glyphId(U'a'));
    check(run.glyphs[1].glyph_id == face.glyphId(U'b'));
    check(run.glyphs[2].glyph_id == face.glyphId(U' '));
    // Reversed Hebrew inside LTR paragraph
    check(run.glyphs[3].glyph_id == 53); // ם
    check(run.glyphs[4].glyph_id == 45); // ו
    check(run.glyphs[5].glyph_id == 52); // ל
    check(run.glyphs[6].glyph_id == 65); // ש
    check(run.glyphs[7].glyph_id == face.glyphId(U' '));
    check(run.glyphs[8].glyph_id == face.glyphId(U'c'));
    check(run.glyphs[9].glyph_id == face.glyphId(U'd'));

    // Split caret at byte 3: Upstream (end of "ab ") is at x=30; Downstream (start of "שלום") is at x=70
    check(run.caretX26_6(3, CaretAffinity::Upstream) == 30 * 64);
    check(run.caretX26_6(3, CaretAffinity::Downstream) == 70 * 64);
    // Split caret at byte 11: Upstream (end of "שלום") is at x=30; Downstream (start of " cd") is at x=70
    check(run.caretX26_6(11, CaretAffinity::Upstream) == 30 * 64);
    check(run.caretX26_6(11, CaretAffinity::Downstream) == 70 * 64);

    // Per-line L1-L2 wrapping on RTL paragraph: "שלום 123 עربي" wrapped to ~90px -> 2 lines
    const std::string rtlPara =
        "\xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d 123 \xd8\xb9\xd8\xb1\xd8\xa8\xd9\x8a";
    const auto wrapped = TextLayout::wrap(rtlPara, face, 20.0, 90.0);
    check(wrapped.isRtl());
    check(wrapped.lines.size() == 2);
    check(wrapped.lines[0].isRtl());
    check(wrapped.lines[1].isRtl());
    // Line 0: "שלום 123" -> visually "123" (level 2 LTR) on the LEFT, then " " and reversed "שלום" on the RIGHT!
    const auto& l0 = wrapped.lines[0].run.glyphs;
    check(l0.size() == 8);
    check(l0[0].glyph_id == face.glyphId(U'1'));
    check(l0[1].glyph_id == face.glyphId(U'2'));
    check(l0[2].glyph_id == face.glyphId(U'3'));
    check(l0[7].glyph_id == 65); // ש at visual rightmost
    // Line 1: Arabic "عربي" reversed visually (ي on left, ع on right)
    const auto& l1 = wrapped.lines[1].run.glyphs;
    check(l1.size() == 4);
    check(l1[0].glyph_id == face.glyphId(0x064A)); // ي
    check(l1[3].glyph_id == face.glyphId(0x0639)); // ع
}

// ---------------------------------------------------------------------------
// 2. Discontiguous selection rects & visualStepCaret
// ---------------------------------------------------------------------------

void testDiscontiguousSelectionAndVisualStepping(const FontFace& face) {
    const std::string mixed = "ab \xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d cd";
    const auto run = TextLayout::shape(mixed, face, 20.0);

    // Selecting logical [1, 7) = "b של" spans LTR [10..30] AND RTL right half [50..70] -> 2 rects!
    const auto rectsA = run.selectionRects(1, 7);
    check(rectsA.size() == 2);
    check(std::abs(rectsA[0].x0 - 10.0) < 0.01);
    check(std::abs(rectsA[0].x1 - 30.0) < 0.01);
    check(std::abs(rectsA[1].x0 - 50.0) < 0.01);
    check(std::abs(rectsA[1].x1 - 70.0) < 0.01);

    // Selecting logical [5, 13) = "לום c" spans RTL left [30..60] AND LTR [70..90] -> 2 rects!
    const auto rectsB = run.selectionRects(5, 13);
    check(rectsB.size() == 2);
    check(std::abs(rectsB[0].x0 - 30.0) < 0.01);
    check(std::abs(rectsB[0].x1 - 60.0) < 0.01);
    check(std::abs(rectsB[1].x0 - 70.0) < 0.01);
    check(std::abs(rectsB[1].x1 - 90.0) < 0.01);

    // Selecting entire line merges cleanly into 1 contiguous rect [0..100]
    const auto rectsAll = run.selectionRects(0, mixed.size());
    check(rectsAll.size() == 1);
    check(std::abs(rectsAll[0].x0 - 0.0) < 0.01);
    check(std::abs(rectsAll[0].x1 - 100.0) < 0.01);

    // Visual stepping left-to-right across all 10 clusters visits strictly increasing X
    size_t pos = 0;
    CaretAffinity aff = CaretAffinity::Downstream;
    int64_t prevX = run.caretX26_6(pos, aff);
    for (int step = 0; step < 10; ++step) {
        pos = run.visualStepCaret(pos, 1, &aff);
        const int64_t curX = run.caretX26_6(pos, aff);
        check(curX > prevX);
        prevX = curX;
    }
    check(pos == mixed.size());

    // Visual stepping right-to-left returns monotonically to 0
    for (int step = 0; step < 10; ++step) {
        pos = run.visualStepCaret(pos, -1, &aff);
        const int64_t curX = run.caretX26_6(pos, aff);
        check(curX < prevX);
        prevX = curX;
    }
    check(pos == 0);
    check(prevX == 0);
}

// ---------------------------------------------------------------------------
// 3. Full RTL & BiDi editing in LineEdit
// ---------------------------------------------------------------------------

struct EditScene {
    gfx::DrawList list;
    UiContext c;
    OverlayStack root;
    explicit EditScene(FontFace face) : c(std::move(face)) { root.role = SemanticRole::Window; }
    void frame(float w = 320, float h = 40) { c.RenderFrame(root, list, w, h, 1.f); }
    void key(Key k, uint8_t mods = 0) {
        KeyEvent e;
        e.key = k;
        e.mods = mods;
        e.pressed = true;
        check(c.dispatch(root, e));
    }
};

std::vector<std::pair<float, float>> collectColorRectsX(const DrawList& list, Color color) {
    const auto expected = UiContext::rgba(color).premultiply().pack();
    std::vector<std::pair<float, float>> spans;
    for (const auto& p : list.prims()) {
        if (p.kind == uint8_t(PrimKind::RoundedRect) && p.fill_rgba == expected) {
            spans.emplace_back(p.x0, p.x1);
        }
    }
    return spans;
}

void testLineEditRtlNavigationAndAlignment(const FontFace& face) {
    const std::string shalom = "\xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d"; // 4 Hebrew chars, 8 bytes
    EditScene s(face);
    auto& edit = s.root.emplace<LineEdit>(shalom);
    s.frame(320, 40);
    s.c.focus(&edit);
    check(edit.cursor() == 8); // Starts at logical end (visual left of RTL word)

    // In pure RTL, Right arrow moves visually right -> logically backward (8 -> 6 -> 4 -> 2 -> 0)
    s.key(Key::Right);
    check(edit.cursor() == 6);
    s.key(Key::Right);
    check(edit.cursor() == 4);
    // Left arrow moves visually left -> logically forward (4 -> 6)
    s.key(Key::Left);
    check(edit.cursor() == 6);
    // Logical Backspace deletes the grapheme logically before cursor (ו at bytes [4..6))
    s.key(Key::Backspace);
    check(edit.text() == "\xd7\xa9\xd7\x9c\xd7\x9d");
    check(edit.cursor() == 4);

    // RTL paragraph right-alignment: rendered glyphs sit near right edge of 320px box!
    s.frame(320, 40);
    float minGlyphX = 1e9f;
    float maxGlyphX = -1e9f;
    for (const auto& p : s.list.prims()) {
        if (p.kind == uint8_t(PrimKind::GlyphMask)) {
            minGlyphX = std::min(minGlyphX, p.x0);
            maxGlyphX = std::max(maxGlyphX, p.x1);
        }
    }
    check(minGlyphX > 200.f); // Right-aligned inside 320px box, NOT near x=8!
    check(maxGlyphX <= 316.f);
}

void testLineEditMixedBidiSelectionAndSplitCaret(const FontFace& face) {
    const std::string mixed = "ab \xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d cd";
    EditScene s(face);
    auto& edit = s.root.emplace<LineEdit>(mixed);
    s.frame(320, 40);
    s.c.focus(&edit);

    // Visual navigation across LTR -> RTL -> LTR boundary
    edit.select(0, 0);
    for (int i = 0; i < 3; ++i) s.key(Key::Right);
    check(edit.cursor() == 3);
    check(edit.caretAffinity() == CaretAffinity::Upstream);
    // Next visual Right crosses into RTL run ("ם" -> byte 9)!
    s.key(Key::Right);
    check(edit.cursor() == 9);
    s.key(Key::Right);
    check(edit.cursor() == 7);

    // Discontiguous selection painting for logical [1, 7) ("b של")
    edit.select(1, 7);
    s.frame(320, 40);
    const auto selRects = collectColorRectsX(s.list, s.c.theme.selection);
    check(selRects.size() == 2);
    check(selRects[0].second < selRects[1].first);

    // Split caret indicator painted at BiDi run boundary (byte 3)
    edit.select(3, 3);
    s.frame(320, 40);
    const auto accentRects = collectColorRectsX(s.list, s.c.theme.accent);
    check(!accentRects.empty());
}

void testMixedBidiMultilineArrowNav(const FontFace& face) {
    const std::string text = "a\xd7\x90" "b\nc";
    EditScene s(face);
    auto& edit = s.root.emplace<TextEdit>(text);
    s.frame(320, 80);
    s.c.focus(&edit);
    edit.select(0, 0);

    // Visual Right steps cleanly across the BiDi boundary without jumping to line 2
    s.key(Key::Right);
    check(edit.cursor() == 1);
    check(edit.caretAffinity() == CaretAffinity::Upstream);
    s.key(Key::Right);
    check(edit.cursor() == 1);
    check(edit.caretAffinity() == CaretAffinity::Downstream);
    s.key(Key::Right);
    check(edit.cursor() == 4);
    check(edit.caretAffinity() == CaretAffinity::Upstream);
    s.key(Key::Right);
    check(edit.cursor() == 5);
    check(edit.caretAffinity() == CaretAffinity::Downstream);

    // Visual Left returns across the BiDi boundary without jumping lines early
    s.key(Key::Left);
    check(edit.cursor() == 4);
    check(edit.caretAffinity() == CaretAffinity::Upstream);
    s.key(Key::Left);
    check(edit.cursor() == 3);
    check(edit.caretAffinity() == CaretAffinity::Downstream);
    s.key(Key::Left);
    check(edit.cursor() == 3);
    check(edit.caretAffinity() == CaretAffinity::Upstream);
    s.key(Key::Left);
    check(edit.cursor() == 0);
    check(edit.caretAffinity() == CaretAffinity::Downstream);

    // Shift+Right does not select across the newline at the BiDi boundary
    s.key(Key::Right, window::ModShift);
    check(edit.selectedText() == "a");
    s.key(Key::Right, window::ModShift);
    check(edit.selectedText() == "a");
    check(edit.cursor() == 1);
    check(edit.caretAffinity() == CaretAffinity::Downstream);
    s.key(Key::Right, window::ModShift);
    check(edit.selectedText() == "a\xd7\x90" "b");
    check(edit.cursor() == 4);
    s.key(Key::Right, window::ModShift);
    check(edit.selectedText() == "a\xd7\x90" "b\n");
    check(edit.cursor() == 5);

    // Guard visualStepCaret against INT_MIN / INT_MAX without signed overflow
    const auto run = TextLayout::shape("a\xd7\x90" "b", face, 20.0);
    CaretAffinity aff = CaretAffinity::Upstream;
    check(run.visualStepCaret(4, std::numeric_limits<int>::min(), &aff) == 0);
    check(run.visualStepCaret(0, std::numeric_limits<int>::max(), &aff) == 4);
}

size_t countGlyphPrims(const DrawList& list) {
    size_t count = 0;
    for (const auto& p : list.prims()) {
        if (p.kind == uint8_t(PrimKind::GlyphMask)) ++count;
    }
    return count;
}

std::vector<float> collectCaretRectsX(const DrawList& list, Color color) {
    const auto expected = UiContext::rgba(color).premultiply().pack();
    std::vector<float> xs;
    for (const auto& p : list.prims()) {
        if (p.kind == uint8_t(PrimKind::RoundedRect) && p.fill_rgba == expected &&
            std::abs((p.x1 - p.x0) - 1.f) < 0.01f && (p.y1 - p.y0) > 10.f) {
            xs.push_back(p.x0);
        }
    }
    return xs;
}

void testUnicodeLineSeparatorVisibility(const FontFace& face) {
    EditScene multi(face);
    auto& area = multi.root.emplace<TextEdit>("abc\xe2\x80\xa8" "def");
    check(area.text() == "abc\ndef");
    multi.frame(320, 80);
    check(countGlyphPrims(multi.list) == 6);

    area.setText("x\xe2\x80\xa9" "y\xc2\x85" "z");
    check(area.text() == "x\ny\nz");
    multi.frame(320, 90);
    check(countGlyphPrims(multi.list) == 3);

    EditScene single(face);
    auto& line = single.root.emplace<LineEdit>("abc\xe2\x80\xa8" "def");
    check(line.text() == "abc def");
    single.frame(320, 40);
    check(countGlyphPrims(single.list) == 6);
}

void testImePreeditCommitCaretReset(const FontFace& face) {
    EditScene s(face);
    auto& edit = s.root.emplace<LineEdit>("abcdef");
    s.frame(320, 40);
    s.c.focus(&edit);
    edit.select(0, 0);
    s.frame(320, 40);
    const auto baseCarets = collectCaretRectsX(s.list, s.c.theme.text);
    check(baseCarets.size() == 1);
    const float caretAt0 = baseCarets[0];

    // Preedit sets preeditCursor_ = 3, then Escape clears preedit_
    check(s.c.dispatch(s.root, window::ImePreeditEvent{"xyz", 0, 3}));
    s.frame(320, 40);
    s.key(Key::Escape);
    check(edit.preedit().empty() && edit.cursor() == 0);
    s.frame(320, 40);
    const auto afterEsc = collectCaretRectsX(s.list, s.c.theme.text);
    check(afterEsc.size() == 1 && std::abs(afterEsc[0] - caretAt0) < 0.01f);

    // Preedit followed by text commit resets preeditCursor_ so caret sits right after committed text
    check(s.c.dispatch(s.root, window::ImePreeditEvent{"xyz", 0, 3}));
    check(s.c.dispatch(s.root, window::TextInputEvent{"ab"}));
    check(edit.text() == "ababcdef" && edit.cursor() == 2 && edit.preedit().empty());
    s.frame(320, 40);
    const auto afterCommit = collectCaretRectsX(s.list, s.c.theme.text);
    const float expectedAt2 = caretAt0 + float(TextLayout::measure("ab", face, 14.0).width);
    check(afterCommit.size() == 1 && std::abs(afterCommit[0] - expectedAt2) < 0.1f);
}

void testSoftHyphenRtlAndLtrWrapping(const FontFace& face) {
    // RTL soft hyphen: hyphen must be inserted on visual LEFT edge (glyphs.front())
    const std::string rtlSoft =
        "\xd7\xa9\xd7\x9c\xd7\x95\xc2\xad\xd7\x9d\xd7\xa2\xd7\x9b";
    const auto rtlWrap = TextLayout::wrap(rtlSoft, face, 20.0, 45.0);
    check(rtlWrap.lines.size() == 2);
    const auto& r0 = rtlWrap.lines[0].run;
    check(r0.isRtl());
    check(r0.glyphs.size() == 4);
    check(r0.glyphs.front().glyph_id == face.glyphId(U'-'));
    check(r0.glyphs.back().glyph_id == face.glyphId(0x05e9));
    check(std::abs(r0.width() - 40.0) < 0.01);
    check(r0.clusters.front().x0_26_6 == 0);
    check(r0.clusters.front().x1_26_6 == 10 * 64);
    check(r0.clusters.back().x1_26_6 == 40 * 64);
    check(r0.stops.front().x_26_6 == 0);
    check(r0.stops.back().x_26_6 == 40 * 64);
    check(r0.caretX26_6(0, CaretAffinity::Downstream) == 40 * 64);
    check(r0.caretX26_6(8, CaretAffinity::Upstream) == 0);

    // LTR soft hyphen: hyphen must be inserted on visual RIGHT edge (glyphs.back())
    const std::string ltrSoft = "abc\xc2\xad" "def";
    const auto ltrWrap = TextLayout::wrap(ltrSoft, face, 20.0, 45.0);
    check(ltrWrap.lines.size() == 2);
    const auto& l0 = ltrWrap.lines[0].run;
    check(!l0.isRtl());
    check(l0.glyphs.size() == 4);
    check(l0.glyphs.back().glyph_id == face.glyphId(U'-'));
    check(std::abs(l0.width() - 40.0) < 0.01);
    check(l0.clusters.back().x0_26_6 == 30 * 64);
    check(l0.clusters.back().x1_26_6 == 40 * 64);
    check(l0.stops.back().x_26_6 == 40 * 64);
    check(l0.caretX26_6(5, CaretAffinity::Upstream) == 40 * 64);
}

// ---------------------------------------------------------------------------
// 4. CLDR Cardinal & Ordinal Plural Rules (50+ locales)
// ---------------------------------------------------------------------------

void testCldrPluralsCoreLocales() {
    // English: 1 vs 1.0 differ properly via visible fraction digits!
    check(pluralCardinal("en", DecimalOperand::fromInt(0)) == PluralCategory::Other);
    check(pluralCardinal("en", DecimalOperand::fromInt(1)) == PluralCategory::One);
    check(pluralCardinal("en", DecimalOperand::parse("1.0")) == PluralCategory::Other);
    check(pluralCardinal("en", DecimalOperand::fromDouble(1.0, 1)) == PluralCategory::Other);
    check(pluralCardinal("en", DecimalOperand::fromDouble(1.0, 0)) == PluralCategory::One);
    check(pluralCardinal("en", DecimalOperand::fromInt(2)) == PluralCategory::Other);

    // English ordinals
    check(pluralOrdinal("en", 1) == PluralCategory::One);
    check(pluralOrdinal("en", 2) == PluralCategory::Two);
    check(pluralOrdinal("en", 3) == PluralCategory::Few);
    check(pluralOrdinal("en", 4) == PluralCategory::Other);
    check(pluralOrdinal("en", 11) == PluralCategory::Other);
    check(pluralOrdinal("en", 12) == PluralCategory::Other);
    check(pluralOrdinal("en", 13) == PluralCategory::Other);
    check(pluralOrdinal("en", 21) == PluralCategory::One);
    check(pluralOrdinal("en", 22) == PluralCategory::Two);
    check(pluralOrdinal("en", 23) == PluralCategory::Few);

    // Russian: 1 / 2 / 5 / 21 + teens + decimals
    check(pluralCardinal("ru", 1) == PluralCategory::One);
    check(pluralCardinal("ru", 2) == PluralCategory::Few);
    check(pluralCardinal("ru", 4) == PluralCategory::Few);
    check(pluralCardinal("ru", 5) == PluralCategory::Many);
    check(pluralCardinal("ru", 11) == PluralCategory::Many);
    check(pluralCardinal("ru", 14) == PluralCategory::Many);
    check(pluralCardinal("ru", 21) == PluralCategory::One);
    check(pluralCardinal("ru", 22) == PluralCategory::Few);
    check(pluralCardinal("ru", 25) == PluralCategory::Many);
    check(pluralCardinal("ru", DecimalOperand::parse("1.5")) == PluralCategory::Other);

    // Arabic: all 6 categories (0/1/2/3/11/100)
    check(pluralCardinal("ar", 0) == PluralCategory::Zero);
    check(pluralCardinal("ar", 1) == PluralCategory::One);
    check(pluralCardinal("ar", 2) == PluralCategory::Two);
    check(pluralCardinal("ar", 3) == PluralCategory::Few);
    check(pluralCardinal("ar", 10) == PluralCategory::Few);
    check(pluralCardinal("ar", 11) == PluralCategory::Many);
    check(pluralCardinal("ar", 99) == PluralCategory::Many);
    check(pluralCardinal("ar", 100) == PluralCategory::Other);
    check(pluralCardinal("ar", 101) == PluralCategory::Other);
    check(pluralCardinal("ar", 102) == PluralCategory::Other);
    check(pluralCardinal("ar", 103) == PluralCategory::Few);
    check(pluralCardinal("ar", 111) == PluralCategory::Many);
    check(pluralCardinal("ar", DecimalOperand::parse("1.5")) == PluralCategory::Other);
}

void testCldrPluralsExtendedLocales() {
    // Polish
    check(pluralCardinal("pl", 1) == PluralCategory::One);
    check(pluralCardinal("pl", 2) == PluralCategory::Few);
    check(pluralCardinal("pl", 4) == PluralCategory::Few);
    check(pluralCardinal("pl", 5) == PluralCategory::Many);
    check(pluralCardinal("pl", 21) == PluralCategory::Many);
    check(pluralCardinal("pl", 22) == PluralCategory::Few);
    check(pluralCardinal("pl", DecimalOperand::parse("1.5")) == PluralCategory::Other);

    // Japanese (always Other)
    for (int64_t n : {0, 1, 2, 5, 11, 100}) {
        check(pluralCardinal("ja", n) == PluralCategory::Other);
        check(pluralOrdinal("ja", n) == PluralCategory::Other);
    }

    // French: 0 and 1 (and 1.5) are One, 1000000 is Many, 2 is Other; ordinal 1 is One
    check(pluralCardinal("fr", 0) == PluralCategory::One);
    check(pluralCardinal("fr", 1) == PluralCategory::One);
    check(pluralCardinal("fr", DecimalOperand::parse("1.5")) == PluralCategory::One);
    check(pluralCardinal("fr", 2) == PluralCategory::Other);
    check(pluralCardinal("fr", 1000000) == PluralCategory::Many);
    check(pluralOrdinal("fr", 1) == PluralCategory::One);
    check(pluralOrdinal("fr", 2) == PluralCategory::Other);

    // Additional CLDR families (Czech, Hebrew, Welsh, Italian/Swedish/Hindi ordinals, pt-BR vs pt-PT)
    check(pluralCardinal("cs", 1) == PluralCategory::One);
    check(pluralCardinal("cs", 3) == PluralCategory::Few);
    check(pluralCardinal("cs", DecimalOperand::parse("1.5")) == PluralCategory::Many);
    check(pluralCardinal("he", 2) == PluralCategory::Two);
    check(pluralCardinal("cy", 6) == PluralCategory::Many);
    check(pluralCardinal("pt-BR", 0) == PluralCategory::One);
    check(pluralCardinal("pt-PT", 0) == PluralCategory::Other);
    check(pluralOrdinal("it", 11) == PluralCategory::Many);
    check(pluralOrdinal("sv", 2) == PluralCategory::One);
    check(pluralOrdinal("hi", 6) == PluralCategory::Many);
    check(supportedPluralLocaleCount() >= 50);
}

// ---------------------------------------------------------------------------
// 5. JSON Catalogs, Typed {name} Substitution, Fallback Chains & RTL Locales
// ---------------------------------------------------------------------------

void testFallbackChainsAndRtlLocales() {
    check(normalizeLocale("pt_br") == "pt-BR");
    check(normalizeLocale("zh_hans_cn") == "zh-Hans-CN");

    const auto ptChain = localeFallbackChain("pt-BR");
    check(ptChain == std::vector<std::string>({"pt-BR", "pt", "en"}));

    const auto zhChain = localeFallbackChain("zh_hans_cn");
    check(zhChain == std::vector<std::string>({"zh-Hans-CN", "zh-Hans", "zh", "en"}));

    const auto enChain = localeFallbackChain("en-US");
    check(enChain == std::vector<std::string>({"en-US", "en"}));

    for (std::string_view rtl : {"ar", "ar-EG", "he", "he-IL", "iw", "fa", "ur-PK", "yi", "ps", "ckb", "az-Arab"}) {
        check(localeIsRtl(rtl));
    }
    for (std::string_view ltr : {"en", "en-US", "fr-FR", "pt-BR", "ru", "ja", "zh-Hans", "ko", "az-Latn", ""}) {
        check(!localeIsRtl(ltr));
    }
}

void testJsonCatalogFormattingAndPlurals() {
    constexpr std::string_view kMultiJson = R"json({
        "en": {
            "hello": "Hello, {name}! Score: {score} ({{literal}})",
            "only_en": "English fallback",
            "items": {
                "one": "{count} item",
                "other": "{count} items"
            },
            "rank": {
                "type": "ordinal",
                "one": "{n}st place",
                "two": "{n}nd place",
                "few": "{n}rd place",
                "other": "{n}th place"
            }
        },
        "pt": {
            "hello": "Ol\u00e1, {name}!",
            "only_pt": "Portugu\u00eas base"
        },
        "pt-BR": {
            "hello": "Oi, {name}!"
        },
        "ru": {
            "files": {
                "one": "{count} \u0444\u0430\u0439\u043b",
                "few": "{count} \u0444\u0430\u0439\u043b\u0430",
                "many": "{count} \u0444\u0430\u0439\u043b\u043e\u0432",
                "other": "{count} \u0444\u0430\u0439\u043b\u0430"
            }
        },
        "ar": {
            "books": {
                "zero": "0 books",
                "one": "1 book",
                "two": "2 books",
                "few": "{count} few books",
                "many": "{count} many books",
                "other": "{count} other books"
            }
        }
    })json";

    MessageCatalog cat;
    core::ParseError err;
    check(cat.loadMultiLocaleJson(kMultiJson, &err));

    // Locale fallback chain pt-BR -> pt -> en
    check(cat.format("pt-BR", "hello", {{"name", "Ana"}}) == "Oi, Ana!");
    check(cat.format("pt-PT", "hello", {{"name", "Ana"}}) == "Ol\xc3\xa1, Ana!");
    check(cat.format("pt-BR", "only_pt") == "Portugu\xc3\xaas base");
    check(cat.format("pt-BR", "only_en") == "English fallback");
    check(cat.format("pt-BR", "missing_key") == "missing_key");

    // Typed {name} substitution + brace escaping
    check(cat.format("en", "hello", {{"name", "Nuski"}, {"score", 42}}) ==
          "Hello, Nuski! Score: 42 ({literal})");

    // English plural 1 vs 1.0
    check(cat.formatPlural("en", "items", DecimalOperand::fromInt(1)) == "1 item");
    check(cat.formatPlural("en", "items", DecimalOperand::parse("1.0")) == "1.0 items");
    check(cat.formatPlural("en", "items", 5) == "5 items");

    // English ordinals
    check(cat.formatOrdinal("en", "rank", 1) == "1st place");
    check(cat.formatOrdinal("en", "rank", 2) == "2nd place");
    check(cat.formatOrdinal("en", "rank", 3) == "3rd place");
    check(cat.formatOrdinal("en", "rank", 11) == "11th place");
    check(cat.formatOrdinal("en", "rank", 22) == "22nd place");

    // Russian plural categories in UTF-8 JSON
    check(cat.formatPlural("ru", "files", 1) == "1 \xd1\x84\xd0\xb0\xd0\xb9\xd0\xbb");
    check(cat.formatPlural("ru", "files", 2) == "2 \xd1\x84\xd0\xb0\xd0\xb9\xd0\xbb\xd0\xb0");
    check(cat.formatPlural("ru", "files", 5) == "5 \xd1\x84\xd0\xb0\xd0\xb9\xd0\xbb\xd0\xbe\xd0\xb2");
    check(cat.formatPlural("ru", "files", 21) == "21 \xd1\x84\xd0\xb0\xd0\xb9\xd0\xbb");

    // Arabic 6-category plural catalog
    check(cat.formatPlural("ar", "books", 0) == "0 books");
    check(cat.formatPlural("ar", "books", 1) == "1 book");
    check(cat.formatPlural("ar", "books", 2) == "2 books");
    check(cat.formatPlural("ar", "books", 3) == "3 few books");
    check(cat.formatPlural("ar", "books", 11) == "11 many books");
    check(cat.formatPlural("ar", "books", 100) == "100 other books");

    // Invalid JSON rejected cleanly
    check(!cat.loadLocaleJson("fr", "{bad json", &err));
    check(!err.message.empty());
    check(!cat.loadLocaleJson("fr", "[\"not\", \"object\"]", &err));
}

void testCldrRegressionPluralsAndDoubles() {
    // Hebrew cardinal: 0.5 -> One (i == 0 && v != 0), 0 -> Other, 1 -> One, 2 -> Two
    check(pluralCardinal("he", DecimalOperand::fromDouble(0.5)) == PluralCategory::One);
    check(pluralCardinal("he", DecimalOperand::parse("0.5")) == PluralCategory::One);
    check(pluralCardinal("he", 0) == PluralCategory::Other);
    check(pluralCardinal("he", 1) == PluralCategory::One);
    check(pluralCardinal("he", 2) == PluralCategory::Two);

    // Punjabi cardinal: n == 0 || n == 1 -> One (0 -> One, 0.5 -> Other)
    check(pluralCardinal("pa", 0) == PluralCategory::One);
    check(pluralCardinal("pa", 1) == PluralCategory::One);
    check(pluralCardinal("pa", DecimalOperand::parse("0.5")) == PluralCategory::Other);
    check(pluralCardinal("pa", 2) == PluralCategory::Other);

    // Large doubles must not collapse via scientific notation ("1e+06" != 1!)
    const auto million = DecimalOperand::fromDouble(1000000.0);
    check(million.i == 1000000 && million.v == 0 && million.c == 0);
    check(million.toString() == "1000000");
    check(pluralCardinal("en", million) == PluralCategory::Other);
    check(pluralCardinal("fr", million) == PluralCategory::Many);
    check(FormatArg("count", 1000000.0).toString() == "1000000");

    MessageCatalog cat;
    core::ParseError err;
    constexpr std::string_view kJson = R"json({
        "en": {
            "items": { "one": "{count} item", "other": "{count} items" }
        },
        "fr": {
            "items": { "one": "{count} element", "many": "{count} d'elements", "other": "{count} elements" }
        }
    })json";
    check(cat.loadMultiLocaleJson(kJson, &err));
    check(cat.format("en", "items", {{"count", 1000000.0}}) == "1000000 items");
    check(cat.format("fr", "items", {{"count", 1000000.0}}) == "1000000 d'elements");
}

void testCompiledCatalogSimpleAndDisambig() {
    constexpr std::string_view kCompiledEn = R"json({
        "locale": "en_US",
        "messages": {
            "Mail\u001fOpen": "Open message",
            "Mail\u001fOpen\u001fstatus": "Open (unread)",
            "Mail\u001fFrom %1 to %2": "From %1 to %2",
            "Mail\u001fGreeting": "Hello, {name}! Item %1",
            "Mail\u001fPercent": "100% done %n"
        }
    })json";

    MessageCatalog cat;
    core::ParseError err;
    check(cat.loadCompiledCatalogJson(kCompiledEn, &err));
    check(cat.translate("en-US", "Mail", "Open") == "Open message");
    check(cat.translate("en_US", "Mail", "Open", "status") == "Open (unread)");
    check(cat.translate("en-US", "Mail", "Open", "missing") == "Open");
    check(cat.translate("en-US", "Mail", "From %1 to %2", {}, {{"1", "Ana"}, {"2", "Bob"}}) ==
          "From Ana to Bob");
    check(cat.translate("en-US", "Mail", "From %1 to %2", {}, {{"a", "Ada"}, {"b", "Lin"}}) ==
          "From Ada to Lin");
    check(cat.translate("en-US", "Mail", "Greeting", {}, {{"name", "Nuski"}}) ==
          "Hello, Nuski! Item Nuski");
    check(cat.translate("en-US", "Mail", "Missing %1", {}, {{"1", "value"}}) == "Missing value");
    check(cat.translate("en-US", "Mail", "Percent", {}, {{"n", 3}}) == "100% done 3");
    check(!cat.loadCompiledCatalogJson("{\"locale\": \"en\"}", &err));
    check(!err.message.empty());
    check(!cat.loadCompiledCatalogJson("{\"locale\": \"en\", \"messages\": {\"a\": []}}", &err));
}

void testCompiledCatalogValidationAndFallback() {
    MessageCatalog cat;
    cat.setFallbackLocale("en_US");
    check(cat.loadCompiledCatalogJson(R"({
        "locale":"en-US","messages":{
            "C\u001fTitle":"Inbox",
            "C\u001f%n mail\u001funread":["%n new for %1","{count} new for {user}"]
        }
    })"));
    check(cat.translatePlural("ja", "C", "%n mail", 1, "unread", {{"user", "%2"}}) ==
          "1 new for %2");
    check(cat.translatePlural("ja", "C", "%n mail", 2, "unread", {{"user", "{count}"}}) ==
          "2 new for {count}");
    check(cat.translatePlural("ja", "C", "%n mail", -2) == "-2 mail");
    core::ParseError error;
    for (auto messages : {R"({"C\u001fTitle":"changed","C\u001fZ":[1]})",
                          R"({"C\u001fZ":[]})", R"({"C\u001fZ":["a","b","c","d","e","f","g"]})",
                          R"({"C\u001fZ":{}})", R"({"C\u001fZ\u001fx\u001fy":"bad"})"}) {
        const auto json = std::string(R"({"locale":"en_US","messages":)") + messages + "}";
        check(!cat.loadCompiledCatalogJson(json, &error));
        check(!error.message.empty());
        check(cat.translate("ja", "C", "Title") == "Inbox");
    }
}

void testCompiledCatalogPluralsAndPseudoLocale() {
    constexpr std::string_view kCompiledRu = R"json({
        "locale": "ru",
        "messages": {
            "Mail\u001f%n msg": ["%n \u0441\u043e\u043e\u0431\u0449\u0435\u043d\u0438\u0435",
                                 "%n \u0441\u043e\u043e\u0431\u0449\u0435\u043d\u0438\u044f",
                                 "%n \u0441\u043e\u043e\u0431\u0449\u0435\u043d\u0438\u0439"]
        }
    })json";
    constexpr std::string_view kCompiledEn = R"json({
        "locale": "en",
        "messages": {
            "Mail\u001f%n msg": ["%n message from %1", "%n messages from %1"],
            "Mail\u001fInbox": "Inbox"
        }
    })json";
    constexpr std::string_view kCompiledPseudo = R"json({
        "locale": "qps-ploc",
        "messages": {
            "Mail\u001fInbox": "[~~Inbox~~]",
            "Mail\u001f%n msg": ["[%n msg]", "[%n msgs]"]
        }
    })json";
    constexpr std::string_view kCompiledAr = R"json({
        "locale": "ar",
        "messages": {
            "Mail\u001f%n msg": ["zero %n", "one %n", "two %n", "few %n", "many %n", "other %n"]
        }
    })json";

    MessageCatalog cat;
    core::ParseError err;
    check(cat.loadCompiledCatalogJson(kCompiledEn, &err));
    check(cat.loadCompiledCatalogJson(kCompiledRu, &err));
    check(cat.loadCompiledCatalogJson(kCompiledPseudo, &err));
    check(cat.loadCompiledCatalogJson(kCompiledAr, &err));

    check(cat.translatePlural("en-GB", "Mail", "%n msg", 1, {}, {{"sender", "Ana"}}) ==
          "1 message from Ana");
    check(cat.translatePlural("en-GB", "Mail", "%n msg", 4, {}, {{"sender", "Ana"}}) ==
          "4 messages from Ana");
    check(cat.translatePlural("en-GB", "Mail", "%n missing", 2) == "2 missing");
    check(cat.translatePlural("ru", "Mail", "%n msg", 1) ==
          "1 \xd1\x81\xd0\xbe\xd0\xbe\xd0\xb1\xd1\x89\xd0\xb5\xd0\xbd\xd0\xb8\xd0\xb5");
    check(cat.translatePlural("ru", "Mail", "%n msg", 2) ==
          "2 \xd1\x81\xd0\xbe\xd0\xbe\xd0\xb1\xd1\x89\xd0\xb5\xd0\xbd\xd0\xb8\xd1\x8f");
    check(cat.translatePlural("ru", "Mail", "%n msg", 5) ==
          "5 \xd1\x81\xd0\xbe\xd0\xbe\xd0\xb1\xd1\x89\xd0\xb5\xd0\xbd\xd0\xb8\xd0\xb9");
    check(cat.translatePlural("ar", "Mail", "%n msg", 0) == "zero 0");
    check(cat.translatePlural("ar", "Mail", "%n msg", 2) == "two 2");
    check(cat.translatePlural("ar", "Mail", "%n msg", 3) == "few 3");
    check(cat.translatePlural("ar", "Mail", "%n msg", 11) == "many 11");
    check(cat.translatePlural("ar", "Mail", "%n msg", 100) == "other 100");
    check(cat.translate("qps-ploc", "Mail", "Inbox") == "[~~Inbox~~]");
    check(cat.translatePlural("qps-ploc", "Mail", "%n msg", 1) == "[1 msg]");
    check(cat.translatePlural("qps-ploc", "Mail", "%n msg", 3) == "[3 msgs]");
    check(cat.translate("de-DE", "Mail", "Inbox") == "Inbox");
}

} // namespace

int main() {
    const FontFace bidiFace = makeBidiTestFace();
    testArabicAndHebrewShaping(bidiFace);
    testMixedBidiRunsAndWrapping(bidiFace);
    testDiscontiguousSelectionAndVisualStepping(bidiFace);
    testLineEditRtlNavigationAndAlignment(bidiFace);
    testLineEditMixedBidiSelectionAndSplitCaret(bidiFace);
    testMixedBidiMultilineArrowNav(bidiFace);
    testUnicodeLineSeparatorVisibility(bidiFace);
    testImePreeditCommitCaretReset(bidiFace);
    testSoftHyphenRtlAndLtrWrapping(bidiFace);
    testCldrPluralsCoreLocales();
    testCldrPluralsExtendedLocales();
    testFallbackChainsAndRtlLocales();
    testJsonCatalogFormattingAndPlurals();
    testCldrRegressionPluralsAndDoubles();
    testCompiledCatalogSimpleAndDisambig();
    testCompiledCatalogValidationAndFallback();
    testCompiledCatalogPluralsAndPseudoLocale();
    return 0;
}
