// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/gfx/font.h>
#include <nuski/gfx/image.h>
#include <nuski/gfx/text_layout.h>
#include <nuski/ui/icons.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <limits>
#include <source_location>
#include <string_view>
#include <utility>

using namespace nuski::gfx;

namespace {

using Bytes = std::vector<uint8_t>;
using Table = std::pair<std::string_view, Bytes>;

void check(bool condition, std::source_location where = std::source_location::current()) {
    if (condition) return;
    std::cerr << where.file_name() << ':' << where.line() << " failed\n";
    std::exit(1);
}

Bytes fixture() {
    std::ifstream file(NUSKI_TEST_FONT, std::ios::binary | std::ios::ate);
    auto size = file.tellg();
    check(size > 0);
    Bytes bytes(static_cast<size_t>(size));
    file.seekg(0);
    check(bool(file.read(reinterpret_cast<char*>(bytes.data()), size)));
    return bytes;
}

void append(Bytes& bytes, std::span<const uint8_t> tail) {
    bytes.insert(bytes.end(), tail.begin(), tail.end());
}

void word(Bytes& bytes, int value) {
    auto bits = static_cast<uint16_t>(value);
    bytes.push_back(uint8_t(bits >> 8));
    bytes.push_back(uint8_t(bits));
}

Bytes words(std::initializer_list<int> values) {
    Bytes result;
    for (auto value : values) word(result, value);
    return result;
}

void dword(Bytes& bytes, uint32_t value) {
    word(bytes, int(value >> 16));
    word(bytes, int(value & 0xffff));
}

void patchWord(Bytes& bytes, size_t at, uint16_t value) {
    bytes.at(at) = uint8_t(value >> 8);
    bytes.at(at + 1) = uint8_t(value);
}

void patchDword(Bytes& bytes, size_t at, uint32_t value) {
    patchWord(bytes, at, uint16_t(value >> 16));
    patchWord(bytes, at + 2, uint16_t(value));
}

Bytes sfnt(std::span<const Table> tables, uint32_t signature) {
    Bytes bytes(12 + tables.size() * 16);
    patchDword(bytes, 0, signature);
    patchWord(bytes, 4, uint16_t(tables.size()));
    for (size_t i = 0; i < tables.size(); ++i) {
        auto& [tag, data] = tables[i];
        auto record = 12 + i * 16;
        std::copy(tag.begin(), tag.end(), bytes.begin() + record);
        patchDword(bytes, record + 8, uint32_t(bytes.size()));
        patchDword(bytes, record + 12, uint32_t(data.size()));
        append(bytes, data);
        while (bytes.size() % 4) bytes.push_back(0);
    }
    return bytes;
}

void appendFace(Bytes& collection, Bytes bytes, size_t offset_word) {
    font_detail::Bytes view(bytes);
    auto offset = static_cast<uint32_t>(collection.size());
    patchDword(collection, offset_word, offset);
    for (size_t i = 0; i < view.u16(4); ++i) {
        auto at = 12 + i * 16 + 8;
        patchDword(bytes, at, view.u32(at) + offset);
    }
    append(collection, bytes);
}

size_t findTable(const Bytes& bytes, std::string_view tag) {
    font_detail::Bytes view(bytes);
    for (size_t i = 0; i < view.u16(4); ++i) {
        size_t at = 12 + i * 16;
        if (std::equal(tag.begin(), tag.end(), bytes.begin() + at)) return at;
    }
    check(false);
    return 0;
}

Bytes cmap12() {
    auto bytes = words({0, 1, 3, 10, 0, 12, 12, 0, 0, 52, 0, 0, 0, 3});
    dword(bytes, 'A'); dword(bytes, 'A'); dword(bytes, 1);
    dword(bytes, 'V'); dword(bytes, 'V'); dword(bytes, 2);
    dword(bytes, 0x1f600); dword(bytes, 0x1f600); dword(bytes, 2);
    return bytes;
}

Bytes classPairs() {
    return words({
        1, 0, 0, 10, 24,                    // GPOS header
        1, 0x6b65, 0x726e, 8, 0, 1, 0,      // kern feature
        1, 4, 2, 0, 1, 8,                  // Pair Adjustment lookup
        2, 40, 4, 5, 50, 58, 2, 2,         // PairPos2, two classes per side
        0, 0, 0, 0, 0, 0, 0, 0, 0, -120, 25, -10,
        2, 1, 1, 1, 0,                     // Coverage format 2
        1, 1, 1, 1,                        // ClassDef format 1
        2, 1, 2, 2, 1                     // ClassDef format 2
    });
}

Bytes cffIndex(std::initializer_list<Bytes> items) {
    auto result = words({int(items.size())});
    if (!items.size()) return result;
    result.push_back(1);
    uint8_t offset = 1;
    result.push_back(offset);
    for (const auto& item : items) {
        offset += uint8_t(item.size());
        result.push_back(offset);
    }
    for (const auto& item : items) append(result, item);
    return result;
}

Bytes cffRectangle() {
    return {139, 139, 21, 28, 1, 244, 139, 139, 28, 1, 244,
            28, 254, 12, 139, 5, 11};
}

Bytes cffCurve() {
    return {139, 139, 21, 139, 28, 1, 244, 28, 1, 244, 139, 139, 28, 254, 12, 8, 11};
}

Bytes cffTable() {
    Bytes cff{1, 0, 4, 4};
    append(cff, cffIndex({Bytes{'T', 'e', 's', 't'}}));
    size_t top_start = cff.size() + 5;
    append(cff, cffIndex({Bytes{29, 0, 0, 0, 0, 17, 29, 0, 0, 0, 2, 29, 0, 0, 0, 0, 18}}));
    append(cff, cffIndex({}));
    append(cff, cffIndex({cffRectangle()}));
    patchDword(cff, top_start + 1, uint32_t(cff.size()));
    append(cff, cffIndex({Bytes{14}, Bytes{32, 29, 14}, Bytes{32, 10, 14}}));
    patchDword(cff, top_start + 12, uint32_t(cff.size()));
    append(cff, Bytes{141, 19});
    append(cff, cffIndex({cffCurve()}));
    return cff;
}

std::array<Table, 5> coreTables() {
    Bytes head(54), hhea(36);
    patchDword(head, 12, 0x5f0f3cf5);
    patchWord(head, 18, 1000);
    patchWord(hhea, 4, 800);
    patchWord(hhea, 6, uint16_t(-200));
    patchWord(hhea, 34, 1);
    return {Table{"head", head}, Table{"hhea", hhea}, Table{"maxp", words({0, 0x5000, 3})},
            Table{"hmtx", words({600, 0, 0, 0})}, Table{"cmap", cmap12()}};
}

Bytes openType() {
    auto core = coreTables();
    std::vector<Table> tables(core.begin(), core.end());
    tables.emplace_back("CFF ", cffTable());
    tables.emplace_back("GPOS", classPairs());
    return sfnt(tables, 0x4f54544f);
}

void checkLegacyPairs() {
    auto core = coreTables();
    std::vector<Table> tables(core.begin(), core.end());
    tables.emplace_back("CFF ", cffTable());
    tables.emplace_back("kern", words({
        0, 6,
        0, 6, 0,                                      // Short, unsupported table
        0, 32, 1, 3, 12, 1, 6, 0, 2, 11, 1, 2, -28, 2, 1, 3,
        0, 14, 1, 1, 6, 0, 0,                         // Missing pair data
        0, 20, 9, 1, 6, 0, 0, 1, 2, -40,             // Override the earlier value
        0, 20, 1, 1, 6, 0, 0, 1, 2, 7,               // Add to the override
        0, 20, 5, 1, 6, 0, 0, 1, 2, 99               // Cross-stream, ignored
    }));
    auto face = FontFace::load(sfnt(tables, 0x4f54544f));
    check(face.has_value());
    check(face->kerning(1, 2) == -33 && face->kerning(2, 1) == 3);
    check(face->kerning(0, 2) == 11 && face->kerning(1, 1) == 0);
    tables.emplace_back("GPOS", classPairs());
    face = FontFace::load(sfnt(tables, 0x4f54544f));
    check(face.has_value());
    check(face->kerning(1, 2) == -130 && face->kerning(2, 1) == 3);
}

Bytes simpleRectangle() {
    Bytes bytes = words({1, 0, 0, 500, 500, 3, 0});
    append(bytes, Bytes{0x31, 0x21, 0x11, 0x21});
    append(bytes, words({500, -500, 500}));
    return bytes;
}

Bytes simpleBowtie() {
    Bytes bytes = words({1, 32, 32, 544, 544, 3, 0});
    append(bytes, Bytes{0x01, 0x01, 0x21, 0x01});
    append(bytes, words({32, 512, -512, 512, 32, 512, -512}));
    return bytes;
}

Bytes bowtieFont() {
    auto core = coreTables();
    patchWord(core[0].second, 18, 1024);
    std::vector<Table> tables(core.begin(), core.end());
    auto glyph = simpleBowtie();
    const int end = int(glyph.size() / 2);
    tables.emplace_back("loca", words({0, 0, end, end}));
    tables.emplace_back("glyf", std::move(glyph));
    return sfnt(tables, 0x10000);
}

Bytes shortLoca(bool cycle = false, bool overlap = false) {
    auto core = coreTables();
    std::vector<Table> tables(core.begin(), core.end());
    auto glyphs = simpleRectangle();
    auto mid = int(glyphs.size() / 2);
    auto composite = words({-1, 0, 0, 500, 500, 0x23, 1, 0, 0, overlap ? 3 : 1,
                            cycle ? 2 : 1, overlap ? 250 : 1, 0});
    append(glyphs, composite);
    tables.emplace_back("loca", words({0, 0, mid, int(glyphs.size() / 2)}));
    tables.emplace_back("glyf", std::move(glyphs));
    return sfnt(tables, 0x10000);
}

uint64_t hash(std::span<const uint8_t> alpha) {
    uint64_t result = 14695981039346656037ull;
    for (auto byte : alpha) result = (result ^ byte) * 1099511628211ull;
    return result;
}

void fixtureMetrics(const FontFace& face) {
    const auto& m = face.metrics();
    check(m.units_per_em == 2048 && m.glyph_count == 2589);
    check(m.ascent == 1854 && m.descent == -434 && m.line_gap == 67);
    check(face.names().family == "Liberation Sans");
    check(face.names().subfamily == "Regular");
    check(face.names().weight == 400 && !face.names().italic);
    check((face.names().unicode_ranges[0] & 1) != 0);
    auto a = face.glyphMetrics(face.glyphId(U'A'));
    check(a.advance == 1366 && a.left_bearing == 4);
    check(face.glyphId(0x110000) == 0);
    check(!face.outline(m.glyph_count));
}

void fixtureOutlines(const FontFace& face) {
    for (auto cp : {U'A', U'g', U'é', U'ü'}) {
        auto glyph = face.glyphId(cp);
        check(glyph != 0);
        auto outline = face.outline(glyph);
        check(outline && outline->size() >= 2);
    }
    auto space = face.rasterize(face.glyphId(U' '), 20);
    check(space.alpha.empty() && space.advance > 0);
}

void fixturePairs(const FontFace& face) {
    check(face.kerning(face.glyphId(U'A'), face.glyphId(U'V')) == -152);
    check(face.kerning(face.glyphId(U'T'), face.glyphId(U'o')) == -227);
    check(face.kerning(face.glyphId(U'W'), face.glyphId(U'a')) == -76);
}

void fixtureRaster(const FontFace& face) {
    auto glyph = face.glyphId(U'é');
    std::array<uint64_t, 4> hashes{};
    for (unsigned phase = 0; phase < hashes.size(); ++phase) {
        auto bitmap = face.rasterize(glyph, 21, phase);
        auto again = face.rasterize(glyph, 21, phase);
        check(bitmap.width > 0 && bitmap.height > 0);
        check(bitmap.alpha.size() == size_t(bitmap.width) * bitmap.height);
        check(std::ranges::any_of(bitmap.alpha, [](auto alpha) { return alpha > 0; }));
        check(bitmap.alpha == again.alpha && bitmap.advance == again.advance);
        hashes[phase] = hash(bitmap.alpha);
    }
    std::ranges::sort(hashes);
    check(std::adjacent_find(hashes.begin(), hashes.end()) == hashes.end());
    check(face.rasterize(glyph, std::numeric_limits<double>::infinity()).alpha.empty());
    check(face.rasterize(glyph, 21, 4).alpha.empty());

    for (auto cp : {U'B', U'8', U'&', U'@', U'W'}) {
        const auto id = face.glyphId(cp);
        check(id != 0);
        const auto b24 = face.rasterize(id, 24, 0);
        const auto b24Again = face.rasterize(id, 24, 0);
        check(b24.width > 0 && b24.height > 0);
        check(b24.alpha == b24Again.alpha);
    }
}

void checkRectangle(const FontFace& face) {
    for (unsigned phase = 0; phase < 4; ++phase) {
        auto bitmap = face.rasterize(1, 20, phase);
        check(bitmap.width == (phase ? 11 : 10) && bitmap.height == 10);
        check(bitmap.bearing_x == 0 && bitmap.bearing_y == 10 && bitmap.advance == 12);
        check(bitmap.alpha.at(0) == std::lround(255 * (1 - phase / 4.0)));
        check(bitmap.alpha.at(1) == 255);
        check(bitmap.alpha.back() == (phase ? std::lround(255 * phase / 4.0) : 255));
    }
}

void checkCff(const FontFace& face) {
    check(face.glyphId(U'V') == 2 && face.glyphId(U'😀') == 2);
    auto outline = face.outline(2);
    check(outline && outline->size() == 1);
    check(outline->front().segments.at(0).kind == CurveKind::Cubic);
    auto curved = face.rasterize(2, 20);
    check(curved.width == 10 && curved.height == 8 && curved.bearing_y == 8);
    auto pair = face.pairAdjustment(1, 2);
    check(pair.first_advance == -120 && pair.second_advance == -10 && pair.second_x == 25);
    check(face.kerning(2, 1) == 0);
    checkRectangle(face);
}

void checkOverlap() {
    auto face = FontFace::load(shortLoca(false, true));
    check(face.has_value());
    auto bitmap = face->rasterize(2, 20);
    check(bitmap.width == 15 && bitmap.height == 10);
    check(std::ranges::all_of(bitmap.alpha, [](auto alpha) { return alpha == 255; }));
}

uint64_t alphaSum(const GlyphBitmap& bitmap) {
    uint64_t total = 0;
    for (auto a : bitmap.alpha) total += a;
    return total;
}

void checkBowtieSymmetry(const GlyphBitmap& bitmap) {
    const auto w = size_t(bitmap.width);
    const auto h = size_t(bitmap.height);
    for (size_t y = 0; y < h; ++y) {
        for (size_t x = 0; x < w; ++x) {
            const auto v = bitmap.alpha[y * w + x];
            check(v == bitmap.alpha[y * w + (w - 1 - x)]);
            check(v == bitmap.alpha[(h - 1 - y) * w + x]);
        }
    }
}

void checkSelfIntersectingRaster() {
    auto face = FontFace::load(bowtieFont());
    check(face.has_value());

    const auto b16 = face->rasterize(1, 16, 0);
    check(b16.width == 9 && b16.height == 9);
    check(b16.alpha.at(4 * 9 + 4) == 128);
    check(b16.alpha.at(3 * 9 + 4) == 255);
    check(b16.alpha.at(5 * 9 + 4) == 255);
    check(b16.alpha.at(0 * 9 + 0) == 32);
    check(b16.alpha.at(4 * 9 + 0) == 0);
    check(b16.alpha.at(4 * 9 + 8) == 0);
    check(alphaSum(b16) == 8174);
    checkBowtieSymmetry(b16);

    const auto b32 = face->rasterize(1, 32, 0);
    check(b32.width == 16 && b32.height == 16);
    check(alphaSum(b32) == 32656);
    checkBowtieSymmetry(b32);

    const auto b16Again = face->rasterize(1, 16, 0);
    check(b16Again.alpha == b16.alpha);
}

struct RasterCase {
    uint16_t glyph{};
    double size{};
    unsigned phase{};
    GlyphBitmap bitmap;
};

std::vector<RasterCase> collectRasterCases(const FontFace& face) {
    constexpr std::array<char32_t, 9> codepoints{U'A', U'B', U'g', U'8', U'&', U'@', U'W', U'Q', U'é'};
    constexpr std::array<std::pair<double, unsigned>, 4> configs{
        {{14.0, 0}, {19.0, 1}, {24.0, 2}, {32.0, 3}}
    };
    std::vector<RasterCase> cases;
    for (auto cp : codepoints) {
        const auto id = face.glyphId(cp);
        check(id != 0);
        for (const auto& [size, phase] : configs) {
            cases.push_back({id, size, phase, face.rasterize(id, size, phase)});
        }
    }
    return cases;
}

void checkDeterministicCoverage(const FontFace& face) {
    const auto cases = collectRasterCases(face);
    for (const auto& c : cases) {
        check(c.bitmap.width > 0 && c.bitmap.height > 0);
        check(alphaSum(c.bitmap) > 0);
    }
    for (size_t i = 0; i + 3 < cases.size(); i += 4) {
        check(alphaSum(cases[i + 3].bitmap) > alphaSum(cases[i].bitmap));
    }
    for (size_t i = cases.size(); i-- > 0;) {
        const auto& c = cases[i];
        const auto again = face.rasterize(c.glyph, c.size, c.phase);
        check(again.width == c.bitmap.width);
        check(again.height == c.bitmap.height);
        check(again.bearing_x == c.bitmap.bearing_x);
        check(again.bearing_y == c.bitmap.bearing_y);
        check(again.alpha == c.bitmap.alpha);
    }
}

void collections() {
    auto ttf = shortLoca();
    auto otf = openType();
    auto cycle = FontFace::load(shortLoca(true));
    check(cycle && !cycle->outline(2));
    Bytes ttc{'t', 't', 'c', 'f', 0, 1, 0, 0, 0, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0};
    appendFace(ttc, ttf, 12);
    appendFace(ttc, otf, 16);
    auto first = FontFace::load(ttc, 0);
    auto second = FontFace::load(ttc, 1);
    check(first.has_value() && second.has_value() && !FontFace::load(ttc, 2));
    checkRectangle(*first);
    auto composite = first->rasterize(2, 20);
    check(composite.width == 20 && composite.height == 10);
    check(std::ranges::all_of(composite.alpha, [](auto alpha) { return alpha == 255; }));
    checkCff(*second);
}

void exercise(std::span<const uint8_t> bytes) {
    auto face = FontFace::load(bytes);
    if (!face) return;
    for (auto cp : {U'A', U'é', U'ü', U'😀'}) {
        auto glyph = face->glyphId(cp);
        face->glyphMetrics(glyph);
        face->pairAdjustment(glyph, face->glyphId(U'V'));
        face->outline(glyph);
        face->rasterize(glyph, 16);
    }
}

void corrupt(const Bytes& original) {
    for (size_t length = 0; length < std::min(original.size(), size_t(128)); ++length) {
        auto truncated = std::span(original).first(length);
        check(!FontFace::load(truncated));
    }
    uint32_t state = 0x492d508d;
    auto next = [&] { state = state * 1664525u + 1013904223u; return state; };
    for (unsigned i = 0; i < 96; ++i) {
        auto bytes = original;
        auto at = next() % bytes.size();
        auto value = static_cast<uint8_t>(next() >> 24);
        bytes[at] ^= value;
        exercise(bytes);
        exercise(std::span(bytes).first(at));
    }
}

template<size_t N>
void graphemes(std::string_view text, const std::array<size_t, N>& boundaries) {
    for (size_t i = 1; i < N; ++i) {
        check(nextGrapheme(text, boundaries[i - 1]) == boundaries[i]);
        check(prevGrapheme(text, boundaries[i]) == boundaries[i - 1]);
        for (auto byte = boundaries[i - 1] + 1; byte < boundaries[i]; ++byte) {
            check(nextGrapheme(text, byte) == boundaries[i]);
            check(prevGrapheme(text, byte) == boundaries[i - 1]);
        }
    }
}

void segmentation() {
    graphemes("A\r\nB", std::array<size_t, 4>{0, 1, 3, 4});
    graphemes("e\xcc\x81x", std::array<size_t, 3>{0, 3, 4});
    graphemes("🧑🏽‍💻x", std::array<size_t, 3>{0, 15, 16});
    graphemes("🇺🇸🇫🇷🇩", std::array<size_t, 4>{0, 8, 16, 20});
    graphemes("क्\u200dषx", std::array<size_t, 3>{0, 12, 13});
    graphemes("각x", std::array<size_t, 3>{0, 9, 10});
    graphemes("\xe0\x80\x80" "x", std::array<size_t, 5>{0, 1, 2, 3, 4});
    check(decodeUtf8("\xf0\x9f\x98\x80", 0).codepoint == U'😀');
    check(decodeUtf8("\xed\xa0\x80", 0).codepoint == 0xfffd);
    check(decodeUtf8("\xf0\x9f", 0).next_byte == 1);
}

void layout(const FontFace& face) {
    auto run = TextLayout::shape("e\xcc\x81VA\r\nextra", face, 20, 1, 7);
    check(run.carets.size() == 4 && run.glyphs.size() == 4);
    check(run.glyphs.at(1).cluster_byte == 0 && run.glyphs.at(1).advance_26_6 == 0);
    check(run.glyphs.at(2).cluster_byte == 3 && run.glyphs.at(2).face_id == 7);
    check(run.hitTest(-100) == 0 && run.hitTest(run.width() + 100) == 5);
    check(run.hitTest(run.carets.at(1).x_26_6 / 64.0) == 3);
    auto metrics = TextLayout::measure("e\xcc\x81VA", face, 10, 2);
    check(metrics.width == run.width() && metrics.ascent > 0 && metrics.descent > 0);
    auto kerned = TextLayout::shape("AV", face, 20);
    check(kerned.width() < TextLayout::shape("A", face, 20).width() + TextLayout::shape("V", face, 20).width());
}

void ellipsis(const FontFace& face) {
    constexpr std::string_view text = "e\xcc\x81" "ABCDE";
    auto limit = TextLayout::measure("e\xcc\x81…", face, 20).width;
    auto shortened = TextLayout::ellipsize(text, face, 20, limit);
    check(shortened == "e\xcc\x81…");
    check(TextLayout::measure(shortened, face, 20).width <= limit);
    check(TextLayout::ellipsize(text, face, 20, 0).empty());
    check(TextLayout::ellipsize(text, face, 20, 1000) == text);
}

Bytes cmap12Single(char32_t cp, uint32_t glyph) {
    auto bytes = words({0, 1, 3, 10, 0, 12, 12, 0, 0, 28, 0, 0, 0, 1});
    dword(bytes, uint32_t(cp));
    dword(bytes, uint32_t(cp));
    dword(bytes, glyph);
    return bytes;
}

Bytes markCmap12() {
    auto bytes = words({0, 1, 3, 10, 0, 12, 12, 0, 0, 52, 0, 0, 0, 3});
    dword(bytes, U'a'); dword(bytes, U'a'); dword(bytes, 1);
    dword(bytes, 0x0301); dword(bytes, 0x0301); dword(bytes, 2);
    dword(bytes, 0x0308); dword(bytes, 0x0308); dword(bytes, 3);
    return bytes;
}

Bytes gdefFormat1() {
    return words({1, 0, 12, 0, 0, 0, 1, 1, 3, 1, 3, 3});
}

Bytes gdefFormat2() {
    return words({1, 0, 12, 0, 0, 0, 2, 2, 1, 1, 1, 2, 3, 3});
}

Bytes markSubtable(const Bytes& markCov, const Bytes& baseCov,
                   const Bytes& markArray, const Bytes& baseArray) {
    Bytes sub = words({1, 0, 0, 1, 0, 0});
    patchWord(sub, 2, uint16_t(sub.size()));
    append(sub, markCov);
    patchWord(sub, 4, uint16_t(sub.size()));
    append(sub, baseCov);
    patchWord(sub, 8, uint16_t(sub.size()));
    append(sub, markArray);
    patchWord(sub, 10, uint16_t(sub.size()));
    append(sub, baseArray);
    return sub;
}

Bytes buildMarkLookup() {
    auto markCov = words({1, 2, 2, 3});
    auto baseCov = words({1, 1, 1});
    // MarkArray: 2 records (at 2 and 6), AnchorFormat2 at 10 (100,450), AnchorFormat3 at 18 (120,460).
    auto markArray = words({2, 0, 10, 0, 18, 2, 100, 450, 7, 3, 120, 460, 0, 0});
    // BaseArray: 1 record (at 2), AnchorFormat1 at 4 (300,500).
    auto baseArray = words({1, 4, 1, 300, 500});
    auto sub = markSubtable(markCov, baseCov, markArray, baseArray);
    Bytes lookup = words({4, 0, 1, 8});
    append(lookup, sub);
    return lookup;
}

Bytes buildExtMkmkLookup() {
    auto mark1Cov = words({1, 1, 3});
    auto mark2Cov = words({1, 1, 2});
    auto mark1Array = words({1, 0, 6, 1, 120, 460});
    auto mark2Array = words({1, 4, 1, 100, 650});
    auto inner = markSubtable(mark1Cov, mark2Cov, mark1Array, mark2Array);
    Bytes ext = words({1, 6});
    dword(ext, 8);
    append(ext, inner);
    Bytes lookup = words({9, 0, 1, 8});
    append(lookup, ext);
    return lookup;
}

Bytes buildMarkGpos() {
    auto l0 = buildMarkLookup();
    auto l1 = buildExtMkmkLookup();
    // FeatureList: 2 features ("mark" -> lookup 0, "mkmk" -> lookup 1)
    Bytes features = words({2, 0x6d61, 0x726b, 14, 0x6d6b, 0x6d6b, 20, 0, 1, 0, 0, 1, 1});
    Bytes lookups = words({2, 0, 0});
    patchWord(lookups, 2, uint16_t(lookups.size()));
    append(lookups, l0);
    patchWord(lookups, 4, uint16_t(lookups.size()));
    append(lookups, l1);
    Bytes gpos = words({1, 0, 0, 10, uint16_t(10 + features.size())});
    append(gpos, features);
    append(gpos, lookups);
    return gpos;
}

Bytes markFont(Bytes gdef, Bytes gpos) {
    Bytes head(54), hhea(36);
    patchDword(head, 12, 0x5f0f3cf5);
    patchWord(head, 18, 1000);
    patchWord(hhea, 4, 800);
    patchWord(hhea, 6, uint16_t(-200));
    patchWord(hhea, 34, 4);
    auto rect = simpleRectangle();
    const int end = int(rect.size() / 2);
    std::vector<Table> tables{
        {"head", head},
        {"hhea", hhea},
        {"maxp", words({0, 0x5000, 4})},
        {"hmtx", words({500, 0, 600, 0, 200, 0, 250, 0})},
        {"cmap", markCmap12()},
        {"loca", words({0, 0, end, end, end})},
        {"glyf", std::move(rect)},
    };
    if (!gdef.empty()) tables.emplace_back("GDEF", std::move(gdef));
    if (!gpos.empty()) tables.emplace_back("GPOS", std::move(gpos));
    return sfnt(tables, 0x10000);
}

void checkMarkTables(const FontFace& face) {
    check(face.glyphClass(0) == GlyphClass::Unclassified);
    check(face.glyphClass(1) == GlyphClass::Base);
    check(face.glyphClass(2) == GlyphClass::Mark);
    check(face.glyphClass(3) == GlyphClass::Mark);
    check(face.glyphClass(99) == GlyphClass::Unclassified);

    auto m1 = face.markAdjustment(1, 2, false);
    check(m1.matched);
    check(m1.dx == 200);
    check(m1.dy == 50);
    auto m2 = face.markAdjustment(1, 3, false);
    check(m2.matched);
    check(m2.dx == 180);
    check(m2.dy == 40);
    auto mm = face.markAdjustment(2, 3, true);
    check(mm.matched);
    check(mm.dx == -20);
    check(mm.dy == 190);
    check(!face.markAdjustment(2, 2, true).matched);
}

void checkMarkShaping(const FontFace& face) {
    auto single = TextLayout::shape("a\xcc\x81", face, 1000.0);
    check(single.glyphs.size() == 2);
    check(single.glyphs[0].advance_26_6 == 600 * 64);
    check(single.glyphs[1].advance_26_6 == 0);
    check(single.glyphs[1].offset_x == -400 * 64);
    check(single.glyphs[1].offset_y == 50 * 64);

    auto stacked = TextLayout::shape("a\xcc\x81\xcc\x88", face, 1000.0);
    check(stacked.glyphs.size() == 3);
    check(stacked.glyphs[0].advance_26_6 == 600 * 64);
    check(stacked.glyphs[1].advance_26_6 == 0);
    check(stacked.glyphs[2].advance_26_6 == 0);
    check(stacked.glyphs[1].offset_x == -400 * 64);
    check(stacked.glyphs[1].offset_y == 50 * 64);
    check(stacked.glyphs[2].offset_x == -420 * 64);
    check(stacked.glyphs[2].offset_y == 240 * 64);
}

void checkMarkPositioning() {
    auto face = FontFace::load(markFont(gdefFormat1(), buildMarkGpos()));
    check(face.has_value());
    checkMarkTables(*face);
    checkMarkShaping(*face);

    auto f2 = FontFace::load(markFont(gdefFormat2(), buildMarkGpos()));
    check(f2.has_value());
    check(f2->glyphClass(1) == GlyphClass::Base);
    check(f2->glyphClass(2) == GlyphClass::Mark);
    check(f2->glyphClass(3) == GlyphClass::Mark);
}

void checkMalformedGdefAndGpos() {
    auto goodGpos = buildMarkGpos();
    const std::array<Bytes, 5> badGdefs{
        words({1, 0}),
        words({2, 0, 12, 0, 0, 0}),
        words({1, 0, 99, 0, 0, 0}),
        words({1, 0, 12, 0, 0, 0, 1, 1, 50}),
        words({1, 0, 12, 0, 0, 0, 2, 50, 1, 1}),
    };
    for (const auto& bad : badGdefs) {
        auto face = FontFace::load(markFont(bad, goodGpos));
        check(face.has_value());
        check(face->glyphClass(1) == GlyphClass::Unclassified);
        check(face->markAdjustment(1, 2, false).matched);
    }
    for (size_t len : {size_t(2), size_t(8), size_t(14), size_t(28), size_t(48), goodGpos.size() - 3}) {
        Bytes trunc(goodGpos.begin(), goodGpos.begin() + std::min(len, goodGpos.size()));
        auto face = FontFace::load(markFont(gdefFormat1(), trunc));
        if (!face) continue;
        (void)face->markAdjustment(1, 2, false);
        (void)face->markAdjustment(2, 3, true);
        (void)TextLayout::shape("a\xcc\x81\xcc\x88", *face, 24.0);
    }
}

Bytes mathFallbackFont() {
    Bytes head(54), hhea(36), os2(74);
    patchDword(head, 12, 0x5f0f3cf5);
    patchWord(head, 18, 1000);
    patchWord(hhea, 4, 800);
    patchWord(hhea, 6, uint16_t(-200));
    patchWord(hhea, 34, 2);
    patchWord(os2, 4, 400);
    patchDword(os2, 46, 1u << 6); // Unicode range bit 38 (Mathematical Operators)
    auto rect = simpleRectangle();
    const int end = int(rect.size() / 2);
    std::vector<Table> tables{
        {"head", head}, {"hhea", hhea}, {"maxp", words({0, 0x5000, 2})},
        {"hmtx", words({500, 0, 700, 0})}, {"cmap", cmap12Single(0x2211, 1)},
        {"OS/2", os2}, {"loca", words({0, 0, end})}, {"glyf", std::move(rect)},
    };
    return sfnt(tables, 0x10000);
}

struct TempFileGuard {
    std::filesystem::path path;
    ~TempFileGuard() {
        std::error_code ec;
        if (!path.empty()) std::filesystem::remove(path, ec);
    }
};

void checkCommonSymbolWithoutCatalog() {
#if defined(__linux__)
    namespace fs = std::filesystem;
    const fs::path arch("/usr/share/fonts/TTF/DejaVuSans.ttf");
    const fs::path debian("/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf");
    auto systemFace = FontFace::loadFile(fs::exists(arch) ? arch : debian);
    if (!systemFace || !systemFace->glyphId(0x2192)) return;
    const auto tick = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto cache = fs::temp_directory_path() / ("nuski_arrow_" + std::to_string(tick));
    check(fs::create_directory(cache));
    const auto* previous = std::getenv("XDG_CACHE_HOME");
    const std::string saved = previous ? previous : "";
    const bool hadPrevious = previous != nullptr;
    check(::setenv("XDG_CACHE_HOME", cache.c_str(), 1) == 0);
    FontCollection fonts(*FontFace::load(shortLoca()));
    fonts.enableSystemFallbacks();
    check(fonts.faceCount() == 1);
    const auto id = fonts.resolve(0x2192);
    const bool cold = !fs::exists(cache / "nuski/font_index_v1.bin");
    if (hadPrevious) ::setenv("XDG_CACHE_HOME", saved.c_str(), 1);
    else ::unsetenv("XDG_CACHE_HOME");
    fs::remove_all(cache);
    check(id != 0 && fonts.face(id).glyphId(0x2192) && cold);
    check(fonts.resolve(0x2192) == id);
#endif
}

void checkLazyFallbacks() {
    auto primary = FontFace::load(shortLoca());
    check(primary.has_value());
    auto fbBytes = mathFallbackFont();
    auto tick = std::chrono::steady_clock::now().time_since_epoch().count();
    TempFileGuard guard{std::filesystem::temp_directory_path() /
                        ("nuski_test_lazy_fb_" + std::to_string(tick) + ".ttf")};
    {
        std::ofstream out(guard.path, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(fbBytes.data()), static_cast<std::streamsize>(fbBytes.size()));
        check(bool(out));
    }

    FontNames cjkNames{"SyntheticCJK", "Regular", 400, false, {0, 1u << 27, 0, 0}};
    FontNames mathNames{"SyntheticMath", "Regular", 400, false, {0, 1u << 6, 0, 0}};
    FontCollection collection(*primary);
    collection.setFallbackCandidates({
        SystemFont{guard.path.parent_path() / "nonexistent_cjk.ttf", 0, cjkNames},
        SystemFont{guard.path, 0, mathNames},
    });
    check(collection.faceCount() == 1);
    check(collection.resolve(U'A') == 0);
    check(collection.faceCount() == 1);

    const auto rev0 = collection.revision();
    const auto mathFace = collection.resolve(0x2211);
    check(mathFace == 1);
    check(collection.faceCount() == 2);
    check(collection.revision() > rev0);
    check(collection.face(mathFace).glyphId(0x2211) == 1);

    const auto rev1 = collection.revision();
    std::error_code ec;
    std::filesystem::remove(guard.path, ec);
    check(collection.resolve(0x2211) == 1);
    check(collection.revision() == rev1);
    check(collection.resolve(0x03a9) == 0);
    check(collection.faceCount() == 2);
    check(collection.revision() == rev1);
    check(collection.resolve(0x03a9) == 0);
    check(collection.revision() == rev1);
    check(!collection.hasGlyph(0x03a9));
    check(collection.hasGlyph(0x2211));
}

constexpr std::array<std::string_view, 25> builtinIcons() {
    namespace ic = nuski::ui::icons;
    return {
        ic::search, ic::close, ic::check, ic::chevronRight, ic::chevronDown, ic::chevronUp,
        ic::folder, ic::file, ic::plus, ic::minus, ic::settings, ic::info, ic::warning, ic::error,
        ic::command, ic::menu, ic::sortAsc, ic::sortDesc, ic::refresh, ic::copy, ic::trash,
        ic::sun, ic::moon, ic::upload, ic::download,
    };
}

void checkIconAtSize(std::string_view svg, unsigned px) {
    auto mask = rasterizeSvgMask(svg, px, px);
    check(mask.has_value());
    check(mask->width == px);
    check(mask->height == px);
    check(mask->pixels.size() == size_t(px) * px);
    check(std::ranges::any_of(mask->pixels, [](uint8_t a) { return a > 0; }));
    auto rendered = nuski::ui::icons::render(svg, px);
    check(rendered.width == px);
    check(rendered.height == px);
    check(rendered.pixels == mask->pixels);
}

void checkSvgMaskAndIcons() {
    check(!rasterizeSvgMask("", 16, 16).has_value());
    check(!rasterizeSvgMask(nuski::ui::icons::search, 0, 16).has_value());
    constexpr std::string_view boxSvg =
        "<svg viewBox='0 0 24 24'><rect x='4' y='4' width='16' height='16' fill='white'/></svg>";
    auto rgba = rasterizeSvg(boxSvg, 24, 24);
    auto mask = rasterizeSvgMask(boxSvg, 24, 24);
    check(rgba.has_value());
    check(mask.has_value());
    check(mask->width == 24);
    check(mask->height == 24);
    check(mask->pixels.size() == 24 * 24);
    for (size_t i = 0; i < mask->pixels.size(); ++i) {
        check(mask->pixels[i] == rgba->pixels[i * 4 + 3]);
    }
    for (auto svg : builtinIcons()) {
        for (unsigned px : {16u, 24u, 32u}) checkIconAtSize(svg, px);
    }
}

} // namespace

int main() {
    auto raw = fixture();
    auto face = FontFace::loadFile(NUSKI_TEST_FONT);
    check(face.has_value());
    fixtureMetrics(*face);
    fixtureOutlines(*face);
    fixturePairs(*face);
    checkLegacyPairs();
    fixtureRaster(*face);
    checkDeterministicCoverage(*face);
    segmentation();
    layout(*face);
    ellipsis(*face);
    collections();
    checkOverlap();
    checkSelfIntersectingRaster();
    checkMarkPositioning();
    checkMalformedGdefAndGpos();
    checkLazyFallbacks();
    checkCommonSymbolWithoutCatalog();
    checkSvgMaskAndIcons();
    corrupt(raw);
    corrupt(openType());
    for (auto tag : {std::string_view("GPOS"), std::string_view("kern")}) {
        auto copy = raw;
        patchDword(copy, findTable(copy, tag), 0);
        auto single = FontFace::load(copy);
        check(single.has_value());
        fixturePairs(*single);
    }
}
