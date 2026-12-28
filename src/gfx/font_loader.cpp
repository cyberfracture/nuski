// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/gfx/font.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <fstream>
#include <limits>
#include <utility>

namespace nuski::gfx {
using namespace font_detail;

namespace {

std::vector<FontAxis> readAxes(Bytes fvar);

constexpr size_t max_font_size = 256 * 1024 * 1024;
constexpr size_t max_points = 65536;
constexpr size_t max_contours = 4096;
constexpr size_t max_gdef_table_size = 16 * 1024 * 1024;
constexpr size_t max_gpos_table_size = 32 * 1024 * 1024;
constexpr size_t max_gpos_lookups = 4096;
constexpr size_t max_gpos_subtables = 1024;
constexpr size_t max_legacy_kern_tables = 64;
constexpr size_t max_mark_classes = 4096;

constexpr uint32_t tag(const char (&name)[5]) {
    return (uint32_t(name[0]) << 24) | (uint32_t(name[1]) << 16) |
           (uint32_t(name[2]) << 8) | uint32_t(name[3]);
}

enum Table { Head, Maxp, Hhea, Hmtx, Cmap, Loca, Glyf, Name, Os2, Kern, Gdef, Gpos, Cff, Gsub, Colr, Cpal, Cbdt, Cblc, Sbix, Fvar, Avar, Gvar, Post, TableCount };
constexpr std::array table_tags{
    tag("head"), tag("maxp"), tag("hhea"), tag("hmtx"), tag("cmap"), tag("loca"),
    tag("glyf"), tag("name"), tag("OS/2"), tag("kern"), tag("GDEF"), tag("GPOS"), tag("CFF "),
    tag("GSUB"), tag("COLR"), tag("CPAL"), tag("CBDT"), tag("CBLC"), tag("sbix"),
    tag("fvar"), tag("avar"), tag("gvar"), tag("post")
};
using Tables = std::array<Bytes, TableCount>;

bool sfntSignature(uint32_t type) {
    return type == 0x10000 || type == tag("true") || type == tag("OTTO");
}

Bytes directory(Bytes file, uint32_t index) {
    if (index >= faceCount(file)) throw InvalidFont{};
    if (file.u32(0) != tag("ttcf")) return file;
    return file.tail(file.u32(12 + size_t(index) * 4));
}

Tables readTables(Bytes file, uint32_t index) {
    Bytes dir = directory(file, index);
    if (!sfntSignature(dir.u32(0))) throw InvalidFont{};
    auto records = dir.slice(12, size_t(dir.u16(4)) * 16);
    Tables tables{};
    for (size_t at = 0; at < records.size(); at += 16) {
        auto found = std::find(table_tags.begin(), table_tags.end(), records.u32(at));
        if (found == table_tags.end()) continue;
        tables[found - table_tags.begin()] = file.slice(records.u32(at + 8), records.u32(at + 12));
    }
    return tables;
}

// Returns the first index whose key is at least target.
template<class Key>
size_t lowerIndex(size_t count, uint32_t target, Key key) {
    size_t first = 0;
    while (first < count) {
        size_t mid = first + (count - first) / 2;
        if (key(mid) < target) first = mid + 1;
        else count = mid;
    }
    return first;
}

Bytes unicodeSubtable(Bytes cmap, size_t record) {
    uint16_t platform = cmap.u16(record);
    uint16_t encoding = cmap.u16(record + 2);
    if (platform == 0 || (platform == 3 && (encoding == 1 || encoding == 10))) {
        return cmap.tail(cmap.u32(record + 4));
    }
    return Bytes{};
}

void readCmapFormat4(Bytes sub, std::array<Bytes, 2>& result) {
    const uint16_t len = sub.u16(2);
    if (len >= 16 && sub.has(0, len)) result[0] = sub.slice(0, len);
}

void readCmapFormat12(Bytes sub, std::array<Bytes, 2>& result) {
    if (!sub.has(0, 16)) return;
    const uint32_t len = sub.u32(4);
    if (len >= 16 && sub.has(0, len)) result[1] = sub.slice(0, len);
}

void tryReadCmapRecord(Bytes cmap, size_t record, std::array<Bytes, 2>& result) {
    try {
        auto sub = unicodeSubtable(cmap, record);
        if (!sub.has(0, 4)) return;
        const uint16_t format = sub.u16(0);
        if (format == 4) readCmapFormat4(sub, result);
        else if (format == 12) readCmapFormat12(sub, result);
    } catch (const InvalidFont&) {
    }
}

std::array<Bytes, 2> readCmaps(Bytes cmap) {
    std::array<Bytes, 2> result{};
    if (!cmap.has(0, 4)) throw InvalidFont{};
    const size_t count = std::min<size_t>(cmap.u16(2), (cmap.size() - 4) / 8);
    for (size_t i = 0; i < count; ++i) {
        tryReadCmapRecord(cmap, 4 + i * 8, result);
    }
    if (result[0].size() == 0 && result[1].size() == 0) throw InvalidFont{};
    return result;
}

uint32_t map12(Bytes table, uint32_t cp) {
    if (table.size() == 0) return 0;
    size_t count = table.u32(12);
    if (count > (table.size() - 16) / 12) throw InvalidFont{};
    auto groups = table.tail(16);
    size_t i = lowerIndex(count, cp, [&](size_t n) { return groups.u32(n * 12 + 4); });
    if (i == count) return 0;
    uint32_t start = groups.u32(i * 12);
    uint32_t glyph = groups.u32(i * 12 + 8);
    if (cp < start || glyph > 0xffff || cp - start > 0xffff - glyph) return 0;
    return glyph + cp - start;
}

uint16_t map4(Bytes table, uint32_t cp) {
    if (table.size() == 0 || cp > 0xffff) return 0;
    size_t count = table.u16(6) / 2;
    table.slice(14, count * 8 + 2);
    size_t i = lowerIndex(count, cp, [&](size_t n) { return table.u16(14 + n * 2); });
    if (i == count || cp < table.u16(16 + count * 2 + i * 2)) return 0;
    uint16_t delta = table.u16(16 + count * 4 + i * 2);
    size_t range_word = 16 + count * 6 + i * 2;
    uint16_t range = table.u16(range_word);
    if (!range) return static_cast<uint16_t>(cp + delta);
    uint16_t glyph = table.u16(range_word + range + 2 * (cp - table.u16(16 + count * 2 + i * 2)));
    return glyph ? static_cast<uint16_t>(glyph + delta) : 0;
}

void appendUtf8(std::string& out, uint32_t cp) {
    if (cp < 0x80) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
        out.push_back(static_cast<char>(0xc0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 63)));
    } else {
        if (cp >= 0x10000) out.push_back(static_cast<char>(0xf0 | (cp >> 18)));
        unsigned lead = cp >= 0x10000 ? 0x80 : 0xe0;
        out.push_back(static_cast<char>(lead | ((cp >> 12) & (lead == 0xe0 ? 15 : 63))));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 63)));
        out.push_back(static_cast<char>(0x80 | (cp & 63)));
    }
}

uint32_t nameScalar(Cursor& cursor) {
    auto first = cursor.u16();
    if (first < 0xd800 || first > 0xdfff) return first;
    if (first >= 0xdc00 || cursor.done()) return 0xfffd;
    auto second = cursor.u16();
    if (second < 0xdc00 || second > 0xdfff) return 0xfffd;
    return 0x10000 + ((first - 0xd800) << 10) + (second - 0xdc00);
}

char32_t macRoman(uint8_t byte) {
    constexpr std::array<char32_t, 128> high{
        0x00c4, 0x00c5, 0x00c7, 0x00c9, 0x00d1, 0x00d6, 0x00dc, 0x00e1, 0x00e0, 0x00e2, 0x00e4, 0x00e3,
        0x00e5, 0x00e7, 0x00e9, 0x00e8, 0x00ea, 0x00eb, 0x00ed, 0x00ec, 0x00ee, 0x00ef, 0x00f1, 0x00f3,
        0x00f2, 0x00f4, 0x00f6, 0x00f5, 0x00fa, 0x00f9, 0x00fb, 0x00fc, 0x2020, 0x00b0, 0x00a2, 0x00a3,
        0x00a7, 0x2022, 0x00b6, 0x00df, 0x00ae, 0x00a9, 0x2122, 0x00b4, 0x00a8, 0x2260, 0x00c6, 0x00d8,
        0x221e, 0x00b1, 0x2264, 0x2265, 0x00a5, 0x00b5, 0x2202, 0x2211, 0x220f, 0x03c0, 0x222b, 0x00aa,
        0x00ba, 0x03a9, 0x00e6, 0x00f8, 0x00bf, 0x00a1, 0x00ac, 0x221a, 0x0192, 0x2248, 0x2206, 0x00ab,
        0x00bb, 0x2026, 0x00a0, 0x00c0, 0x00c3, 0x00d5, 0x0152, 0x0153, 0x2013, 0x2014, 0x201c, 0x201d,
        0x2018, 0x2019, 0x00f7, 0x25ca, 0x00ff, 0x0178, 0x2044, 0x20ac, 0x2039, 0x203a, 0xfb01, 0xfb02,
        0x2021, 0x00b7, 0x201a, 0x201e, 0x2030, 0x00c2, 0x00ca, 0x00c1, 0x00cb, 0x00c8, 0x00cd, 0x00ce,
        0x00cf, 0x00cc, 0x00d3, 0x00d4, 0xf8ff, 0x00d2, 0x00da, 0x00db, 0x00d9, 0x0131, 0x02c6, 0x02dc,
        0x00af, 0x02d8, 0x02d9, 0x02da, 0x00b8, 0x02dd, 0x02db, 0x02c7,
    };
    return byte < 128 ? byte : high[byte - 128];
}

