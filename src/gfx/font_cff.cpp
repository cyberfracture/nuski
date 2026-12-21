// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/gfx/font.h>
#include "../core/float_chars.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <functional>
#include <iterator>
#include <string_view>
#include <utility>

namespace nuski::gfx::font_detail {
namespace {

using Index = std::vector<Bytes>;
using Matrix = std::array<double, 6>;
constexpr Matrix identity{1, 0, 0, 1, 0, 0};

uint32_t offset(Cursor& cursor, unsigned width) {
    uint32_t value = 0;
    for (unsigned i = 0; i < width; ++i) value = (value << 8) | cursor.u8();
    return value;
}

Index readIndex(Cursor& cursor) {
    auto count = cursor.u16();
    if (!count) return {};
    auto width = cursor.u8();
    if (width < 1 || width > 4) throw InvalidFont{};
    auto entries = cursor.take((size_t(count) + 1) * width);
    Cursor offsets(entries);
    if (offset(offsets, width) != 1) throw InvalidFont{};
    Cursor last(entries.tail(size_t(count) * width));
    auto length = offset(last, width);
    if (!length) throw InvalidFont{};
    auto data = cursor.take(length - 1);
    Index result;
    result.reserve(count);
    size_t previous = 1;
    for (size_t i = 0; i < count; ++i) {
        auto next = offset(offsets, width);
        if (next < previous) throw InvalidFont{};
        result.push_back(data.slice(previous - 1, next - previous));
        previous = next;
    }
    return result;
}

double verifyNumber(double value) {
    if (!std::isfinite(value) || std::abs(value) > 0x1p40) throw InvalidFont{};
    return value;
}

double compactNumber(Cursor& source, uint8_t byte) {
    if (byte <= 246) return int(byte) - 139;
    int value = (int(byte) - 247) * 256;
    if (byte <= 250) return value + source.u8() + 108;
    return -(value - 1024 + source.u8() + 108);
}

void realDigit(std::string& out, unsigned digit) {
    constexpr std::array<std::string_view, 15> digits{
        "0", "1", "2", "3", "4", "5", "6", "7", "8", "9", ".", "E", "E-", "", "-"
    };
    if (digit == 13 || out.size() > 64) throw InvalidFont{};
    out += digits[digit];
}

double dictReal(Cursor& cursor) {
    std::string value;
    for (;;) {
        auto byte = cursor.u8();
        if ((byte >> 4) == 15) break;
        realDigit(value, byte >> 4);
        if ((byte & 15) == 15) break;
        realDigit(value, byte & 15);
    }
    double result{};
    auto end = value.data() + value.size();
    auto parsed = core::detail::fromCharsFloat(value.data(), end, result);
    if (parsed.ec != std::errc{} || parsed.ptr != end) throw InvalidFont{};
    return verifyNumber(result);
}

double dictNumber(Cursor& cursor, uint8_t byte) {
    if (byte == 28) return cursor.s16();
    if (byte == 29) return cursor.s32();
    if (byte == 30) return dictReal(cursor);
    if (byte >= 32 && byte < 255) return compactNumber(cursor, byte);
    throw InvalidFont{};
}

size_t indexNumber(double value) {
    if (value < 0 || value > 0x7fffffff || std::trunc(value) != value) throw InvalidFont{};
    return static_cast<size_t>(value);
}

struct Dict {
    size_t charstrings{}, charset{}, private_size{}, private_offset{}, subrs{}, fd_array{}, fd_select{};
    std::optional<Matrix> matrix;
};

struct DictOperator {
    unsigned code;
    size_t Dict::*field;
};

void dictField(Dict& dict, unsigned op, std::span<const double> values) {
    constexpr std::array fields{
        DictOperator{15, &Dict::charset}, DictOperator{17, &Dict::charstrings},
        DictOperator{19, &Dict::subrs}, DictOperator{0x124, &Dict::fd_array},
        DictOperator{0x125, &Dict::fd_select}
    };
    for (auto field : fields) {
        if (op == field.code && values.size() == 1) dict.*field.field = indexNumber(values[0]);
    }
    if (op == 18 && values.size() == 2) {
        dict.private_size = indexNumber(values[0]);
        dict.private_offset = indexNumber(values[1]);
    }
    if (op == 0x107 && values.size() == 6) {
        dict.matrix.emplace();
        std::copy(values.begin(), values.end(), dict.matrix->begin());
    }
}

Dict readDict(Bytes bytes) {
    Dict dict;
    Cursor cursor(bytes);
    std::array<double, 48> values{};
    size_t count = 0;
    while (!cursor.done()) {
        auto byte = cursor.u8();
        if (byte <= 21) {
            unsigned op = byte == 12 ? 0x100 + cursor.u8() : byte;
            dictField(dict, op, std::span(values).first(count));
            count = 0;
        } else {
            if (count == values.size()) throw InvalidFont{};
            values[count++] = dictNumber(cursor, byte);
        }
    }
    return dict;
}

Index localSubrs(Bytes bytes, const Dict& dict) {
    if (!dict.private_size) return {};
    auto priv = readDict(bytes.slice(dict.private_offset, dict.private_size));
    if (!priv.subrs) return {};
    Cursor source(bytes.tail(dict.private_offset).tail(priv.subrs));
    return readIndex(source);
}

void readFdRanges(Cursor& cursor, std::span<uint8_t> selection) {
    auto range_count = cursor.u16();
    size_t first = cursor.u16();
    if (first || !range_count) throw InvalidFont{};
    for (size_t i = 0; i < range_count; ++i) {
        auto fd = cursor.u8();
        size_t end = cursor.u16();
        if (end <= first || end > selection.size()) throw InvalidFont{};
        std::fill(selection.begin() + first, selection.begin() + end, fd);
        first = end;
    }
    if (first != selection.size()) throw InvalidFont{};
}

void readFontDicts(CffFont& font, Bytes bytes, const Dict& top) {
    if (!top.fd_array) {
        font.local_subrs.push_back(localSubrs(bytes, top));
        font.fd_matrices.push_back(identity);
        return;
    }
    Cursor array(bytes.tail(top.fd_array));
    auto dicts = readIndex(array);
    if (dicts.empty() || dicts.size() > 256) throw InvalidFont{};
    for (auto item : dicts) {
        auto dict = readDict(item);
        font.local_subrs.push_back(localSubrs(bytes, dict));
        font.fd_matrices.push_back(dict.matrix.value_or(identity));
    }
    font.fd_select.resize(font.charstrings.size());
    Cursor select(bytes.tail(top.fd_select));
    auto format = select.u8();
    if (format == 0) {
        auto data = select.take(font.fd_select.size()).span();
        std::copy(data.begin(), data.end(), font.fd_select.begin());
    } else if (format == 3) {
        readFdRanges(select, font.fd_select);
    } else {
        throw InvalidFont{};
    }
    if (*std::max_element(font.fd_select.begin(), font.fd_select.end()) >= font.local_subrs.size())
        throw InvalidFont{};
}
constexpr std::array<uint16_t, 166> expert_charset{
    0, 1, 229, 230, 231, 232, 233, 234, 235, 236, 237, 238, 13, 14, 15, 99,
    239, 240, 241, 242, 243, 244, 245, 246, 247, 248, 27, 28, 249, 250, 251, 252,
    253, 254, 255, 256, 257, 258, 259, 260, 261, 262, 263, 264, 265, 266, 109, 110,
    267, 268, 269, 270, 271, 272, 273, 274, 275, 276, 277, 278, 279, 280, 281, 282,
    283, 284, 285, 286, 287, 288, 289, 290, 291, 292, 293, 294, 295, 296, 297, 298,
    299, 300, 301, 302, 303, 304, 305, 306, 307, 308, 309, 310, 311, 312, 313, 314,
    315, 316, 317, 318, 158, 155, 163, 319, 320, 321, 322, 323, 324, 325, 326, 150,
    164, 169, 327, 328, 329, 330, 331, 332, 333, 334, 335, 336, 337, 338, 339, 340,
    341, 342, 343, 344, 345, 346, 347, 348, 349, 350, 351, 352, 353, 354, 355, 356,
    357, 358, 359, 360, 361, 362, 363, 364, 365, 366, 367, 368, 369, 370, 371, 372,
    373, 374, 375, 376, 377, 378,
};

constexpr std::array<uint16_t, 87> expert_subset{
    0, 1, 231, 232, 235, 236, 237, 238, 13, 14, 15, 99, 239, 240, 241, 242,
    243, 244, 245, 246, 247, 248, 27, 28, 249, 250, 251, 253, 254, 255, 256, 257,
    258, 259, 260, 261, 262, 263, 264, 265, 266, 109, 110, 267, 268, 269, 270, 272,
    300, 301, 302, 305, 314, 315, 158, 155, 163, 320, 321, 322, 323, 324, 325, 326,
    150, 164, 169, 327, 328, 329, 330, 331, 332, 333, 334, 335, 336, 337, 338, 339,
    340, 341, 342, 343, 344, 345, 346,
};

constexpr std::array<uint16_t, 256> standard_encoding{
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16,
    17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32,
    33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 47, 48,
    49, 50, 51, 52, 53, 54, 55, 56, 57, 58, 59, 60, 61, 62, 63, 64,
    65, 66, 67, 68, 69, 70, 71, 72, 73, 74, 75, 76, 77, 78, 79, 80,
    81, 82, 83, 84, 85, 86, 87, 88, 89, 90, 91, 92, 93, 94, 95, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 96, 97, 98, 99, 100, 101, 102, 103, 104, 105, 106, 107, 108, 109, 110,
    0, 111, 112, 113, 114, 0, 115, 116, 117, 118, 119, 120, 121, 122, 0, 123,
    0, 124, 125, 126, 127, 128, 129, 130, 131, 0, 132, 133, 0, 134, 135, 136,
    137, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 138, 0, 139, 0, 0, 0, 0, 140, 141, 142, 143, 0, 0, 0, 0,
    0, 144, 0, 0, 0, 145, 0, 0, 146, 147, 148, 149, 0, 0, 0, 0,
};

std::vector<uint16_t> predefinedCharset(size_t type, size_t count) {
    if (type == 0) {
        if (count > 229) throw InvalidFont{};
        std::vector<uint16_t> result(count);
        for (size_t i = 0; i < count; ++i) result[i] = static_cast<uint16_t>(i);
        return result;
    }
    std::span<const uint16_t> values = type == 1 ? std::span<const uint16_t>(expert_charset)
                                                : std::span<const uint16_t>(expert_subset);
    if (count > values.size()) throw InvalidFont{};
    return {values.begin(), values.begin() + count};
}

std::vector<uint16_t> readCharset(Bytes bytes, size_t at, size_t count) {
    if (at <= 2) return predefinedCharset(at, count);
    Cursor cursor(bytes.tail(at));
    uint8_t format = cursor.u8();
    if (format > 2) throw InvalidFont{};
    std::vector<uint16_t> result{0};
    while (result.size() < count) {
        auto first = cursor.u16();
        unsigned more = 0;
        if (format == 1) more = cursor.u8();
        if (format == 2) more = cursor.u16();
        if (more >= count - result.size() || unsigned(first) + more > 0xffff) throw InvalidFont{};
        for (unsigned i = 0; i <= more; ++i) result.push_back(uint16_t(first + i));
    }
    return result;
}

FontPoint apply(const Matrix& matrix, FontPoint p) {
    return {matrix[0] * p.x + matrix[2] * p.y + matrix[4],
            matrix[1] * p.x + matrix[3] * p.y + matrix[5]};
}

struct Absolute { double operator()(double x) const { return std::abs(x); } };
struct Root { double operator()(double x) const { return std::sqrt(x); } };

struct Charstring {
    using OpHandler = void (Charstring::*)(Cursor&, unsigned);
    using Operand = std::span<const double>;

