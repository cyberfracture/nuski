#include <nuski/gfx/font.h>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <limits>
#include <utility>

namespace nuski::gfx {
using namespace font_detail;

namespace {

constexpr size_t max_font_size = 256 * 1024 * 1024;
constexpr size_t max_points = 65536;
constexpr size_t max_contours = 4096;

constexpr uint32_t tag(const char (&name)[5]) {
    return (uint32_t(name[0]) << 24) | (uint32_t(name[1]) << 16) |
           (uint32_t(name[2]) << 8) | uint32_t(name[3]);
}

enum Table { Head, Maxp, Hhea, Hmtx, Cmap, Loca, Glyf, Name, Os2, Kern, Gpos, Cff, TableCount };
constexpr std::array table_tags{
    tag("head"), tag("maxp"), tag("hhea"), tag("hmtx"), tag("cmap"), tag("loca"),
    tag("glyf"), tag("name"), tag("OS/2"), tag("kern"), tag("GPOS"), tag("CFF ")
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

std::array<Bytes, 2> readCmaps(Bytes cmap) {
    std::array<Bytes, 2> result{};
    cmap.slice(4, size_t(cmap.u16(2)) * 8);
    for (size_t i = 0; i < cmap.u16(2); ++i) {
        auto sub = unicodeSubtable(cmap, 4 + i * 8);
        if (sub.size() == 0) continue;
        if (sub.u16(0) == 4) result[0] = sub.slice(0, sub.u16(2));
        if (sub.u16(0) == 12) result[1] = sub.slice(0, sub.u32(4));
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

void readNames(Bytes table, FontNames& names) {
    if (!table.size()) return;
    auto records = table.slice(6, size_t(table.u16(2)) * 12);
    auto strings = table.tail(table.u16(4));
    std::array<int, 2> grades{};
    std::array slots{&names.family, &names.subfamily};
    for (size_t at = 0; at < records.size(); at += 12) {
        auto record = records.slice(at, 12);
        auto id = record.u16(6);
        if (id < 1 || id > 2) continue;
        auto priority = namePriority(record);
        if (priority <= grades[id - 1]) continue;
        auto name = decodeName(strings.slice(record.u16(10), record.u16(8)), priority > 1);
        if (name.empty()) continue;
        *slots[id - 1] = std::move(name);
        grades[id - 1] = priority;
    }
}

void readOs2(Bytes table, FontNames& names) {
    if (!table.has(0, 64)) return;
    names.weight = table.u16(4);
    names.italic = (table.u16(62) & 1) != 0;
    for (size_t i = 0; i < names.unicode_ranges.size(); ++i) {
        names.unicode_ranges[i] = table.u32(42 + 4 * i);
    }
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

int32_t kernValue(Bytes sub, uint32_t key) {
    size_t count = sub.u16(6);
    auto pairs = sub.slice(14, count * 6);
    size_t i = lowerIndex(count, key, [&](size_t n) { return pairs.u32(n * 6); });
    if (i == count || pairs.u32(i * 6) != key) return 0;
    return pairs.s16(i * 6 + 4);
}

int32_t legacyKern(Bytes table, uint32_t key) {
    if (!table.size() || table.u16(0) != 0) return 0;
    size_t at = 4;
    int32_t value = 0;
    for (size_t i = 0; i < table.u16(2); ++i) {
        auto sub = table.slice(at, table.u16(at + 2));
        at += sub.size();
        auto coverage = sub.u16(4);
        if ((coverage & 0xff07) != 1) continue;
        auto adjustment = kernValue(sub, key);
        value = (coverage & 8) ? adjustment : value + adjustment;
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

uint16_t glyphClass(Bytes classes, uint16_t glyph) {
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
    size_t row = glyphClass(sub.tail(sub.u16(8)), left);
    size_t col = glyphClass(sub.tail(sub.u16(10)), right);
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
    auto type = lookup.u16(0);
    if (type != 2 && type != 9) return std::nullopt;
    for (size_t i = 0; i < lookup.u16(4); ++i) {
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

void selectKernFeatures(Bytes features, std::vector<bool>& selected) {
    std::vector<bool> seen(std::min(features.size(), size_t(65536)));
    size_t budget = 1024 * 1024;
    for (size_t i = 0; i < features.u16(0); ++i) {
        auto record = features.slice(2 + i * 6, 6);
        if (record.u32(0) != tag("kern")) continue;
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

std::vector<Bytes> pairLookups(Bytes table) {
    if (!table.size() || table.u16(0) != 1) return {};
    auto features = table.tail(table.u16(6));
    auto lookups = table.tail(table.u16(8));
    std::vector<bool> selected(lookups.u16(0));
    selectKernFeatures(features, selected);
    std::vector<Bytes> result;
    for (size_t i = 0; i < selected.size(); ++i) {
        if (selected[i]) result.push_back(lookups.tail(lookups.u16(2 + i * 2)));
    }
    return result;
}

struct TTPoint {
    FontPoint position;
    bool on_curve{};
};

struct TTOutline {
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
    size_t points{max_points}, contours{max_contours}, components{1024};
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
    if (c.flags & xy_scale) { c.xx = scale(); c.yy = scale(); }
    if (c.flags & full_matrix) { c.xx = scale(); c.xy = scale(); c.yx = scale(); c.yy = scale(); }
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

void appendComponent(TTOutline& parent, const TTOutline& child, const Component& c) {
    auto offset = componentOffset(parent, child, c);
    for (auto end : child.ends) parent.ends.push_back(parent.points.size() + end);
    for (auto point : child.points) {
        auto p = c.transform(point.position);
        parent.points.push_back({{p.x + offset.x, p.y + offset.y}, point.on_curve});
    }
}

struct TrueType {
    Bytes glyf;
    std::span<const uint32_t> offsets;
    TTOutline read(uint16_t glyph, unsigned depth, OutlineBudget& budget) const;
    TTOutline composite(Cursor& cursor, unsigned depth, OutlineBudget& budget) const;
};

TTOutline TrueType::read(uint16_t glyph, unsigned depth, OutlineBudget& budget) const {
    if (depth >= 8 || size_t(glyph) + 1 >= offsets.size()) throw InvalidFont{};
    auto start = offsets[glyph];
    auto end = offsets[glyph + 1];
    if (start == end) return {};
    Cursor cursor(glyf.slice(start, end - start));
    int contour_count = cursor.s16();
    cursor.take(8);
    if (contour_count >= 0) return readSimple(cursor, size_t(contour_count), budget);
    if (contour_count != -1) throw InvalidFont{};
    return composite(cursor, depth, budget);
}

TTOutline TrueType::composite(Cursor& cursor, unsigned depth, OutlineBudget& budget) const {
    TTOutline parent;
    uint16_t flags;
    bool has_instructions = false;
    do {
        if (!budget.components) throw InvalidFont{};
        --budget.components;
        auto c = readComponent(cursor);
        flags = c.flags;
        has_instructions |= (flags & instructions) != 0;
        appendComponent(parent, read(c.glyph, depth + 1, budget), c);
    } while (flags & more_components);
    if (has_instructions) cursor.take(cursor.u16());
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
    std::vector<uint8_t> bytes;
    Tables tables{};
    FontMetrics metrics;
    FontNames names;
    std::array<Bytes, 2> cmaps{};
    std::vector<uint32_t> locations;
    std::vector<Bytes> lookups;
    CffFont cff;
};

FontFace::FontFace(std::shared_ptr<const Data> data) : data_(std::move(data)) {}

std::optional<FontFace> FontFace::parse(std::vector<uint8_t> bytes, uint32_t index) {
    try {
        auto data = std::make_shared<Data>();
        data->bytes = std::move(bytes);
        data->tables = readTables(Bytes(data->bytes), index);
        const auto& tables = data->tables;
        data->metrics = readMetrics(tables);
        data->cmaps = readCmaps(tables[Cmap]);
        readNames(tables[Name], data->names);
        data->names.italic = (tables[Head].u16(44) & 2) != 0;
        readOs2(tables[Os2], data->names);
        data->lookups = pairLookups(tables[Gpos]);
        if (tables[Cff].size()) {
            data->cff = parseCff(tables[Cff], data->metrics.glyph_count, data->metrics.units_per_em);
        } else {
            data->locations = readLocations(tables, data->metrics.glyph_count);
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
const FontNames& FontFace::names() const noexcept { return data_->names; }

uint16_t FontFace::glyphId(char32_t codepoint) const {
    if (codepoint > 0x10ffff || (codepoint >= 0xd800 && codepoint <= 0xdfff)) return 0;
    try {
        auto glyph = map12(data_->cmaps[1], codepoint);
        if (!glyph) glyph = map4(data_->cmaps[0], codepoint);
        return glyph < metrics().glyph_count ? static_cast<uint16_t>(glyph) : 0;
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

PairAdjustment FontFace::pairAdjustment(uint16_t left, uint16_t right) const {
    if (left >= metrics().glyph_count || right >= metrics().glyph_count) return {};
    try {
        PairAdjustment result;
        bool matched = false;
        for (auto lookup : data_->lookups) {
            if (auto pair = lookupPair(lookup, left, right)) {
                addPair(result, *pair);
                matched = true;
            }
        }
        if (!matched) result.first_advance = legacyKern(data_->tables[Kern], (uint32_t(left) << 16) | right);
        return result;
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

} // namespace nuski::gfx