std::string decodeName(Bytes bytes, bool wide) {
    std::string result;
    Cursor cursor(bytes);
    while (!cursor.done()) {
        auto cp = wide ? nameScalar(cursor) : macRoman(cursor.u8());
        if (cp) appendUtf8(result, cp);
    }
    return result;
}

int namePriority(Bytes record) {
    auto platform = record.u16(0);
    if (platform == 0) return 3;
    if (platform == 3) {
        auto encoding = record.u16(2);
        if (encoding != 0 && encoding != 1 && encoding != 10) return 0;
        return record.u16(4) == 0x409 ? 4 : 2;
    }
    if (platform == 1 && record.u16(2) == 0) return 1;
    return 0;
}

int nameSlot(uint16_t id) {
    if (id == 1 || id == 16) return 0;
    if (id == 2 || id == 17) return 1;
    return -1;
}

void readNames(Bytes table, FontNames& names) {
    if (!table.size()) return;
    auto records = table.slice(6, size_t(table.u16(2)) * 12);
    auto strings = table.tail(table.u16(4));
    std::array<int, 2> grades{};
    std::array slots{&names.family, &names.subfamily};
    for (size_t at = 0; at < records.size(); at += 12) {
        auto record = records.slice(at, 12);
        auto id = record.u16(6);
        int slot = nameSlot(id);
        if (slot < 0) continue;
        auto priority = namePriority(record);
        if (!priority) continue;
        int grade = priority + (id >= 16 ? 8 : 0);
        if (grade <= grades[slot]) continue;
        auto name = decodeName(strings.slice(record.u16(10), record.u16(8)), priority > 1);
        if (name.empty()) continue;
        *slots[slot] = std::move(name);
        grades[slot] = grade;
    }
}

void readOs2(Bytes table, FontNames& names, FontMetrics& metrics) {
    if (!table.has(0, 64)) return;
    names.weight = table.u16(4);
    metrics.strikeout_size = table.s16(26);
    metrics.strikeout_position = table.s16(28);
    metrics.panose_monospace = table.u8(35) == 9;
    auto selection = table.u16(62);
    names.italic = (selection & 1) != 0;
    for (size_t i = 0; i < names.unicode_ranges.size(); ++i) {
        names.unicode_ranges[i] = table.u32(42 + 4 * i);
    }
    if (!table.has(0, 74) || (selection & 0x0080) == 0) return;
    auto asc = table.s16(68);
    auto desc = table.s16(70);
    if (asc <= desc) return;
    metrics.ascent = asc;
    metrics.descent = desc;
    metrics.line_gap = table.s16(72);
}

void readPost(Bytes table, FontMetrics& metrics) {
    if (!table.has(0, 16)) return;
    metrics.underline_position = table.s16(8);
    metrics.underline_thickness = table.s16(10);
    metrics.fixed_pitch = table.u32(12) != 0;
}

void normalizeVerticalMetrics(Bytes os2, FontMetrics& metrics) {
    if (metrics.ascent > metrics.descent) return;
    if (os2.has(0, 74)) {
        const int16_t asc = os2.s16(68);
        const int16_t desc = os2.s16(70);
        if (asc > desc) {
            metrics.ascent = asc;
            metrics.descent = desc;
            metrics.line_gap = os2.s16(72);
            return;
        }
    }
    if (os2.has(0, 78)) {
        const int32_t winAsc = os2.u16(74);
        const int32_t winDesc = -int32_t(os2.u16(76));
        if (winAsc <= 32767 && winDesc >= -32768 && winAsc > winDesc) {
            metrics.ascent = static_cast<int16_t>(winAsc);
            metrics.descent = static_cast<int16_t>(winDesc);
            return;
        }
    }
    const int32_t upem = metrics.units_per_em;
    metrics.ascent = static_cast<int16_t>((upem * 4) / 5);
    metrics.descent = static_cast<int16_t>(-(upem / 5));
}

FontMetrics readMetrics(const Tables& tables) {
    auto head = tables[Head].slice(0, 54);
    auto hhea = tables[Hhea].slice(0, 36);
    FontMetrics result{head.u16(18), hhea.s16(4), hhea.s16(6), hhea.s16(8), tables[Maxp].u16(4)};
    auto long_count = hhea.u16(34);
    if (head.u32(12) != 0x5f0f3cf5 || result.units_per_em < 16 || result.units_per_em > 16384)
        throw InvalidFont{};
    if (!long_count || long_count > result.glyph_count) throw InvalidFont{};
    tables[Hmtx].slice(0, size_t(long_count) * 4 + size_t(result.glyph_count - long_count) * 2);
    return result;
}

std::vector<uint32_t> readLocations(const Tables& tables, uint16_t glyph_count) {
    auto format = tables[Head].s16(50);
    if (format < 0 || format > 1) throw InvalidFont{};
    Cursor cursor(tables[Loca]);
    std::vector<uint32_t> offsets;
    offsets.reserve(size_t(glyph_count) + 1);
    uint32_t previous = 0;
    for (size_t i = 0; i <= glyph_count; ++i) {
        auto offset = format ? cursor.take(4).u32(0) : uint32_t(cursor.u16()) * 2;
        if (offset < previous || offset > tables[Glyf].size()) throw InvalidFont{};
        offsets.push_back(offset);
        previous = offset;
    }
    return offsets;
}

std::optional<int16_t> kernValue(Bytes sub, uint32_t key) {
    size_t count = sub.u16(6);
    auto pairs = sub.slice(14, count * 6);
    size_t i = lowerIndex(count, key, [&](size_t n) { return pairs.u32(n * 6); });
    if (i == count || pairs.u32(i * 6) != key) return std::nullopt;
    return pairs.s16(i * 6 + 4);
}

bool usableKernSubtable(Bytes sub) {
    if (!sub.has(0, 14) || (sub.u16(4) & 0xff07) != 1) return false;
    const size_t pairs = sub.u16(6);
    return pairs != 0 && sub.has(14, pairs * 6);
}

// Keep views into the face's bytes. Walking the directory for every ASCII
// pair makes even empty or unsupported subtables expensive during font load.
std::vector<Bytes> readLegacyKern(Bytes table) {
    if (!table.has(0, 4) || table.u16(0) != 0) return {};
    std::vector<Bytes> subtables;
    const size_t count = std::min<size_t>(table.u16(2), max_legacy_kern_tables);
    size_t at = 4;
    for (size_t i = 0; i < count; ++i) {
        if (!table.has(at, 6)) break;
        const size_t len = table.u16(at + 2);
        if (len < 6 || !table.has(at, len)) break;
        const auto sub = table.slice(at, len);
        if (usableKernSubtable(sub)) subtables.push_back(sub);
        at += len;
    }
    return subtables;
}

int32_t legacyKern(std::span<const Bytes> subtables, uint32_t key) {
    // At most 64 signed 16-bit adjustments contribute to one pair.
    int32_t value = 0;
    for (const auto sub : subtables) {
        const auto adjustment = kernValue(sub, key);
        if (adjustment) value = (sub.u16(4) & 8) ? *adjustment : value + *adjustment;
    }
    return value;
}

std::optional<size_t> coverageIndex(Bytes coverage, uint16_t glyph) {
    auto count = coverage.u16(2);
    if (coverage.u16(0) == 1) {
        auto records = coverage.slice(4, size_t(count) * 2);
        auto i = lowerIndex(count, glyph, [&](size_t n) { return records.u16(n * 2); });
        if (i < count && records.u16(i * 2) == glyph) return i;
    } else if (coverage.u16(0) == 2) {
        auto records = coverage.slice(4, size_t(count) * 6);
        auto i = lowerIndex(count, glyph, [&](size_t n) { return records.u16(n * 6 + 2); });
        if (i < count && records.u16(i * 6) <= glyph)
            return size_t(records.u16(i * 6 + 4)) + glyph - records.u16(i * 6);
    }
    return std::nullopt;
}

uint16_t classDefValue(Bytes classes, uint16_t glyph) {
    if (classes.u16(0) == 1) {
        auto first = classes.u16(2);
        if (glyph < first || glyph - first >= classes.u16(4)) return 0;
        return classes.u16(6 + size_t(glyph - first) * 2);
    }
    if (classes.u16(0) != 2) return 0;
    auto count = classes.u16(2);
    auto records = classes.slice(4, size_t(count) * 6);
    auto i = lowerIndex(count, glyph, [&](size_t n) { return records.u16(n * 6 + 2); });
    if (i == count || records.u16(i * 6) > glyph) return 0;
    return records.u16(i * 6 + 4);
}

bool validClassDef(Bytes classes) {
    if (!classes.has(0, 4)) return false;
    auto format = classes.u16(0);
    if (format == 1) return classes.has(0, 6) && classes.has(6, size_t(classes.u16(4)) * 2);
    if (format == 2) return classes.has(4, size_t(classes.u16(2)) * 6);
    return false;
}

Bytes readGdefGlyphClassDef(Bytes gdef) {
    if (gdef.size() < 12 || gdef.size() > max_gdef_table_size || gdef.u16(0) != 1) return {};
    auto offset = gdef.u16(4);
    if (offset == 0 || !gdef.has(offset, 4)) return {};
    auto classes = gdef.tail(offset);
    return validClassDef(classes) ? classes : Bytes{};
}

struct PairFormat {
    uint16_t first, second;
    size_t stride() const { return 2 * (std::popcount(first) + std::popcount(second)); }
};