    const CffFont& font;
    unsigned fd{};
    size_t& work;
    GlyphOutline outline;
    FontPoint p{};
    std::array<double, 48> stack{};
    std::array<double, 32> storage{};
    size_t size{}, stems{};
    bool has_width{}, ended{};
    std::optional<std::array<double, 4>> accent;
    uint32_t random_seed{1};

    Charstring(const CffFont& data, unsigned font_dict, size_t& budget)
        : font(data), fd(font_dict), work(budget) {}

    void run(Bytes bytes, unsigned depth);
    uint8_t nextByte(Cursor& cursor);
    void push(double value);
    double pop();
    Operand operands() const { return std::span(stack).first(size); }
    Operand widthArgs(size_t required);
    FontPoint shift(double dx, double dy);
    void move(double dx, double dy);
    void line(double dx, double dy);
    void curve(Operand args);

    void hint(Cursor&, unsigned);
    void mask(Cursor&, unsigned);
    void vmoveto(Cursor&, unsigned);
    void rmoveto(Cursor&, unsigned);
    void hmoveto(Cursor&, unsigned);
    void rlineto(Cursor&, unsigned);
    void rrcurveto(Cursor&, unsigned);
    void rcurveline(Cursor&, unsigned);
    void rlinecurve(Cursor&, unsigned);
    void endchar(Cursor&, unsigned);
    void hflex(Cursor&, unsigned);
    void flex(Cursor&, unsigned);
    void hflex1(Cursor&, unsigned);
    void flex1(Cursor&, unsigned);
    void put(Cursor&, unsigned);
    void get(Cursor&, unsigned);
    void random(Cursor&, unsigned);
    void drop(Cursor&, unsigned) { pop(); }
    void dotsection(Cursor&, unsigned) {}
    void dup(Cursor&, unsigned);
    void exch(Cursor&, unsigned);
    void index(Cursor&, unsigned);
    void roll(Cursor&, unsigned);
    void ifelse(Cursor&, unsigned);

