#include <nuski/gfx/font.h>
#include <nuski/gfx/text_layout.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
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

Bytes simpleRectangle() {
    Bytes bytes = words({1, 0, 0, 500, 500, 3, 0});
    append(bytes, Bytes{0x31, 0x21, 0x11, 0x21});
    append(bytes, words({500, -500, 500}));
    return bytes;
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

} // namespace

int main() {
    auto raw = fixture();
    auto face = FontFace::loadFile(NUSKI_TEST_FONT);
    check(face.has_value());
    fixtureMetrics(*face);
    fixtureOutlines(*face);
    fixturePairs(*face);
    fixtureRaster(*face);
    segmentation();
    layout(*face);
    ellipsis(*face);
    collections();
    checkOverlap();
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