struct ValueRecord { int16_t x{}, y{}, advance{}; };

ValueRecord readValue(Cursor& cursor, uint16_t format) {
    ValueRecord result{};
    if (format & 1) result.x = cursor.s16();
    if (format & 2) result.y = cursor.s16();
    if (format & 4) result.advance = cursor.s16();
    cursor.take(2 * std::popcount(unsigned(format & 0xf8)));
    return result;
}

std::optional<Bytes> pairByGlyph(Bytes sub, size_t index, uint16_t right, PairFormat format) {
    if (index >= sub.u16(8)) return std::nullopt;
    auto set = sub.tail(sub.u16(10 + index * 2));
    auto count = set.u16(0);
    size_t stride = format.stride() + 2;
    auto pairs = set.slice(2, count * stride);
    size_t i = lowerIndex(count, right, [&](size_t n) { return pairs.u16(n * stride); });
    if (i == count || pairs.u16(i * stride) != right) return std::nullopt;
    return pairs.slice(i * stride + 2, format.stride());
}

std::optional<Bytes> pairByClass(Bytes sub, uint16_t left, uint16_t right, PairFormat format) {
    size_t row = classDefValue(sub.tail(sub.u16(8)), left);
    size_t col = classDefValue(sub.tail(sub.u16(10)), right);
    size_t cols = sub.u16(14);
    if (row >= sub.u16(12) || col >= cols) return std::nullopt;
    auto data = sub.tail(16);
    size_t stride = format.stride();
    size_t index = row * cols + col;
    if (stride && index >= data.size() / stride) throw InvalidFont{};
    return data.slice(index * stride, stride);
}

std::optional<PairAdjustment> pairPosition(Bytes sub, uint16_t left, uint16_t right) {
    auto coverage = coverageIndex(sub.tail(sub.u16(2)), left);
    if (!coverage) return std::nullopt;
    PairFormat format{sub.u16(4), sub.u16(6)};
    if ((format.first | format.second) & 0xff00) return std::nullopt;
    std::optional<Bytes> record;
    if (sub.u16(0) == 1) record = pairByGlyph(sub, *coverage, right, format);
    if (sub.u16(0) == 2) record = pairByClass(sub, left, right, format);
    if (!record) return std::nullopt;
    Cursor cursor(*record);
    auto a = readValue(cursor, format.first);
    auto b = readValue(cursor, format.second);
    return PairAdjustment{a.advance, b.advance, a.x, a.y, b.x, b.y};
}

std::optional<PairAdjustment> lookupPair(Bytes lookup, uint16_t left, uint16_t right) {
    if (!lookup.has(0, 6)) return std::nullopt;
    auto type = lookup.u16(0);
    if (type != 2 && type != 9) return std::nullopt;
    const size_t count = std::min<size_t>(lookup.u16(4), max_gpos_subtables);
    for (size_t i = 0; i < count; ++i) {
        auto sub = lookup.tail(lookup.u16(6 + i * 2));
        if (type == 9) {
            if (sub.u16(0) != 1 || sub.u16(2) != 2) continue;
            sub = sub.tail(sub.u32(4));
        }
        if (auto pair = pairPosition(sub, left, right)) return pair;
    }
    return std::nullopt;
}

void addPair(PairAdjustment& sum, const PairAdjustment& value) {
    sum.first_advance += value.first_advance;
    sum.second_advance += value.second_advance;
    sum.first_x += value.first_x;
    sum.first_y += value.first_y;
    sum.second_x += value.second_x;
    sum.second_y += value.second_y;
}

void selectFeatures(Bytes features, uint32_t featureTag, std::vector<bool>& selected) {
    std::vector<bool> seen(std::min(features.size(), size_t(65536)));
    size_t budget = 1024 * 1024;
    for (size_t i = 0; i < features.u16(0); ++i) {
        auto record = features.slice(2 + i * 6, 6);
        if (record.u32(0) != featureTag) continue;
        auto offset = record.u16(4);
        auto feature = features.tail(offset);
        auto count = feature.u16(2);
        if (seen[offset]) continue;
        seen[offset] = true;
        if (count > budget) throw InvalidFont{};
        budget -= count;
        for (size_t j = 0; j < count; ++j) {
            auto index = feature.u16(4 + j * 2);
            if (index >= selected.size()) throw InvalidFont{};
            selected[index] = true;
        }
    }
}

std::vector<Bytes> featureLookups(Bytes table, uint32_t featureTag) {
    if (!table.has(0, 10) || table.size() > max_gpos_table_size || table.u16(0) != 1) return {};
    auto features = table.tail(table.u16(6));
    auto lookups = table.tail(table.u16(8));
    size_t lookupCount = lookups.u16(0);
    if (lookupCount > max_gpos_lookups) throw InvalidFont{};
    std::vector<bool> selected(lookupCount);
    selectFeatures(features, featureTag, selected);
    std::vector<Bytes> result;
    for (size_t i = 0; i < selected.size(); ++i) {
        if (selected[i]) result.push_back(lookups.tail(lookups.u16(2 + i * 2)));
    }
    return result;
}

std::vector<Bytes> safeFeatureLookups(Bytes table, uint32_t featureTag) {
    try {
        return featureLookups(table, featureTag);
    } catch (const InvalidFont&) {
        return {};
    }
}

struct Anchor {
    int16_t x{}, y{};
};

std::optional<Anchor> readAnchor(Bytes table, uint16_t offset) {
    if (offset == 0 || !table.has(offset, 6)) return std::nullopt;
    auto anchor = table.tail(offset);
    auto format = anchor.u16(0);
    if (format == 1) return Anchor{anchor.s16(2), anchor.s16(4)};
    if (format == 2 && anchor.has(0, 8)) return Anchor{anchor.s16(2), anchor.s16(4)};
    if (format == 3 && anchor.has(0, 10)) return Anchor{anchor.s16(2), anchor.s16(4)};
    return std::nullopt;
}

struct MarkEntry {
    uint16_t mark_class{};
    Anchor anchor;
};

std::optional<MarkEntry> readMarkEntry(Bytes sub, size_t markIndex, uint16_t classCount) {
    if (classCount == 0 || classCount > max_mark_classes) return std::nullopt;
    auto array = sub.tail(sub.u16(8));
    if (markIndex >= array.u16(0)) return std::nullopt;
    auto rec = array.slice(2 + markIndex * 4, 4);
    uint16_t markClass = rec.u16(0);
    if (markClass >= classCount) return std::nullopt;
    auto anchor = readAnchor(array, rec.u16(2));
    if (!anchor) return std::nullopt;
    return MarkEntry{markClass, *anchor};
}

std::optional<Anchor> readBaseAnchor(Bytes sub, size_t baseIndex, uint16_t classCount, uint16_t markClass) {
    auto array = sub.tail(sub.u16(10));
    auto count = array.u16(0);
    size_t stride = size_t(classCount) * 2;
    if (baseIndex >= count || count > (array.size() - 2) / stride) return std::nullopt;
    return readAnchor(array, array.u16(2 + baseIndex * stride + size_t(markClass) * 2));
}

std::optional<MarkAdjustment> markPosition(Bytes sub, uint16_t baseGlyph, uint16_t markGlyph) {
    if (!sub.has(0, 12) || sub.u16(0) != 1) return std::nullopt;
    auto markIndex = coverageIndex(sub.tail(sub.u16(2)), markGlyph);
    if (!markIndex) return std::nullopt;
    auto baseIndex = coverageIndex(sub.tail(sub.u16(4)), baseGlyph);
    if (!baseIndex) return std::nullopt;
    uint16_t classCount = sub.u16(6);
    auto mark = readMarkEntry(sub, *markIndex, classCount);
    if (!mark) return std::nullopt;
    auto base = readBaseAnchor(sub, *baseIndex, classCount, mark->mark_class);
    if (!base) return std::nullopt;
    return MarkAdjustment{int32_t(base->x) - int32_t(mark->anchor.x),
                          int32_t(base->y) - int32_t(mark->anchor.y), true};
}

std::optional<Bytes> unwrapExtension(Bytes sub, uint16_t expectedType) {
    if (!sub.has(0, 8) || sub.u16(0) != 1 || sub.u16(2) != expectedType) return std::nullopt;
    return sub.tail(sub.u32(4));
}

std::optional<MarkAdjustment> lookupMark(Bytes lookup, uint16_t expectedType,
                                         uint16_t baseGlyph, uint16_t markGlyph) {
    if (!lookup.has(0, 6)) return std::nullopt;
    auto type = lookup.u16(0);
    if (type != expectedType && type != 9) return std::nullopt;
    size_t count = std::min<size_t>(lookup.u16(4), max_gpos_subtables);
    for (size_t i = 0; i < count; ++i) {
        auto sub = lookup.tail(lookup.u16(6 + i * 2));
        if (type == 9) {
            auto unwrapped = unwrapExtension(sub, expectedType);
            if (!unwrapped) continue;
            sub = *unwrapped;
        }
        if (auto adj = markPosition(sub, baseGlyph, markGlyph)) return adj;
    }
    return std::nullopt;
}

struct TTPoint {
    FontPoint position;
    bool on_curve{};
};

struct TTOutline {
    double advance_delta{}, origin_delta{};
    std::vector<TTPoint> points;
    std::vector<size_t> ends; // Exclusive point indices.
};

int32_t coordinateDelta(Cursor& cursor, uint8_t flag) {
    if (flag & 2) {
        auto value = cursor.u8();
        return (flag & 16) ? value : -int32_t(value);
    }
    if (flag & 16) return 0;
    return cursor.s16();
}