    template<bool Horizontal> void alternateLines(Cursor&, unsigned);
    template<bool Horizontal> void axisCurves(Cursor&, unsigned);
    template<bool Horizontal> void alternateCurves(Cursor&, unsigned);
    template<bool Global> void call(Cursor&, unsigned);
    template<class Op> void binary(Cursor&, unsigned);
    template<class Op> void unary(Cursor&, unsigned);

    static constexpr std::array<OpHandler, 32> ops{
        nullptr, &Charstring::hint, nullptr, &Charstring::hint,
        &Charstring::vmoveto, &Charstring::rlineto, &Charstring::alternateLines<true>, &Charstring::alternateLines<false>,
        &Charstring::rrcurveto, nullptr, &Charstring::call<false>, nullptr,
        nullptr, nullptr, &Charstring::endchar, nullptr,
        nullptr, nullptr, &Charstring::hint, &Charstring::mask,
        &Charstring::mask, &Charstring::rmoveto, &Charstring::hmoveto, &Charstring::hint,
        &Charstring::rcurveline, &Charstring::rlinecurve, &Charstring::axisCurves<false>, &Charstring::axisCurves<true>,
        nullptr, &Charstring::call<true>, &Charstring::alternateCurves<false>, &Charstring::alternateCurves<true>
    };