std::vector<uint8_t> pointFlags(Cursor& cursor, size_t count) {
    std::vector<uint8_t> flags;
    flags.reserve(count);
    while (flags.size() < count) {
        auto flag = cursor.u8();
        size_t repeat = (flag & 8) ? cursor.u8() + 1u : 1u;
        if (repeat > count - flags.size()) throw InvalidFont{};
        flags.insert(flags.end(), repeat, flag);
    }
    return flags;
}

struct OutlineBudget {
    size_t variations{4 * 1024 * 1024};
    size_t points{max_points}, contours{max_contours}, components{1024};
    void consumeVariations(size_t cost) {
        if (cost > variations) throw InvalidFont{};
        variations -= cost;
    }
    void consume(size_t point_count, size_t contour_count) {
        if (point_count > points || contour_count > contours) throw InvalidFont{};
        points -= point_count;
        contours -= contour_count;
    }
};

TTOutline readSimple(Cursor& cursor, size_t contours, OutlineBudget& budget) {
    TTOutline outline;
    if (!contours) return outline;
    if (contours > budget.contours) throw InvalidFont{};
    size_t count = 0;
    for (size_t i = 0; i < contours; ++i) {
        size_t end = size_t(cursor.u16()) + 1;
        if (end <= count) throw InvalidFont{};
        outline.ends.push_back(end);
        count = end;
    }
    budget.consume(count, contours);
    cursor.take(cursor.u16());
    auto flags = pointFlags(cursor, count);
    outline.points.resize(count);
    int32_t x = 0, y = 0;
    for (size_t i = 0; i < count; ++i) {
        x += coordinateDelta(cursor, flags[i]);
        outline.points[i] = {{double(x), 0}, (flags[i] & 1) != 0};
    }
    for (size_t i = 0; i < count; ++i) {
        y += coordinateDelta(cursor, flags[i] >> 1);
        outline.points[i].position.y = y;
    }
    return outline;
}

constexpr uint16_t wide_args = 1, xy_args = 2, round_xy = 4, uniform_scale = 8,
                   more_components = 32, xy_scale = 64, full_matrix = 128,
                   instructions = 256, scaled_offset = 2048;

struct Component {
    uint16_t flags, glyph;
    int a{}, b{};
    double xx{1}, xy{}, yx{}, yy{1};
    FontPoint transform(FontPoint p) const { return {xx * p.x + yx * p.y, xy * p.x + yy * p.y}; }
};

int componentArg(Cursor& cursor, uint16_t flags) {
    if (flags & wide_args) return (flags & xy_args) ? int(cursor.s16()) : int(cursor.u16());
    return (flags & xy_args) ? int(cursor.s8()) : int(cursor.u8());
}

Component readComponent(Cursor& cursor) {
    Component c{cursor.u16(), cursor.u16()};
    c.a = componentArg(cursor, c.flags);
    c.b = componentArg(cursor, c.flags);
    auto scale = [&] { return cursor.s16() / 16384.0; };
    if (c.flags & uniform_scale) c.xx = c.yy = scale();
    else if (c.flags & xy_scale) { c.xx = scale(); c.yy = scale(); }
    else if (c.flags & full_matrix) { c.xx = scale(); c.xy = scale(); c.yx = scale(); c.yy = scale(); }
    return c;
}

FontPoint componentOffset(const TTOutline& parent, const TTOutline& child, const Component& c) {
    if (c.flags & xy_args) {
        FontPoint offset{double(c.a), double(c.b)};
        if (c.flags & scaled_offset) offset = c.transform(offset);
        if (c.flags & round_xy) return {std::round(offset.x), std::round(offset.y)};
        return offset;
    }
    if (size_t(c.a) >= parent.points.size() || size_t(c.b) >= child.points.size())
        throw InvalidFont{};
    auto a = parent.points[c.a].position;
    auto b = c.transform(child.points[c.b].position);
    return {a.x - b.x, a.y - b.y};
}

void appendComponent(TTOutline& parent, const TTOutline& child, const Component& c, FontPoint delta) {
    auto offset = componentOffset(parent, child, c);
    if (c.flags & xy_args) {
        offset.x += delta.x;
        offset.y += delta.y;
    }
    for (auto end : child.ends) parent.ends.push_back(parent.points.size() + end);
    for (auto point : child.points) {
        auto p = c.transform(point.position);
        parent.points.push_back({{p.x + offset.x, p.y + offset.y}, point.on_curve});
    }
}

struct TrueType {
    Bytes glyf;
    std::span<const uint32_t> offsets;
    Bytes gvar{};
    std::span<const int16_t> axes{};
    void vary(TTOutline& shape, uint16_t glyph, unsigned depth, OutlineBudget& budget) const;
    TTOutline read(uint16_t glyph, unsigned depth, OutlineBudget& budget) const;
    TTOutline composite(Cursor& cursor, uint16_t glyph, unsigned depth, OutlineBudget& budget) const;
};

TTOutline TrueType::read(uint16_t glyph, unsigned depth, OutlineBudget& budget) const {
    if (depth >= 8 || size_t(glyph) + 1 >= offsets.size()) throw InvalidFont{};
    auto start = offsets[glyph];
    auto end = offsets[glyph + 1];
    if (start == end) {
        TTOutline empty;
        vary(empty, glyph, depth, budget);
        return empty;
    }
    Cursor cursor(glyf.slice(start, end - start));
    int contour_count = cursor.s16();
    cursor.take(8);
    if (contour_count >= 0) {
        auto shape = readSimple(cursor, size_t(contour_count), budget);
        vary(shape, glyph, depth, budget);
        return shape;
    }
    if (contour_count != -1) throw InvalidFont{};
    return composite(cursor, glyph, depth, budget);
}

TTOutline TrueType::composite(Cursor& cursor, uint16_t glyph, unsigned depth, OutlineBudget& budget) const {
    TTOutline parent;
    std::vector<Component> parts;
    uint16_t flags;
    bool has_instructions = false;
    do {
        if (!budget.components) throw InvalidFont{};
        --budget.components;
        auto c = readComponent(cursor);
        flags = c.flags;
        has_instructions |= (flags & instructions) != 0;
        parts.push_back(c);
    } while (flags & more_components);
    if (has_instructions) cursor.take(cursor.u16());
    TTOutline deltas;
    deltas.points.resize(parts.size());
    vary(deltas, glyph, depth, budget);
    parent.advance_delta = deltas.advance_delta;
    parent.origin_delta = deltas.origin_delta;
    for (size_t i = 0; i < parts.size(); ++i) {
        auto& c = parts[i];
        appendComponent(parent, read(c.glyph, depth + 1, budget), c, deltas.points[i].position);
    }
    return parent;
}

FontPoint midpoint(FontPoint a, FontPoint b) { return {(a.x + b.x) / 2, (a.y + b.y) / 2}; }

OutlineContour makeContour(std::span<const TTPoint> points) {
    OutlineContour result;
    if (points.front().on_curve) {
        result.start = points.front().position;
        points = points.subspan(1);
    } else if (points.back().on_curve) {
        result.start = points.back().position;
        points = points.first(points.size() - 1);
    } else {
        result.start = midpoint(points.back().position, points.front().position);
    }
    std::optional<FontPoint> control;
    for (auto point : points) {
        if (point.on_curve) {
            if (control) result.segments.push_back({CurveKind::Quadratic, point.position, *control, {}});
            else result.segments.push_back({CurveKind::Line, point.position, {}, {}});
            control.reset();
        } else {
            if (control) {
                auto to = midpoint(*control, point.position);
                result.segments.push_back({CurveKind::Quadratic, to, *control, {}});
            }
            control = point.position;
        }
    }
    if (control) result.segments.push_back({CurveKind::Quadratic, result.start, *control, {}});
    return result;
}

GlyphOutline normalize(const TTOutline& raw) {
    GlyphOutline result;
    size_t start = 0;
    for (auto end : raw.ends) {
        result.push_back(makeContour(std::span(raw.points).subspan(start, end - start)));
        start = end;
    }
    return result;
}

} // namespace

namespace font_detail {

std::optional<size_t> coverage(Bytes table, uint16_t glyph) { return coverageIndex(table, glyph); }
uint16_t glyphClassValue(Bytes table, uint16_t glyph) { return classDefValue(table, glyph); }

std::vector<uint8_t> readFontFile(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    auto size = file.tellg();
    if (size <= 0 || size > std::streamoff(max_font_size)) return {};
    std::vector<uint8_t> bytes(static_cast<size_t>(size));
    file.seekg(0);
    if (!file.read(reinterpret_cast<char*>(bytes.data()), size)) return {};
    return bytes;
}

uint32_t faceCount(Bytes bytes) {
    if (!bytes.has(0, 4)) return 0;
    auto type = bytes.u32(0);
    if (type != tag("ttcf")) return sfntSignature(type) ? 1 : 0;
    if (!bytes.has(0, 12)) return 0;
    auto count = bytes.u32(8);
    if (count > (bytes.size() - 12) / 4) return 0;
    return count;
}

} // namespace font_detail

struct FontFace::Data {
    struct PairSlot {
        uint32_t key{};
        uint16_t value_index{};
    };
    uint64_t revision{};
    std::vector<FontAxis> axes;
    std::vector<uint8_t> bytes;
    Tables tables{};
    FontMetrics metrics;
    FontNames names;
    std::array<Bytes, 2> cmaps{};
    std::vector<uint32_t> locations;
    Bytes gdef_glyph_class_def;
    std::vector<Bytes> lookups;
    std::vector<Bytes> legacy_kern;
    std::vector<Bytes> mark_lookups;
    std::vector<Bytes> mkmk_lookups;
    CffFont cff;
    bool has_kerning{};
    bool ascii_cache_ready{};
    std::array<int32_t, 256> ascii_glyph_set{};
    std::vector<PairSlot> ascii_pair_slots;
    std::vector<PairAdjustment> ascii_pair_values;

    static bool isNonZeroPair(const PairAdjustment& pair) {
        return (pair.first_advance | pair.second_advance | pair.first_x |
                pair.first_y | pair.second_x | pair.second_y) != 0;
    }

    uint16_t mapCodepoint(char32_t cp) const {
        uint32_t glyph = 0;
        try {
            glyph = map12(cmaps[1], cp);
        } catch (const InvalidFont&) {
            glyph = 0;
        }
        if (!glyph) {
            try {
                glyph = map4(cmaps[0], cp);
            } catch (const InvalidFont&) {
                glyph = 0;
            }
        }
        return glyph < metrics.glyph_count ? static_cast<uint16_t>(glyph) : 0;
    }

    bool hasAsciiGlyph(uint16_t glyph) const {
        uint32_t idx = (uint32_t(glyph) * 40503u) & 255u;
        while (ascii_glyph_set[idx] >= 0) {
            if (ascii_glyph_set[idx] == glyph) return true;
            idx = (idx + 1u) & 255u;
        }
        return false;
    }

    void insertAsciiGlyph(uint16_t glyph) {
        uint32_t idx = (uint32_t(glyph) * 40503u) & 255u;
        while (ascii_glyph_set[idx] >= 0) {
            if (ascii_glyph_set[idx] == glyph) return;
            idx = (idx + 1u) & 255u;
        }
        ascii_glyph_set[idx] = glyph;
    }

    PairAdjustment findCachedPair(uint32_t key) const {
        if (ascii_pair_slots.empty()) return {};
        size_t mask = ascii_pair_slots.size() - 1;
        size_t idx = ((key ^ (key >> 16)) * 2654435761u) & mask;
        while (ascii_pair_slots[idx].value_index != 0) {
            if (ascii_pair_slots[idx].key == key)
                return ascii_pair_values[ascii_pair_slots[idx].value_index - 1];
            idx = (idx + 1) & mask;
        }
        return {};
    }

    MarkAdjustment computeMark(uint16_t baseGlyph, uint16_t markGlyph, bool markToMark) const {
        const auto& list = markToMark ? mkmk_lookups : mark_lookups;
        const uint16_t expectedType = markToMark ? 6 : 4;
        MarkAdjustment result{};
        for (auto lookup : list) {
            if (auto adj = lookupMark(lookup, expectedType, baseGlyph, markGlyph)) result = *adj;
        }
        return result;
    }

    PairAdjustment computePair(uint16_t left, uint16_t right) const {
        PairAdjustment result;
        bool matched = false;
        for (auto lookup : lookups) {
            if (auto pair = lookupPair(lookup, left, right)) {
                addPair(result, *pair);
                matched = true;
            }
        }
        if (!matched) result.first_advance = legacyKern(legacy_kern, (uint32_t(left) << 16) | right);
        return result;
    }

    std::vector<uint16_t> collectAsciiGlyphs() {
        std::vector<uint16_t> glyphs;
        ascii_glyph_set.fill(-1);
        for (char32_t cp = 0; cp < 128; ++cp) {
            uint16_t glyph = mapCodepoint(cp);
            if (glyph == 0 || hasAsciiGlyph(glyph)) continue;
            insertAsciiGlyph(glyph);
            glyphs.push_back(glyph);
        }
        return glyphs;
    }

    void populatePairSlots(std::span<const uint32_t> keys) {
        if (keys.empty()) return;
        size_t size = 64;
        while (size < keys.size() * 2) size <<= 1;
        ascii_pair_slots.assign(size, PairSlot{});
        size_t mask = size - 1;
        for (size_t i = 0; i < keys.size(); ++i) {
            size_t idx = ((keys[i] ^ (keys[i] >> 16)) * 2654435761u) & mask;
            while (ascii_pair_slots[idx].value_index != 0) idx = (idx + 1) & mask;
            ascii_pair_slots[idx] = {keys[i], static_cast<uint16_t>(i + 1)};
        }
    }

    void buildPairCache() {
        legacy_kern = readLegacyKern(tables[Kern]);
        has_kerning = !lookups.empty() || !legacy_kern.empty();
        if (!has_kerning) return;
        std::vector<uint32_t> keys;
        std::vector<PairAdjustment> values;
        try {
            auto asciiGlyphs = collectAsciiGlyphs();
            for (uint16_t left : asciiGlyphs) {
                for (uint16_t right : asciiGlyphs) {
                    auto pair = computePair(left, right);
                    if (!isNonZeroPair(pair)) continue;
                    keys.push_back((uint32_t(left) << 16) | right);
                    values.push_back(pair);
                }
            }
        } catch (const InvalidFont&) {
            ascii_glyph_set.fill(-1);
            return;
        }
        ascii_pair_values = std::move(values);
        populatePairSlots(keys);
        ascii_cache_ready = true;
    }
};

FontFace::FontFace(std::shared_ptr<const Data> data) : data_(std::move(data)) {}

std::optional<FontFace> FontFace::parse(std::vector<uint8_t> bytes, uint32_t index) {
    try {
        auto data = std::make_shared<Data>();
        static std::atomic<uint64_t> next{1};
        data->revision = next.fetch_add(1, std::memory_order_relaxed);
        data->bytes = std::move(bytes);
        data->tables = readTables(Bytes(data->bytes), index);
        const auto& tables = data->tables;
        data->metrics = readMetrics(tables);
        data->cmaps = readCmaps(tables[Cmap]);
        readNames(tables[Name], data->names);
        data->names.italic = (tables[Head].u16(44) & 2) != 0;
        readOs2(tables[Os2], data->names, data->metrics);
        readPost(tables[Post], data->metrics);
        normalizeVerticalMetrics(tables[Os2], data->metrics);
        data->gdef_glyph_class_def = readGdefGlyphClassDef(tables[Gdef]);
        data->lookups = safeFeatureLookups(tables[Gpos], tag("kern"));
        data->mark_lookups = safeFeatureLookups(tables[Gpos], tag("mark"));
        data->mkmk_lookups = safeFeatureLookups(tables[Gpos], tag("mkmk"));
        data->buildPairCache();
        if (tables[Cff].size()) {
            data->cff = parseCff(tables[Cff], data->metrics.glyph_count, data->metrics.units_per_em);
        } else {
            if (tables[Loca].size() || !(tables[Sbix].size() || tables[Cbdt].size()))
                data->locations = readLocations(tables, data->metrics.glyph_count);
            if (!data->locations.empty()) data->axes = readAxes(tables[Fvar]);
        }
        return FontFace(std::move(data));
    } catch (const InvalidFont&) {
        return std::nullopt;
    }
}

std::optional<FontFace> FontFace::load(std::span<const uint8_t> bytes, uint32_t index) {
    if (bytes.size() > max_font_size) return std::nullopt;
    return parse({bytes.begin(), bytes.end()}, index);
}

std::optional<FontFace> FontFace::loadFile(const std::filesystem::path& path, uint32_t index) {
    return parse(readFontFile(path), index);
}

const FontMetrics& FontFace::metrics() const noexcept { return data_->metrics; }

bool FontFace::isFixedPitch() const noexcept {
    return metrics().fixed_pitch || metrics().panose_monospace;
}

const FontNames& FontFace::names() const noexcept { return data_->names; }

uint16_t FontFace::glyphId(char32_t codepoint) const {
    if (codepoint > 0x10ffff || (codepoint >= 0xd800 && codepoint <= 0xdfff)) return 0;
    try {
        return data_->mapCodepoint(codepoint);
    } catch (const InvalidFont&) {
        return 0;
    }
}

GlyphMetrics FontFace::glyphMetrics(uint16_t glyph) const {
    if (glyph >= metrics().glyph_count) return {};
    auto table = data_->tables[Hmtx];
    size_t count = data_->tables[Hhea].u16(34);
    size_t advance = std::min(size_t(glyph), count - 1) * 4;
    size_t bearing = glyph < count ? advance + 2 : count * 4 + (glyph - count) * 2;
    return {table.u16(advance), table.s16(bearing)};
}

GlyphClass FontFace::glyphClass(uint16_t glyph) const {
    if (glyph >= metrics().glyph_count || !data_->gdef_glyph_class_def.size())
        return GlyphClass::Unclassified;
    try {
        auto raw = classDefValue(data_->gdef_glyph_class_def, glyph);
        return raw <= 4 ? static_cast<GlyphClass>(raw) : GlyphClass::Unclassified;
    } catch (const InvalidFont&) {
        return GlyphClass::Unclassified;
    }
}

PairAdjustment FontFace::pairAdjustment(uint16_t left, uint16_t right) const {
    if (!data_->has_kerning || left >= metrics().glyph_count || right >= metrics().glyph_count) return {};
    if (data_->ascii_cache_ready && data_->hasAsciiGlyph(left) && data_->hasAsciiGlyph(right))
        return data_->findCachedPair((uint32_t(left) << 16) | right);
    try {
        return data_->computePair(left, right);
    } catch (const InvalidFont&) {
        return {};
    }
}