    static constexpr std::array<OpHandler, 38> escaped = []{
        std::array<OpHandler, 38> result{};
        result[0] = &Charstring::dotsection;
        result[3] = &Charstring::binary<std::logical_and<>>;
        result[4] = &Charstring::binary<std::logical_or<>>;
        result[5] = &Charstring::unary<std::logical_not<>>;
        result[9] = &Charstring::unary<Absolute>;
        result[10] = &Charstring::binary<std::plus<>>;
        result[11] = &Charstring::binary<std::minus<>>;
        result[12] = &Charstring::binary<std::divides<>>;
        result[14] = &Charstring::unary<std::negate<>>;
        result[15] = &Charstring::binary<std::equal_to<>>;
        result[18] = &Charstring::drop;
        result[20] = &Charstring::put;
        result[21] = &Charstring::get;
        result[22] = &Charstring::ifelse;
        result[23] = &Charstring::random;
        result[24] = &Charstring::binary<std::multiplies<>>;
        result[26] = &Charstring::unary<Root>;
        result[27] = &Charstring::dup;
        result[28] = &Charstring::exch;
        result[29] = &Charstring::index;
        result[30] = &Charstring::roll;
        result[34] = &Charstring::hflex;
        result[35] = &Charstring::flex;
        result[36] = &Charstring::hflex1;
        result[37] = &Charstring::flex1;
        return result;
    }();
};

void Charstring::push(double value) {
    if (size == stack.size()) throw InvalidFont{};
    stack[size++] = verifyNumber(value);
}

double Charstring::pop() {
    if (!size) throw InvalidFont{};
    return stack[--size];
}

Charstring::Operand Charstring::widthArgs(size_t required) {
    size_t skip = !has_width && size == required + 1 ? 1 : 0;
    has_width = true;
    if (size != required + skip) throw InvalidFont{};
    return operands().subspan(skip);
}

FontPoint Charstring::shift(double dx, double dy) {
    p = {verifyNumber(p.x + dx), verifyNumber(p.y + dy)};
    return p;
}

void Charstring::move(double dx, double dy) {
    if (outline.size() >= 4096) throw InvalidFont{};
    outline.push_back({shift(dx, dy), {}});
}

void Charstring::line(double dx, double dy) {
    if (outline.empty()) throw InvalidFont{};
    outline.back().segments.push_back({CurveKind::Line, shift(dx, dy), {}, {}});
}

void Charstring::curve(Operand args) {
    if (outline.empty()) throw InvalidFont{};
    auto a = shift(args[0], args[1]);
    auto b = shift(args[2], args[3]);
    auto to = shift(args[4], args[5]);
    outline.back().segments.push_back({CurveKind::Cubic, to, a, b});
}

void Charstring::hint(Cursor&, unsigned) {
    if (has_width && size % 2 != 0) throw InvalidFont{};
    has_width = true;
    stems += size / 2;
    if (stems > 96) throw InvalidFont{};
    size = 0;
}

void Charstring::mask(Cursor& cursor, unsigned depth) {
    hint(cursor, depth);
    cursor.take((stems + 7) / 8);
}

void Charstring::vmoveto(Cursor&, unsigned) {
    move(0, widthArgs(1)[0]);
    size = 0;
}

void Charstring::rmoveto(Cursor&, unsigned) {
    auto args = widthArgs(2);
    move(args[0], args[1]);
    size = 0;
}

void Charstring::hmoveto(Cursor&, unsigned) {
    move(widthArgs(1)[0], 0);
    size = 0;
}

void Charstring::rlineto(Cursor&, unsigned) {
    if (!size || size % 2) throw InvalidFont{};
    for (size_t i = 0; i < size; i += 2) line(stack[i], stack[i + 1]);
    size = 0;
}

template<bool Horizontal>
void Charstring::alternateLines(Cursor&, unsigned) {
    if (!size) throw InvalidFont{};
    bool horizontal = Horizontal;
    for (auto value : operands()) {
        if (horizontal) line(value, 0);
        else line(0, value);
        horizontal = !horizontal;
    }
    size = 0;
}

void Charstring::rrcurveto(Cursor&, unsigned) {
    if (!size || size % 6) throw InvalidFont{};
    for (size_t i = 0; i < size; i += 6) curve(operands().subspan(i, 6));
    size = 0;
}

void Charstring::rcurveline(Cursor&, unsigned) {
    if (size < 8 || size % 6 != 2) throw InvalidFont{};
    for (size_t i = 0; i + 2 < size; i += 6) curve(operands().subspan(i, 6));
    line(stack[size - 2], stack[size - 1]);
    size = 0;
}

void Charstring::rlinecurve(Cursor&, unsigned) {
    if (size < 8 || size % 2) throw InvalidFont{};
    for (size_t i = 0; i + 6 < size; i += 2) line(stack[i], stack[i + 1]);
    curve(operands().last(6));
    size = 0;
}

template<bool Horizontal>
void Charstring::axisCurves(Cursor&, unsigned) {
    if (size < 4 || size % 4 > 1) throw InvalidFont{};
    size_t first = size % 4;
    double cross = first ? stack[0] : 0;
    for (size_t i = first; i < size; i += 4) {
        auto a = stack[i], b = stack[i + 1], c = stack[i + 2], d = stack[i + 3];
        if constexpr (Horizontal) curve(std::array{a, cross, b, c, d, 0.0});
        else curve(std::array{cross, a, b, c, 0.0, d});
        cross = 0;
    }
    size = 0;
}

template<bool Horizontal>
void Charstring::alternateCurves(Cursor&, unsigned) {
    if (size < 4 || size % 4 > 1) throw InvalidFont{};
    bool horizontal = Horizontal;
    for (size_t i = 0; i + 4 <= size; i += 4) {
        auto a = stack[i], b = stack[i + 1], c = stack[i + 2], d = stack[i + 3];
        auto extra = i + 5 == size ? stack[i + 4] : 0;
        if (horizontal) curve(std::array{a, 0.0, b, c, extra, d});
        else curve(std::array{0.0, a, b, c, d, extra});
        horizontal = !horizontal;
    }
    size = 0;
}

void Charstring::endchar(Cursor&, unsigned) {
    auto args = widthArgs(size >= 4 ? 4 : 0);
    if (args.size() == 4) {
        accent.emplace();
        std::copy(args.begin(), args.end(), accent->begin());
    }
    ended = true;
}

void Charstring::hflex(Cursor&, unsigned) {
    if (size != 7) throw InvalidFont{};
    curve(std::array{stack[0], 0.0, stack[1], stack[2], stack[3], 0.0});
    curve(std::array{stack[4], 0.0, stack[5], -stack[2], stack[6], 0.0});
    size = 0;
}

void Charstring::flex(Cursor&, unsigned) {
    if (size != 13) throw InvalidFont{};
    curve(operands().first(6));
    curve(operands().subspan(6, 6));
    size = 0;
}

void Charstring::hflex1(Cursor&, unsigned) {
    if (size != 9) throw InvalidFont{};
    curve(std::array{stack[0], stack[1], stack[2], stack[3], stack[4], 0.0});
    curve(std::array{stack[5], 0.0, stack[6], stack[7], stack[8], -stack[1] - stack[3] - stack[7]});
    size = 0;
}

void Charstring::flex1(Cursor&, unsigned) {
    if (size != 11) throw InvalidFont{};
    double dx = 0, dy = 0;
    for (size_t i = 0; i < 10; i += 2) {
        dx += stack[i];
        dy += stack[i + 1];
    }
    curve(operands().first(6));
    if (std::abs(dx) > std::abs(dy)) curve(std::array{stack[6], stack[7], stack[8], stack[9], stack[10], -dy});
    else curve(std::array{stack[6], stack[7], stack[8], stack[9], -dx, stack[10]});
    size = 0;
}

int intOperand(double value) {
    if (std::abs(value) > 0x7fffffff || std::trunc(value) != value) throw InvalidFont{};
    return static_cast<int>(value);
}

void Charstring::put(Cursor&, unsigned) {
    auto index = indexNumber(pop());
    auto value = pop();
    if (index >= storage.size()) throw InvalidFont{};
    storage[index] = value;
}

void Charstring::get(Cursor&, unsigned) {
    auto index = indexNumber(pop());
    if (index >= storage.size()) throw InvalidFont{};
    push(storage[index]);
}

void Charstring::random(Cursor&, unsigned) {
    random_seed = random_seed * 1664525u + 1013904223u;
    push((double(random_seed) + 1) / 4294967296.0);
}

void Charstring::dup(Cursor&, unsigned) {
    if (!size) throw InvalidFont{};
    push(stack[size - 1]);
}

void Charstring::exch(Cursor&, unsigned) {
    if (size < 2) throw InvalidFont{};
    std::swap(stack[size - 1], stack[size - 2]);
}

void Charstring::index(Cursor&, unsigned) {
    auto i = intOperand(pop());
    if (!size) throw InvalidFont{};
    push(stack[size - 1 - std::clamp(i, 0, int(size) - 1)]);
}

void Charstring::roll(Cursor&, unsigned) {
    auto shift = intOperand(pop());
    auto count = indexNumber(pop());
    if (count > size) throw InvalidFont{};
    if (!count) return;
    int rotation = shift % int(count);
    if (rotation < 0) rotation += static_cast<int>(count);
    auto end = stack.begin() + size;
    std::rotate(end - count, end - rotation, end);
}

void Charstring::ifelse(Cursor&, unsigned) {
    auto v2 = pop(), v1 = pop(), s2 = pop(), s1 = pop();
    push(v1 <= v2 ? s1 : s2);
}

template<class Op>
void Charstring::binary(Cursor&, unsigned) {
    auto b = pop(), a = pop();
    push(Op{}(a, b));
}

template<class Op>
void Charstring::unary(Cursor&, unsigned) {
    push(Op{}(pop()));
}



size_t subrBias(size_t size) {
    if (size < 1240) return 107;
    return size < 33900 ? 1131 : 32768;
}

template<bool Global>
void Charstring::call(Cursor&, unsigned depth) {
    const auto& subrs = Global ? font.global_subrs : font.local_subrs[fd];
    auto i = indexNumber(pop() + subrBias(subrs.size()));
    if (i >= subrs.size()) throw InvalidFont{};
    run(subrs[i], depth + 1);
}

double charNumber(Cursor& cursor, uint8_t byte) {
    if (byte == 28) return cursor.s16();
    if (byte == 255) return cursor.s32() / 65536.0;
    return compactNumber(cursor, byte);
}

Charstring::OpHandler operatorFor(Cursor& cursor, uint8_t byte) {
    if (byte != 12) return Charstring::ops[byte];
    auto code = cursor.u8();
    if (code >= Charstring::escaped.size()) throw InvalidFont{};
    return Charstring::escaped[code];
}

uint8_t Charstring::nextByte(Cursor& cursor) {
    if (!work) throw InvalidFont{};
    --work;
    return cursor.u8();
}

void Charstring::run(Bytes bytes, unsigned depth) {
    if (depth > 10) throw InvalidFont{};
    Cursor cursor(bytes);
    while (!cursor.done() && !ended) {
        auto byte = nextByte(cursor);
        if (byte >= 32 || byte == 28) {
            push(charNumber(cursor, byte));
        } else {
            if (byte == 11 && depth) return;
            auto handler = operatorFor(cursor, byte);
            if (!handler) throw InvalidFont{};
            (this->*handler)(cursor, depth);
        }
    }
    if (!ended) throw InvalidFont{};
}

uint16_t accentGlyph(const CffFont& font, double code) {
    size_t index = indexNumber(code);
    if (index >= standard_encoding.size() || !standard_encoding[index]) throw InvalidFont{};
    auto found = std::find(font.charset.begin(), font.charset.end(), standard_encoding[index]);
    if (found == font.charset.end()) throw InvalidFont{};
    return static_cast<uint16_t>(found - font.charset.begin());
}

void translate(GlyphOutline& outline, FontPoint offset) {
    auto shift = [&](FontPoint& p) { p = {p.x + offset.x, p.y + offset.y}; };
    for (auto& contour : outline) {
        shift(contour.start);
        for (auto& seg : contour.segments) {
            shift(seg.to);
            shift(seg.control1);
            shift(seg.control2);
        }
    }
}

GlyphOutline rawOutline(const CffFont& font, uint16_t glyph, size_t& work, unsigned depth) {
    if (depth >= 8) throw InvalidFont{};
    auto fd = font.fd_select.empty() ? 0u : font.fd_select[glyph];
    Charstring interpreter(font, fd, work);
    interpreter.run(font.charstrings[glyph], 0);
    if (!interpreter.accent) return std::move(interpreter.outline);
    if (!interpreter.outline.empty() || !font.fd_select.empty()) throw InvalidFont{};
    auto args = *interpreter.accent;
    auto base = rawOutline(font, accentGlyph(font, args[2]), work, depth + 1);
    auto accent = rawOutline(font, accentGlyph(font, args[3]), work, depth + 1);
    translate(accent, {args[0], args[1]});
    base.insert(base.end(), std::make_move_iterator(accent.begin()), std::make_move_iterator(accent.end()));
    return base;
}

void transform(GlyphOutline& outline, const Matrix& top, const Matrix& fd) {
    auto convert = [&](FontPoint p) { return apply(top, apply(fd, p)); };
    for (auto& contour : outline) {
        contour.start = convert(contour.start);
        for (auto& seg : contour.segments) {
            seg.to = convert(seg.to);
            seg.control1 = convert(seg.control1);
            seg.control2 = convert(seg.control2);
        }
    }
}

} // namespace

CffFont parseCff(Bytes bytes, uint16_t glyph_count, uint16_t units_per_em) {
    auto header = bytes.u8(2);
    if (bytes.u8(0) != 1 || header < 4) throw InvalidFont{};
    Cursor cursor(bytes.tail(header));
    if (readIndex(cursor).size() != 1) throw InvalidFont{};
    auto top_index = readIndex(cursor);
    if (top_index.size() != 1) throw InvalidFont{};
    auto top = readDict(top_index.front());
    readIndex(cursor); // String INDEX. Numeric SIDs are sufficient for outline decoding.
    CffFont font;
    font.global_subrs = readIndex(cursor);
    Cursor strings(bytes.tail(top.charstrings));
    font.charstrings = readIndex(strings);
    if (font.charstrings.size() != glyph_count || !glyph_count) throw InvalidFont{};
    if (!top.fd_array) font.charset = readCharset(bytes, top.charset, glyph_count);
    readFontDicts(font, bytes, top);
    font.matrix = top.matrix.value_or(Matrix{0.001, 0, 0, 0.001, 0, 0});
    for (auto& coefficient : font.matrix) coefficient *= units_per_em;
    return font;
}

GlyphOutline decodeCff(const CffFont& font, uint16_t glyph) {
    size_t work = 65536;
    auto outline = rawOutline(font, glyph, work, 0);
    auto fd = font.fd_select.empty() ? 0u : font.fd_select[glyph];
    transform(outline, font.matrix, font.fd_matrices[fd]);
    return outline;
}

} // namespace nuski::gfx::font_detail