MarkAdjustment FontFace::markAdjustment(uint16_t baseGlyph, uint16_t markGlyph, bool markToMark) const {
    if (baseGlyph >= metrics().glyph_count || markGlyph >= metrics().glyph_count) return {};
    if ((markToMark ? data_->mkmk_lookups : data_->mark_lookups).empty()) return {};
    try {
        return data_->computeMark(baseGlyph, markGlyph, markToMark);
    } catch (const InvalidFont&) {
        return {};
    }
}

int32_t FontFace::kerning(uint16_t left, uint16_t right) const {
    auto pair = pairAdjustment(left, right);
    auto sum = int64_t(pair.first_advance) + pair.second_advance;
    return static_cast<int32_t>(std::clamp(sum, int64_t(std::numeric_limits<int32_t>::min()),
                                          int64_t(std::numeric_limits<int32_t>::max())));
}

std::optional<GlyphOutline> FontFace::outline(uint16_t glyph) const {
    if (glyph >= metrics().glyph_count) return std::nullopt;
    try {
        if (!data_->cff.charstrings.empty()) return decodeCff(data_->cff, glyph);
        OutlineBudget budget;
        return normalize(TrueType{data_->tables[Glyf], data_->locations}.read(glyph, 0, budget));
    } catch (const InvalidFont&) {
        return std::nullopt;
    }
}

namespace {

std::vector<FontAxis> readAxes(Bytes fvar) {
    try {
        if (!fvar.size() || fvar.u32(0) != 0x10000) return {};
        size_t n = fvar.u16(8), stride = fvar.u16(10);
        if (stride < 20 || n > 64) return {};
        Cursor records(fvar.slice(fvar.u16(4), n * stride));
        std::vector<FontAxis> axes;
        while (!records.done()) {
            auto a = records.take(stride);
            FontAxis axis{a.u32(0), a.s32(4) / 65536., a.s32(8) / 65536., a.s32(12) / 65536.,
                          a.u16(16), a.u16(18)};
            if (axis.minimum > axis.default_value || axis.default_value > axis.maximum) return {};
            axes.push_back(axis);
        }
        return axes;
    } catch (const InvalidFont&) { return {}; }
}

int16_t normalized(const FontAxis& axis, std::span<const FontVariation> values) {
    for (auto [key, v] : values) {
        if (key != axis.tag || !std::isfinite(v)) continue;
        v = std::clamp(v, axis.minimum, axis.maximum);
        double diff = v - axis.default_value;
        if (!diff) return 0;
        double end = diff < 0 ? axis.minimum : axis.maximum;
        return int16_t(std::round(16384 * diff / std::abs(end - axis.default_value)));
    }
    return 0;
}

void checkSegment(size_t i, int x, int next, int to) {
    if (next <= x || next > 16384 || std::abs(to) > 16384) throw InvalidFont{};
    if (!i && (next != -16384 || to != next)) throw InvalidFont{};
}

int16_t mapAxis(Cursor& c, int16_t value) {
    auto count = c.u16();
    if (!count) return value;
    int x = -16385, y = 0;
    bool origin = false;
    int16_t mapped = value;
    for (size_t i = 0; i < count; ++i) {
        int next = c.s16(), to = c.s16();
        checkSegment(i, x, next, to);
        origin |= next == 0 && to == 0;
        if (x < value && value <= next)
            mapped = int16_t(std::round(std::lerp(double(y), double(to), double(value - x) / (next - x))));
        x = next;
        y = to;
    }
    if (!origin || x != 16384 || y != x) throw InvalidFont{};
    return mapped;
}

std::vector<int16_t> remap(Bytes avar, std::vector<int16_t> values) {
    try {
        if (!avar.size() || avar.u16(0) != 1 || avar.u16(6) != values.size()) return values;
        Cursor data(avar.tail(8));
        auto mapped = values;
        for (auto& coord : mapped) coord = mapAxis(data, coord);
        return mapped;
    } catch (const InvalidFont&) { return values; }
}

using Indices = std::vector<size_t>;

Indices pointNumbers(Cursor& c, size_t limit) {
    size_t count = c.u8();
    if (count & 128) count = ((count & 127) << 8) | c.u8();
    Indices points;
    size_t point = 0;
    while (points.size() < count) {
        auto run = c.u8();
        size_t n = (run & 127) + 1;
        if (n > count - points.size()) throw InvalidFont{};
        while (n--) {
            point += (run & 128) ? c.u16() : c.u8();
            if (point >= limit) throw InvalidFont{};
            points.push_back(point);
        }
    }
    return points;
}

void unpack(Cursor& c, const Indices& indices, std::vector<FontPoint>& out, double FontPoint::*coord) {
    size_t n = indices.empty() ? out.size() : indices.size();
    size_t i = 0;
    while (i < n) {
        auto run = c.u8();
        size_t len = (run & 63) + 1;
        if (len > n - i) throw InvalidFont{};
        while (len--) {
            auto index = indices.empty() ? i : indices[i];
            if (!(run & 128)) out[index].*coord += (run & 64) ? c.s16() : c.s8();
            ++i;
        }
    }
}

double interpolate(double x, double lo, double hi, double a, double b) {
    if (lo == hi) return a == b ? a : 0;
    return std::lerp(a, b, std::clamp((x - lo) / (hi - lo), 0., 1.));
}

// IUP operates on original coordinates, cyclically within each contour, never on phantoms.
void infer(const TTOutline& shape, std::vector<FontPoint>& d, size_t first, size_t end,
           std::span<const size_t> refs) {
    if (refs.empty()) return;
    size_t left = refs.back();
    auto next = [=](size_t i) { return i + 1 == end ? first : i + 1; };
    // Repeated references contribute cumulative deltas but only one IUP anchor.
    for (size_t j = 0; j < refs.size(); ++j) {
        size_t right = refs[j];
        if (j && right == left) continue;
        auto a = shape.points[left].position, b = shape.points[right].position;
        for (auto i = next(left); i != right; i = next(i)) {
            auto p = shape.points[i].position;
            d[i].x = interpolate(p.x, a.x, b.x, d[left].x, d[right].x);
            d[i].y = interpolate(p.y, a.y, b.y, d[left].y, d[right].y);
        }
        left = right;
    }
}

void inferContours(const TTOutline& shape, std::vector<FontPoint>& d, const Indices& refs) {
    size_t first = 0, at = 0;
    for (auto end : shape.ends) {
        size_t from = at;
        while (at < refs.size() && refs[at] < end) ++at;
        infer(shape, d, first, end, std::span(refs).subspan(from, at - from));
        first = end;
    }
}

bool fullTupleSupport(int coord, int peak, int start, int end) {
    if (!peak || coord == peak) return true;
    if (start > peak || peak > end) return true;
    return start < 0 && end > 0;
}

bool outsideTupleSupport(int coord, int start, int end) {
    return coord <= start || coord >= end;
}

double support(int coord, int peak, int start, int end) {
    if (fullTupleSupport(coord, peak, start, end)) return 1;
    if (outsideTupleSupport(coord, start, end)) return 0;
    int edge = coord < peak ? start : end;
    return double(coord - edge) / (peak - edge);
}

double tupleScalar(const TrueType& font, Cursor& header, uint16_t flags) {
    size_t len = font.axes.size() * 2;
    size_t index = flags & 0xfff;
    Bytes peak, start, end;
    if (flags & 0x8000) peak = header.take(len);
    else {
        if (index >= font.gvar.u16(6)) throw InvalidFont{};
        peak = font.gvar.tail(font.gvar.u32(8)).slice(index * len, len);
    }
    if (flags & 0x4000) {
        start = header.take(len);
        end = header.take(len);
    }
    double factor = 1;
    for (size_t i = 0; i < len; i += 2) {
        int p = peak.s16(i);
        int a = start.size() ? start.s16(i) : std::min(p, 0);
        int b = end.size() ? end.s16(i) : std::max(p, 0);
        factor *= support(font.axes[i / 2], p, a, b);
    }
    return factor;
}

Bytes variationData(const TrueType& font, size_t glyph) {
    auto t = font.gvar;
    if (t.u32(0) != 0x10000 || t.u16(4) != font.axes.size() || glyph >= t.u16(12)) return {};
    auto offset = [t](size_t i) -> size_t {
        return t.u16(14) & 1 ? t.u32(20 + i * 4) : 2u * t.u16(20 + i * 2);
    };
    auto a = offset(glyph), b = offset(glyph + 1);
    return t.tail(t.u32(16)).slice(a, b - a);
}

void accumulate(const TTOutline& shape, Cursor& data, const Indices& indices, double factor,
                std::vector<FontPoint>& sum, OutlineBudget& budget) {
    if (indices.size() > sum.size()) budget.consumeVariations(indices.size() - sum.size());
    std::vector<FontPoint> d(sum.size());
    unpack(data, indices, d, &FontPoint::x);
    unpack(data, indices, d, &FontPoint::y);
    if (!indices.empty()) inferContours(shape, d, indices);
    for (size_t i = 0; i < d.size(); ++i) {
        sum[i].x += factor * d[i].x;
        sum[i].y += factor * d[i].y;
    }
}

void accumulateVariationTuples(const TrueType& font, const TTOutline& shape, Bytes v, size_t count,
                               std::vector<FontPoint>& sum, OutlineBudget& budget) {
    Cursor header(v.slice(4, size_t(v.u16(2)) - 4)), data(v.tail(v.u16(2)));
    Indices shared;
    if (v.u16(0) & 0x8000) shared = pointNumbers(data, sum.size());
    for (size_t t = 0; t < count; ++t) {
        Cursor tuple(data.take(header.u16()));
        auto flags = header.u16();
        auto scalar = tupleScalar(font, header, flags);
        if (!scalar) continue;
        if (flags & 0x2000) accumulate(shape, tuple, pointNumbers(tuple, sum.size()), scalar, sum, budget);
        else accumulate(shape, tuple, shared, scalar, sum, budget);
    }
}

void TrueType::vary(TTOutline& shape, uint16_t glyph, unsigned depth, OutlineBudget& budget) const {
    if (axes.empty() || !gvar.size()) return;
    auto v = variationData(*this, glyph);
    if (!v.size()) return;
    size_t n = shape.points.size();
    std::vector<FontPoint> sum(n + 4);
    size_t count = v.u16(0) & 0xfff;
    budget.consumeVariations(count * (sum.size() + axes.size()));
    accumulateVariationTuples(*this, shape, v, count, sum, budget);
    // Component coordinates are relative to the parent. Only the outer glyph
    // uses its left phantom point as the horizontal origin.
    shape.origin_delta = depth ? 0 : sum[n].x;
    for (size_t i = 0; i < n; ++i) {
        shape.points[i].position.x += sum[i].x - shape.origin_delta;
        shape.points[i].position.y += sum[i].y;
    }
    shape.advance_delta = sum[n + 1].x - sum[n].x;
}

bool active(const FontFace& face, const FontInstanceKey& key) {
    return key.face_revision == face.revision() && key.axes.size() == face.axes().size() &&
           std::any_of(key.axes.begin(), key.axes.end(), [](auto x) { return x != 0; });
}

} // namespace

uint64_t FontFace::revision() const noexcept { return data_->revision; }
std::span<const FontAxis> FontFace::axes() const noexcept { return data_->axes; }

FontInstanceKey FontFace::instanceKey(std::span<const FontVariation> values, uint16_t palette) const {
    std::vector<int16_t> coords;
    for (auto& axis : axes()) coords.push_back(normalized(axis, values));
    return {revision(), remap(data_->tables[Avar], std::move(coords)), palette};
}

std::optional<GlyphOutline> FontFace::outline(uint16_t glyph, const FontInstanceKey& key) const {
    if (!active(*this, key)) return outline(glyph);
    try {
        OutlineBudget budget;
        TrueType tt{data_->tables[Glyf], data_->locations, data_->tables[Gvar], key.axes};
        return normalize(tt.read(glyph, 0, budget));
    } catch (const InvalidFont&) { return outline(glyph); }
}

GlyphMetrics FontFace::glyphMetrics(uint16_t glyph, const FontInstanceKey& key) const {
    auto result = glyphMetrics(glyph);
    if (!active(*this, key)) return result;
    try {
        OutlineBudget budget;
        TrueType tt{data_->tables[Glyf], data_->locations, data_->tables[Gvar], key.axes};
        auto shape = tt.read(glyph, 0, budget);
        double change = -shape.origin_delta;
        if (!shape.points.empty()) {
            auto left = std::ranges::min_element(shape.points, {}, [](auto& p) { return p.position.x; });
            change = left->position.x - tt.glyf.tail(tt.offsets[glyph]).s16(2);
        }
        result.left_bearing = int16_t(std::clamp(std::round(result.left_bearing + change), -32768., 32767.));
        result.advance = uint16_t(std::clamp(std::round(result.advance + shape.advance_delta), 0., 65535.));
    } catch (const InvalidFont&) {}
    return result;
}

std::span<const uint8_t> FontFace::layoutTable(uint32_t id) const {
    for (auto index : {Gsub, Gpos, Gdef}) {
        if (id != table_tags[index]) continue;
        auto t = data_->tables[index];
        if (t.size() < 10 || t.size() > max_gpos_table_size || t.u16(0) != 1) return {};
        return t.span();
    }
    return {};
}

uint16_t FontFace::markAttachmentClass(uint16_t glyph) const {
    try {
        Bytes t(layoutTable(tag("GDEF")));
        if (!t.size() || !t.u16(10)) return 0;
        return classDefValue(t.tail(t.u16(10)), glyph);
    } catch (const InvalidFont&) { return 0; }
}

bool FontFace::inMarkSet(uint16_t glyph, uint16_t set) const {
    try {
        Bytes t(layoutTable(tag("GDEF")));
        if (!t.size() || t.u16(2) < 2 || !t.u16(12)) return false;
        auto sets = t.tail(t.u16(12));
        if (sets.u16(0) != 1 || set >= sets.u16(2)) return false;
        return coverageIndex(sets.tail(sets.u32(4 + size_t(set) * 4)), glyph).has_value();
    } catch (const InvalidFont&) { return false; }
}

namespace {
std::optional<size_t> covered(Bytes t, size_t at, uint16_t glyph) {
    if (!t.u16(at)) return {};
    return coverageIndex(t.tail(t.u16(at)), glyph);
}

std::array<uint8_t, 4> paletteColor(Bytes p, size_t palette, uint16_t entry) {
    if (entry == 0xffff) return {};
    if (p.u16(0) > 1 || entry >= p.u16(2) || !p.u16(4)) throw InvalidFont{};
    if (palette >= p.u16(4)) palette = 0;
    size_t index = p.u16(12 + 2 * palette) + entry;
    if (index >= p.u16(6)) throw InvalidFont{};
    auto color = p.tail(p.u32(8)).slice(4 * index, 4);
    return {color.u8(2), color.u8(1), color.u8(0), color.u8(3)};
}

struct Strike {
    uint16_t ppem{};
    int x{}, y{};
    Bytes png;
    bool bottom{};
    bool closer(uint16_t size, double target) const {
        return size && (!ppem || std::abs(size - target) < std::abs(ppem - target));
    }
};

Strike sbixGlyph(Bytes t, uint16_t glyph, size_t count) {
    for (int depth = 0; depth < 8; ++depth) {
        if (glyph >= count) return {};
        size_t pos = 4 + 4 * size_t(glyph);
        size_t start = t.u32(pos), end = t.u32(pos + 4);
        if (start == end) break;
        auto g = t.slice(start, end - start);
        if (g.u32(4) == tag("png ")) return {t.u16(0), g.s16(0), g.s16(2), g.tail(8), true};
        if (g.u32(4) != tag("dupe")) break;
        glyph = g.u16(8);
    }
    return {};
}

Indices strikeOffsets(Bytes t) {
    size_t count = t.u32(4);
    Indices offsets;
    for (size_t i = 0; i < count; ++i) {
        size_t start = t.u32(8 + 4 * i);
        if (start >= 8 + 4 * count && start < t.size()) offsets.push_back(start);
    }
    // Bound each strike by its physical neighbor, independent of ppem order.
    std::ranges::sort(offsets);
    offsets.erase(std::unique(offsets.begin(), offsets.end()), offsets.end());
    offsets.push_back(t.size());
    return offsets;
}

void findSbix(Bytes t, uint16_t glyph, size_t count, double size, Strike& best) {
    if (!t.size() || t.u16(0) != 1 || t.u32(4) > 4096) return;
    auto offsets = strikeOffsets(t);
    for (size_t i = 1; i < offsets.size(); ++i) {
        try {
            auto strike = t.slice(offsets[i - 1], offsets[i] - offsets[i - 1]);
            if (!best.closer(strike.u16(0), size)) continue;
            auto candidate = sbixGlyph(strike, glyph, count);
            if (candidate.png.size()) best = candidate;
        } catch (const InvalidFont&) {}
    }
}

Bytes bitmapRange(Bytes data, size_t start, size_t end) {
    if (start >= end) return {};
    return data.slice(start, end - start);
}

Bytes sparseBitmap(Bytes sub, Bytes data, uint16_t glyph, bool fixed) {
    size_t offset = fixed ? 20 : 8;
    size_t stride = fixed ? 2 : 4;
    size_t n = sub.u32(offset);
    if (n > 65536) throw InvalidFont{};
    auto list = sub.tail(offset + 4);
    auto index = lowerIndex(n, glyph, [&](size_t i) { return list.u16(i * stride); });
    if (index == n || list.u16(index * stride) != glyph) return {};
    if (!fixed) return bitmapRange(data, list.u16(index * 4 + 2), list.u16(index * 4 + 6));
    size_t bytes = sub.u32(8);
    if (!bytes || index >= data.size() / bytes) return {};
    return data.slice(index * bytes, bytes);
}

Bytes bitmapRecord(Bytes sub, Bytes data, uint16_t glyph, size_t index) {
    auto type = sub.u16(0);
    if (type == 1) return bitmapRange(data, sub.u32(8 + 4 * index), sub.u32(12 + 4 * index));
    if (type == 3) return bitmapRange(data, sub.u16(8 + 2 * index), sub.u16(10 + 2 * index));
    if (type == 4 || type == 5) return sparseBitmap(sub, data, glyph, type == 5);
    if (type != 2) return {};
    size_t bytes = sub.u32(8);
    if (!bytes || index >= data.size() / bytes) return {};
    return data.slice(index * bytes, bytes);
}

Strike pngRecord(Bytes sub, Bytes record, uint16_t ppem) {
    auto format = sub.u16(2);
    auto metrics = format == 19 ? sub.slice(12, 8) : record;
    size_t header = format == 19 ? 0 : (format == 17 ? 5 : 8);
    return {ppem, std::bit_cast<int8_t>(metrics.u8(2)), std::bit_cast<int8_t>(metrics.u8(3)),
            record.slice(header + 4, record.u32(header)), false};
}

std::optional<size_t> cbdtGlyphIndex(Bytes strike, uint16_t glyph, size_t count) {
    if (count > 65536) return {};
    size_t i = lowerIndex(count, glyph, [&](size_t j) { return strike.u16(8 * j + 2); });
    if (i == count || glyph < strike.u16(8 * i)) return {};
    return i;
}

bool supportedCbdtFormat(Bytes sub) {
    const auto format = sub.u16(2);
    if (format < 17 || format > 19) return false;
    return format != 19 || sub.u16(0) == 2 || sub.u16(0) == 5;
}

Strike cbdtGlyph(Bytes strike, Bytes data, uint16_t glyph, uint16_t ppem, size_t count) {
    const auto i = cbdtGlyphIndex(strike, glyph, count);
    if (!i) return {};
    auto sub = strike.tail(strike.u32(8 * *i + 4));
    if (!supportedCbdtFormat(sub)) return {};
    auto record = bitmapRecord(sub, data.tail(sub.u32(4)), glyph, glyph - strike.u16(8 * *i));
    if (!record.size()) return {};
    return pngRecord(sub, record, ppem);
}

bool validCbdtTables(Bytes index, Bytes data) {
    if (!index.size() || index.u16(0) != 3) return false;
    return data.u16(0) == 3 && index.u32(4) <= 4096;
}

void findCbdtRecord(Bytes t, Bytes data, Bytes rec, uint16_t glyph, double size, Strike& best) {
    if (!best.closer(rec.u8(45), size) || glyph < rec.u16(40) || glyph > rec.u16(42)) return;
    auto index = t.slice(rec.u32(0), rec.u32(4));
    auto candidate = cbdtGlyph(index, data, glyph, rec.u8(45), rec.u32(8));
    if (candidate.png.size()) best = candidate;
}

void findCbdt(Bytes t, Bytes data, uint16_t glyph, double size, Strike& best) {
    if (!validCbdtTables(t, data)) return;
    for (size_t i = 0; i < t.u32(4); ++i) {
        try {
            findCbdtRecord(t, data, t.slice(8 + 48 * i, 48), glyph, size, best);
        } catch (const InvalidFont&) {}
    }
}
} // namespace

namespace {
struct PremulSample {
    double r{}, g{}, b{}, a{};
};

PremulSample premulAt(const Image& image, int x, int y) {
    x = std::clamp(x, 0, int(image.width) - 1);
    y = std::clamp(y, 0, int(image.height) - 1);
    const size_t at = (size_t(y) * image.width + size_t(x)) * 4;
    const double alpha = image.pixels[at + 3] / 255.0;
    return {image.pixels[at] * alpha, image.pixels[at + 1] * alpha,
            image.pixels[at + 2] * alpha, alpha};
}

PremulSample mixSamples(PremulSample a, PremulSample b, double t) {
    return {std::lerp(a.r, b.r, t), std::lerp(a.g, b.g, t),
            std::lerp(a.b, b.b, t), std::lerp(a.a, b.a, t)};
}

PremulSample bilinearSample(const Image& image, double x, double y) {
    x = std::clamp(x, 0.0, double(image.width) - 1);
    y = std::clamp(y, 0.0, double(image.height) - 1);
    const int x0 = int(std::floor(x));
    const int y0 = int(std::floor(y));
    const int x1 = std::min(x0 + 1, int(image.width) - 1);
    const int y1 = std::min(y0 + 1, int(image.height) - 1);
    const auto top = mixSamples(premulAt(image, x0, y0), premulAt(image, x1, y0), x - x0);
    const auto bottom = mixSamples(premulAt(image, x0, y1), premulAt(image, x1, y1), x - x0);
    return mixSamples(top, bottom, y - y0);
}

uint8_t sampleByte(double value) {
    return static_cast<uint8_t>(std::clamp(std::lround(value), 0l, 255l));
}

void writeSample(std::vector<uint8_t>& pixels, size_t at, PremulSample sample) {
    const double alpha = std::clamp(sample.a, 0.0, 1.0);
    const double divisor = std::max(alpha, 1e-9);
    pixels[at] = sampleByte(sample.r / divisor);
    pixels[at + 1] = sampleByte(sample.g / divisor);
    pixels[at + 2] = sampleByte(sample.b / divisor);
    pixels[at + 3] = sampleByte(alpha * 255.0);
}

Image resampleImage(const Image& source, unsigned width, unsigned height) {
    Image result{width, height, std::vector<uint8_t>(size_t(width) * height * 4)};
    for (unsigned y = 0; y < height; ++y) {
        const double sy = (double(y) + 0.5) * source.height / height - 0.5;
        for (unsigned x = 0; x < width; ++x) {
            const double sx = (double(x) + 0.5) * source.width / width - 0.5;
            writeSample(result.pixels, (size_t(y) * width + x) * 4, bilinearSample(source, sx, sy));
        }
    }
    return result;
}

std::optional<BitmapStrike> scaleStrike(BitmapStrike strike, double target) {
    if (!strike.ppem || !std::isfinite(target) || target <= 0) return strike;
    const double factor = target / strike.ppem;
    const auto width = unsigned(std::max(1, int(std::lround(strike.image.width * factor))));
    const auto height = unsigned(std::max(1, int(std::lround(strike.image.height * factor))));
    if (width > 4096 || height > 4096) return {};
    strike.ppem = static_cast<uint16_t>(std::clamp(std::lround(target), 1l, 65535l));
    strike.bearing_x = int(std::lround(strike.bearing_x * factor));
    strike.bearing_y = int(std::lround(strike.bearing_y * factor));
    if (width != strike.image.width || height != strike.image.height) {
        strike.image = resampleImage(strike.image, width, height);
    }
    return strike;
}

std::optional<BitmapStrike> decodeBitmapStrike(Strike best, double target) {
    if (!best.png.has(0, 24) || best.png.u32(16) > 4096 || best.png.u32(20) > 4096) return {};
    auto image = decodePng(best.png.span());
    if (!image) return {};
    if (best.bottom) best.y += int(image->height);
    return scaleStrike(BitmapStrike{best.ppem, best.x, best.y, std::move(*image)}, target);
}
} // namespace

std::optional<BitmapStrike> FontFace::bitmapStrike(uint16_t glyph, double size) const {
    if (glyph >= metrics().glyph_count || !(size > 0)) return {};
    Strike best;
    auto& t = data_->tables;
    try { findSbix(t[Sbix], glyph, metrics().glyph_count, size, best); }
    catch (const InvalidFont&) {}
    try { findCbdt(t[Cblc], t[Cbdt], glyph, size, best); }
    catch (const InvalidFont&) {}
    return decodeBitmapStrike(best, size);
}

bool FontFace::hasColorGlyph(uint16_t glyph) const {
    if (glyph >= metrics().glyph_count) return false;
    if (!colorLayers(glyph).empty()) return true;
    Strike best;
    auto& t = data_->tables;
    try { findSbix(t[Sbix], glyph, metrics().glyph_count, 1, best); }
    catch (const InvalidFont&) {}
    try { findCbdt(t[Cblc], t[Cbdt], glyph, 1, best); }
    catch (const InvalidFont&) {}
    return best.png.size() != 0;
}

std::vector<ColorLayer> FontFace::colorLayers(uint16_t glyph, uint16_t palette) const {
    try {
        auto t = data_->tables[Colr];
        if (!t.size() || t.u16(0) > 1 || glyph >= metrics().glyph_count) return {};
        size_t count = t.u16(2);
        auto bases = t.slice(t.u32(4), 6 * count);
        auto i = lowerIndex(count, glyph, [&](size_t j) { return bases.u16(6 * j); });
        if (i == count || bases.u16(6 * i) != glyph) return {};
        auto layers = t.slice(t.u32(8), 4u * t.u16(12));
        Cursor records(layers.slice(4u * bases.u16(6 * i + 2), 4u * bases.u16(6 * i + 4)));
        std::vector<ColorLayer> result;
        while (!records.done()) {
            auto id = records.u16(), entry = records.u16();
            if (id >= metrics().glyph_count) return {};
            result.push_back({id, entry, paletteColor(data_->tables[Cpal], palette, entry)});
        }
        return result;
    } catch (const InvalidFont&) { return {}; }
}

namespace {
int32_t caretCoordinate(Bytes caret, const TrueType& tt, uint16_t glyph, std::optional<TTOutline>& raw) {
    if (caret.u16(0) == 1 || caret.u16(0) == 3) return caret.s16(2);
    if (caret.u16(0) != 2) throw InvalidFont{};
    OutlineBudget budget;
    if (!raw) raw = tt.read(glyph, 0, budget);
    auto pt = caret.u16(2);
    if (pt >= raw->points.size()) throw InvalidFont{};
    return int32_t(std::clamp(raw->points[pt].position.x, -2147483648., 2147483647.));
}
} // namespace

std::vector<int32_t> FontFace::ligatureCarets(uint16_t glyph) const {
    try {
        Bytes gdef(layoutTable(tag("GDEF")));
        if (!gdef.size() || !gdef.u16(8)) return {};
        auto list = gdef.tail(gdef.u16(8));
        auto i = covered(list, 0, glyph);
        if (!i || *i >= list.u16(2)) return {};
        auto lig = list.tail(list.u16(4 + 2 * *i));
        std::vector<int32_t> result;
        std::optional<TTOutline> raw;
        for (size_t k = 0; k < lig.u16(0); ++k) {
            auto caret = lig.tail(lig.u16(2 + 2 * k));
            result.push_back(caretCoordinate(caret, {data_->tables[Glyf], data_->locations}, glyph, raw));
        }
        return result;
    } catch (const InvalidFont&) { return {}; }
}

} // namespace nuski::gfx
