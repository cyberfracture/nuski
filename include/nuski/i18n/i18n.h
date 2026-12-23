// SPDX-License-Identifier: (GPL-3.0-only OR LicenseRef-Nuski-Commercial) AND Unicode-3.0
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
// SPDX-FileCopyrightText: 2004-2023 Unicode, Inc.
// Derived Unicode CLDR plural rules notice: see THIRD_PARTY_NOTICES.md and LICENSES/Unicode-3.0.txt.
#pragma once

#include <nuski/core/json.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace nuski::i18n {

enum class PluralCategory : uint8_t {
    Zero = 0,
    One,
    Two,
    Few,
    Many,
    Other,
};

constexpr std::string_view pluralCategoryName(PluralCategory cat) noexcept {
    constexpr std::array<std::string_view, 6> kNames{
        "zero", "one", "two", "few", "many", "other",
    };
    const auto idx = static_cast<size_t>(cat);
    return idx < kNames.size() ? kNames[idx] : std::string_view("other");
}

std::optional<PluralCategory> parsePluralCategory(std::string_view name) noexcept;

// CLDR LDML decimal operands preserving visible fractional digits (e.g. 1 vs 1.0).
struct DecimalOperand {
    uint64_t i{}; // Integer digits of |n|
    uint64_t f{}; // Visible fractional digits with trailing zeros
    uint64_t t{}; // Visible fractional digits without trailing zeros
    uint32_t v{}; // Count of visible fractional digits with trailing zeros
    uint32_t w{}; // Count of visible fractional digits without trailing zeros
    uint32_t c{}; // Compact decimal exponent (default 0)

    constexpr bool isExactInt() const noexcept { return f == 0; }
    constexpr bool eqInt(uint64_t value) const noexcept { return i == value && f == 0; }
    constexpr bool inInt(uint64_t lo, uint64_t hi) const noexcept {
        return f == 0 && i >= lo && i <= hi;
    }

    static constexpr DecimalOperand fromInt(int64_t value) noexcept {
        const uint64_t mag = value < 0 ? (uint64_t(-(value + 1)) + 1u) : uint64_t(value);
        return DecimalOperand{mag, 0, 0, 0, 0, 0};
    }

    static constexpr DecimalOperand parse(std::string_view decimal) noexcept;
    static DecimalOperand fromDouble(double value, int fractionalDigits = -1);
    std::string toString() const;
};

namespace detail {

constexpr char asciiLower(char ch) noexcept {
    return (ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch - 'A' + 'a') : ch;
}

constexpr bool isDigit(char ch) noexcept {
    return ch >= '0' && ch <= '9';
}

constexpr bool inRange(uint64_t val, uint64_t lo, uint64_t hi) noexcept {
    return val >= lo && val <= hi;
}

template <size_t N>
constexpr bool inSet(uint64_t val, const std::array<uint64_t, N>& vals) noexcept {
    for (uint64_t x : vals) {
        if (val == x) return true;
    }
    return false;
}

constexpr bool eqAsciiLower(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) return false;
    for (size_t idx = 0; idx < a.size(); ++idx) {
        if (asciiLower(a[idx]) != asciiLower(b[idx])) return false;
    }
    return true;
}

constexpr size_t parseIntDigits(std::string_view s, size_t pos, uint64_t& out) noexcept {
    while (pos < s.size() && isDigit(s[pos])) {
        const uint64_t digit = static_cast<uint64_t>(s[pos] - '0');
        if (out <= (UINT64_MAX - digit) / 10u) out = out * 10u + digit;
        ++pos;
    }
    return pos;
}

constexpr size_t parseFracDigits(std::string_view s, size_t pos, DecimalOperand& op) noexcept {
    size_t start = pos;
    while (pos < s.size() && isDigit(s[pos])) {
        const uint64_t digit = static_cast<uint64_t>(s[pos] - '0');
        if (op.f <= (UINT64_MAX - digit) / 10u) op.f = op.f * 10u + digit;
        ++op.v;
        ++pos;
    }
    size_t trimEnd = pos;
    while (trimEnd > start && s[trimEnd - 1] == '0') --trimEnd;
    for (size_t k = start; k < trimEnd; ++k) {
        const uint64_t digit = static_cast<uint64_t>(s[k] - '0');
        if (op.t <= (UINT64_MAX - digit) / 10u) op.t = op.t * 10u + digit;
        ++op.w;
    }
    return pos;
}

constexpr std::string_view firstSubtag(std::string_view locale) noexcept {
    size_t i = 0;
    while (i < locale.size() && locale[i] != '-' && locale[i] != '_') ++i;
    return locale.substr(0, i);
}

constexpr std::string_view extractScriptSubtag(std::string_view locale) noexcept {
    size_t pos = 0;
    size_t index = 0;
    while (pos < locale.size()) {
        size_t end = pos;
        while (end < locale.size() && locale[end] != '-' && locale[end] != '_') ++end;
        const auto part = locale.substr(pos, end - pos);
        if (index >= 1 && part.size() == 4) return part;
        pos = end < locale.size() ? end + 1 : end;
        ++index;
    }
    return {};
}

// ---------------------------------------------------------------------------
// CLDR Cardinal Plural Rule Families
// ---------------------------------------------------------------------------

using PluralFn = PluralCategory (*)(DecimalOperand) noexcept;

constexpr bool isCompactMillion(DecimalOperand o) noexcept {
    return o.c == 0 && o.i != 0 && (o.i % 1000000u == 0) && o.v == 0;
}

constexpr PluralCategory cardOther(DecimalOperand) noexcept { return PluralCategory::Other; }

constexpr PluralCategory cardOneExact(DecimalOperand o) noexcept {
    return (o.i == 1 && o.v == 0) ? PluralCategory::One : PluralCategory::Other;
}

constexpr PluralCategory cardOneN(DecimalOperand o) noexcept {
    return o.eqInt(1) ? PluralCategory::One : PluralCategory::Other;
}

constexpr PluralCategory cardZeroOrOne(DecimalOperand o) noexcept {
    return (o.i == 0 || o.eqInt(1)) ? PluralCategory::One : PluralCategory::Other;
}

constexpr PluralCategory cardZeroOrOneN(DecimalOperand o) noexcept {
    return (o.eqInt(0) || o.eqInt(1)) ? PluralCategory::One : PluralCategory::Other;
}

constexpr PluralCategory cardFrench(DecimalOperand o) noexcept {
    if (o.i == 0 || o.i == 1) return PluralCategory::One;
    if (isCompactMillion(o)) return PluralCategory::Many;
    return PluralCategory::Other;
}

constexpr PluralCategory cardSpanish(DecimalOperand o) noexcept {
    if (o.eqInt(1)) return PluralCategory::One;
    if (isCompactMillion(o)) return PluralCategory::Many;
    return PluralCategory::Other;
}

constexpr PluralCategory cardItalian(DecimalOperand o) noexcept {
    if (o.i == 1 && o.v == 0) return PluralCategory::One;
    if (isCompactMillion(o)) return PluralCategory::Many;
    return PluralCategory::Other;
}

constexpr PluralCategory cardEastSlavic(DecimalOperand o) noexcept {
    if (o.v != 0) return PluralCategory::Other;
    const uint64_t m10 = o.i % 10u;
    const uint64_t m100 = o.i % 100u;
    if (m10 == 1 && m100 != 11) return PluralCategory::One;
    if (inRange(m10, 2, 4) && !inRange(m100, 12, 14)) return PluralCategory::Few;
    return PluralCategory::Many;
}

constexpr PluralCategory cardBelarusian(DecimalOperand o) noexcept {
    if (o.f != 0) return PluralCategory::Other;
    const uint64_t m10 = o.i % 10u;
    const uint64_t m100 = o.i % 100u;
    if (m10 == 1 && m100 != 11) return PluralCategory::One;
    if (inRange(m10, 2, 4) && !inRange(m100, 12, 14)) return PluralCategory::Few;
    return PluralCategory::Many;
}

constexpr PluralCategory cardPolish(DecimalOperand o) noexcept {
    if (o.v != 0) return PluralCategory::Other;
    if (o.i == 1) return PluralCategory::One;
    const uint64_t m10 = o.i % 10u;
    const uint64_t m100 = o.i % 100u;
    if (inRange(m10, 2, 4) && !inRange(m100, 12, 14)) return PluralCategory::Few;
    return PluralCategory::Many;
}

constexpr PluralCategory cardCzech(DecimalOperand o) noexcept {
    if (o.v != 0) return PluralCategory::Many;
    if (o.i == 1) return PluralCategory::One;
    if (inRange(o.i, 2, 4)) return PluralCategory::Few;
    return PluralCategory::Other;
}

constexpr PluralCategory cardArabic(DecimalOperand o) noexcept {
    if (o.f != 0) return PluralCategory::Other;
    if (o.i == 0) return PluralCategory::Zero;
    if (o.i == 1) return PluralCategory::One;
    if (o.i == 2) return PluralCategory::Two;
    const uint64_t m100 = o.i % 100u;
    if (inRange(m100, 3, 10)) return PluralCategory::Few;
    if (inRange(m100, 11, 99)) return PluralCategory::Many;
    return PluralCategory::Other;
}

constexpr PluralCategory cardHebrew(DecimalOperand o) noexcept {
    if ((o.i == 1 && o.v == 0) || (o.i == 0 && o.v != 0)) return PluralCategory::One;
    if (o.i == 2 && o.v == 0) return PluralCategory::Two;
    return PluralCategory::Other;
}

constexpr PluralCategory cardSouthSlavic(DecimalOperand o) noexcept {
    const uint64_t val = o.v == 0 ? o.i : o.f;
    const uint64_t m10 = val % 10u;
    const uint64_t m100 = val % 100u;
    if (m10 == 1 && m100 != 11) return PluralCategory::One;
    if (inRange(m10, 2, 4) && !inRange(m100, 12, 14)) return PluralCategory::Few;
    return PluralCategory::Other;
}

constexpr PluralCategory cardSlovenian(DecimalOperand o) noexcept {
    if (o.v != 0) return PluralCategory::Few;
    const uint64_t m100 = o.i % 100u;
    if (m100 == 1) return PluralCategory::One;
    if (m100 == 2) return PluralCategory::Two;
    return (m100 == 3 || m100 == 4) ? PluralCategory::Few : PluralCategory::Other;
}

constexpr PluralCategory cardRomanian(DecimalOperand o) noexcept {
    if (o.i == 1 && o.v == 0) return PluralCategory::One;
    if (o.v != 0 || o.i == 0 || inRange(o.i % 100u, 1, 19)) return PluralCategory::Few;
    return PluralCategory::Other;
}

constexpr PluralCategory cardLithuanian(DecimalOperand o) noexcept {
    if (o.f != 0) return PluralCategory::Many;
    const uint64_t m10 = o.i % 10u;
    const uint64_t m100 = o.i % 100u;
    if (m10 == 1 && !inRange(m100, 11, 19)) return PluralCategory::One;
    if (inRange(m10, 2, 9) && !inRange(m100, 11, 19)) return PluralCategory::Few;
    return PluralCategory::Other;
}

constexpr bool isLatvianZero(DecimalOperand o) noexcept {
    if (o.f == 0 && (o.i % 10u == 0 || inRange(o.i % 100u, 11, 19))) return true;
    return o.v == 2 && inRange(o.f % 100u, 11, 19);
}

constexpr bool isLatvianOne(DecimalOperand o) noexcept {
    if (o.f == 0 && o.i % 10u == 1 && o.i % 100u != 11) return true;
    if (o.v == 2 && o.f % 10u == 1 && o.f % 100u != 11) return true;
    return o.v != 2 && o.f % 10u == 1;
}

constexpr PluralCategory cardLatvian(DecimalOperand o) noexcept {
    if (isLatvianZero(o)) return PluralCategory::Zero;
    if (isLatvianOne(o)) return PluralCategory::One;
    return PluralCategory::Other;
}

constexpr PluralCategory cardIrish(DecimalOperand o) noexcept {
    if (o.f != 0) return PluralCategory::Other;
    if (o.i == 1) return PluralCategory::One;
    if (o.i == 2) return PluralCategory::Two;
    if (inRange(o.i, 3, 6)) return PluralCategory::Few;
    if (inRange(o.i, 7, 10)) return PluralCategory::Many;
    return PluralCategory::Other;
}

constexpr PluralCategory cardWelsh(DecimalOperand o) noexcept {
    if (o.f != 0) return PluralCategory::Other;
    if (o.i == 0) return PluralCategory::Zero;
    if (o.i == 1) return PluralCategory::One;
    if (o.i == 2) return PluralCategory::Two;
    if (o.i == 3) return PluralCategory::Few;
    if (o.i == 6) return PluralCategory::Many;
    return PluralCategory::Other;
}

constexpr PluralCategory cardIcelandic(DecimalOperand o) noexcept {
    const uint64_t val = o.t == 0 ? o.i : o.t;
    return (val % 10u == 1 && val % 100u != 11) ? PluralCategory::One : PluralCategory::Other;
}

constexpr PluralCategory cardMacedonian(DecimalOperand o) noexcept {
    const uint64_t val = o.v == 0 ? o.i : o.f;
    return (val % 10u == 1 && val % 100u != 11) ? PluralCategory::One : PluralCategory::Other;
}

constexpr PluralCategory cardFilipino(DecimalOperand o) noexcept {
    if (o.v == 0 && inRange(o.i, 1, 3)) return PluralCategory::One;
    const uint64_t d = (o.v == 0 ? o.i : o.f) % 10u;
    return inSet<3>(d, {4, 6, 9}) ? PluralCategory::Other : PluralCategory::One;
}

constexpr PluralCategory cardMaltese(DecimalOperand o) noexcept {
    if (o.f != 0) return PluralCategory::Other;
    if (o.i == 1) return PluralCategory::One;
    if (o.i == 2) return PluralCategory::Two;
    if (o.i == 0 || inRange(o.i % 100u, 3, 10)) return PluralCategory::Few;
    if (inRange(o.i % 100u, 11, 19)) return PluralCategory::Many;
    return PluralCategory::Other;
}

// ---------------------------------------------------------------------------
// CLDR Ordinal Plural Rule Families
// ---------------------------------------------------------------------------

constexpr PluralCategory ordOther(DecimalOperand) noexcept { return PluralCategory::Other; }

constexpr PluralCategory ordEnglish(DecimalOperand o) noexcept {
    if (o.f != 0) return PluralCategory::Other;
    const uint64_t m10 = o.i % 10u;
    const uint64_t m100 = o.i % 100u;
    if (m10 == 1 && m100 != 11) return PluralCategory::One;
    if (m10 == 2 && m100 != 12) return PluralCategory::Two;
    if (m10 == 3 && m100 != 13) return PluralCategory::Few;
    return PluralCategory::Other;
}

constexpr PluralCategory ordOne(DecimalOperand o) noexcept {
    return o.eqInt(1) ? PluralCategory::One : PluralCategory::Other;
}

constexpr PluralCategory ordItalian(DecimalOperand o) noexcept {
    return (o.f == 0 && inSet<4>(o.i, {8, 11, 80, 800})) ? PluralCategory::Many
                                                         : PluralCategory::Other;
}

constexpr PluralCategory ordSwedish(DecimalOperand o) noexcept {
    if (o.f != 0) return PluralCategory::Other;
    const uint64_t m10 = o.i % 10u;
    const uint64_t m100 = o.i % 100u;
    return ((m10 == 1 || m10 == 2) && m100 != 11 && m100 != 12) ? PluralCategory::One
                                                                : PluralCategory::Other;
}

constexpr PluralCategory ordCatalan(DecimalOperand o) noexcept {
    if (o.f != 0) return PluralCategory::Other;
    if (o.i == 1 || o.i == 3) return PluralCategory::One;
    if (o.i == 2) return PluralCategory::Two;
    return o.i == 4 ? PluralCategory::Few : PluralCategory::Other;
}

constexpr PluralCategory ordWelsh(DecimalOperand o) noexcept {
    if (o.f != 0) return PluralCategory::Other;
    if (inSet<4>(o.i, {0, 7, 8, 9})) return PluralCategory::Zero;
    if (o.i == 1) return PluralCategory::One;
    if (o.i == 2) return PluralCategory::Two;
    if (o.i == 3 || o.i == 4) return PluralCategory::Few;
    return (o.i == 5 || o.i == 6) ? PluralCategory::Many : PluralCategory::Other;
}

constexpr PluralCategory ordHungarian(DecimalOperand o) noexcept {
    return (o.f == 0 && (o.i == 1 || o.i == 5)) ? PluralCategory::One : PluralCategory::Other;
}

constexpr PluralCategory ordUkrainian(DecimalOperand o) noexcept {
    return (o.f == 0 && o.i % 10u == 3 && o.i % 100u != 13) ? PluralCategory::Few
                                                            : PluralCategory::Other;
}

constexpr PluralCategory ordBelarusian(DecimalOperand o) noexcept {
    const uint64_t m10 = o.i % 10u;
    const uint64_t m100 = o.i % 100u;
    return (o.f == 0 && (m10 == 2 || m10 == 3) && m100 != 12 && m100 != 13)
               ? PluralCategory::Few
               : PluralCategory::Other;
}

constexpr PluralCategory ordKazakh(DecimalOperand o) noexcept {
    const uint64_t m10 = o.i % 10u;
    return (o.f == 0 && (m10 == 6 || m10 == 9 || (m10 == 0 && o.i != 0)))
               ? PluralCategory::Many
               : PluralCategory::Other;
}

constexpr PluralCategory ordGeorgian(DecimalOperand o) noexcept {
    if (o.f != 0) return PluralCategory::Other;
    if (o.i == 1) return PluralCategory::One;
    const uint64_t m100 = o.i % 100u;
    if (o.i == 0 || inRange(m100, 2, 20) || inSet<3>(m100, {40, 60, 80})) {
        return PluralCategory::Many;
    }
    return PluralCategory::Other;
}

constexpr PluralCategory ordHindi(DecimalOperand o) noexcept {
    if (o.f != 0) return PluralCategory::Other;
    if (o.i == 1) return PluralCategory::One;
    if (o.i == 2 || o.i == 3) return PluralCategory::Two;
    if (o.i == 4) return PluralCategory::Few;
    return o.i == 6 ? PluralCategory::Many : PluralCategory::Other;
}

constexpr PluralCategory ordBengali(DecimalOperand o) noexcept {
    if (o.f != 0) return PluralCategory::Other;
    if (inSet<6>(o.i, {1, 5, 7, 8, 9, 10})) return PluralCategory::One;
    if (o.i == 2 || o.i == 3) return PluralCategory::Two;
    if (o.i == 4) return PluralCategory::Few;
    return o.i == 6 ? PluralCategory::Many : PluralCategory::Other;
}

constexpr PluralCategory ordMarathi(DecimalOperand o) noexcept {
    if (o.f != 0) return PluralCategory::Other;
    if (o.i == 1) return PluralCategory::One;
    if (o.i == 2 || o.i == 3) return PluralCategory::Two;
    return o.i == 4 ? PluralCategory::Few : PluralCategory::Other;
}

constexpr PluralCategory ordNepali(DecimalOperand o) noexcept {
    return o.inInt(1, 4) ? PluralCategory::One : PluralCategory::Other;
}

constexpr PluralCategory ordAlbanian(DecimalOperand o) noexcept {
    if (o.eqInt(1)) return PluralCategory::One;
    return (o.f == 0 && o.i % 10u == 4 && o.i % 100u != 14) ? PluralCategory::Many
                                                            : PluralCategory::Other;
}

constexpr PluralCategory ordMacedonian(DecimalOperand o) noexcept {
    if (o.f != 0) return PluralCategory::Other;
    const uint64_t m10 = o.i % 10u;
    const uint64_t m100 = o.i % 100u;
    if (m10 == 1 && m100 != 11) return PluralCategory::One;
    if (m10 == 2 && m100 != 12) return PluralCategory::Two;
    if (inSet<2>(m10, {7, 8}) && !inSet<2>(m100, {17, 18})) return PluralCategory::Many;
    return PluralCategory::Other;
}

constexpr bool isAzOrdFew(uint64_t val, uint64_t m10, uint64_t m100) noexcept {
    return inSet<2>(m10, {3, 4}) || (val % 1000u >= 100 && m100 == 0);
}

constexpr PluralCategory ordAzerbaijani(DecimalOperand o) noexcept {
    if (o.f != 0) return PluralCategory::Other;
    const uint64_t m10 = o.i % 10u;
    const uint64_t m100 = o.i % 100u;
    if (inSet<5>(m10, {1, 2, 5, 7, 8}) || inSet<4>(m100, {20, 50, 70, 80})) {
        return PluralCategory::One;
    }
    if (isAzOrdFew(o.i, m10, m100)) return PluralCategory::Few;
    if (o.i == 0 || m10 == 6 || inSet<3>(m100, {40, 60, 90})) return PluralCategory::Many;
    return PluralCategory::Other;
}

struct LocalePluralEntry {
    std::string_view lang;
    PluralFn cardinal;
    PluralFn ordinal;
};

// 80+ CLDR locales mapped compactly to constexpr cardinal & ordinal rules.
inline constexpr std::array<LocalePluralEntry, 82> kPluralTable{{
    {"af", cardOneExact, ordOther},    {"am", cardZeroOrOne, ordOther},
    {"ar", cardArabic, ordOther},      {"az", cardOneN, ordAzerbaijani},
    {"be", cardBelarusian, ordBelarusian}, {"bg", cardOneExact, ordOther},
    {"bn", cardZeroOrOne, ordBengali}, {"bs", cardSouthSlavic, ordOther},
    {"ca", cardOneExact, ordCatalan},  {"cs", cardCzech, ordOther},
    {"cy", cardWelsh, ordWelsh},       {"da", cardOneExact, ordOther},
    {"de", cardOneExact, ordOther},    {"el", cardOneExact, ordOther},
    {"en", cardOneExact, ordEnglish},  {"eo", cardOneExact, ordOther},
    {"es", cardSpanish, ordOther},     {"et", cardOneExact, ordOther},
    {"eu", cardOneExact, ordOther},    {"fa", cardZeroOrOne, ordOther},
    {"fi", cardOneExact, ordOther},    {"fil", cardFilipino, ordOne},
    {"fr", cardFrench, ordOne},        {"fy", cardOneExact, ordOther},
    {"ga", cardIrish, ordOne},         {"gl", cardOneExact, ordOther},
    {"gu", cardZeroOrOne, ordHindi},   {"he", cardHebrew, ordOther},
    {"hi", cardZeroOrOne, ordHindi},   {"hr", cardSouthSlavic, ordOther},
    {"hu", cardOneN, ordHungarian},    {"hy", cardFrench, ordOne},
    {"id", cardOther, ordOther},       {"is", cardIcelandic, ordOther},
    {"it", cardItalian, ordItalian},   {"iw", cardHebrew, ordOther},
    {"ja", cardOther, ordOther},       {"jv", cardOther, ordOther},
    {"ka", cardOneN, ordGeorgian},     {"kk", cardOneN, ordKazakh},
    {"km", cardOther, ordOther},       {"kn", cardZeroOrOne, ordOther},
    {"ko", cardOther, ordOther},       {"ky", cardOneN, ordOther},
    {"lo", cardOther, ordOne},         {"lt", cardLithuanian, ordOther},
    {"lv", cardLatvian, ordOther},     {"mk", cardMacedonian, ordMacedonian},
    {"ml", cardOneN, ordOther},        {"mn", cardOneN, ordOther},
    {"mr", cardOneN, ordMarathi},      {"ms", cardOther, ordOne},
    {"mt", cardMaltese, ordOther},     {"my", cardOther, ordOther},
    {"nb", cardOneExact, ordOther},    {"ne", cardOneN, ordNepali},
    {"nl", cardOneExact, ordOther},    {"nn", cardOneExact, ordOther},
    {"no", cardOneExact, ordOther},    {"or", cardOneN, ordOther},
    {"pa", cardZeroOrOneN, ordOther},  {"pl", cardPolish, ordOther},
    {"pt", cardFrench, ordOther},      {"ro", cardRomanian, ordOne},
    {"ru", cardEastSlavic, ordOther},  {"sk", cardCzech, ordOther},
    {"sl", cardSlovenian, ordOther},   {"sq", cardOneExact, ordAlbanian},
    {"sr", cardSouthSlavic, ordOther}, {"sv", cardOneExact, ordSwedish},
    {"sw", cardOneExact, ordOther},    {"ta", cardOneN, ordOther},
    {"te", cardOneN, ordOther},        {"th", cardOther, ordOther},
    {"tl", cardFilipino, ordOne},      {"tr", cardOneN, ordOther},
    {"uk", cardEastSlavic, ordUkrainian}, {"ur", cardOneExact, ordOther},
    {"uz", cardOneN, ordOther},        {"vi", cardOther, ordOne},
    {"zh", cardOther, ordOther},       {"zu", cardZeroOrOne, ordOther},
}};

constexpr size_t findPluralEntry(std::string_view locale) noexcept {
    const auto lang = firstSubtag(locale);
    for (size_t idx = 0; idx < kPluralTable.size(); ++idx) {
        if (eqAsciiLower(kPluralTable[idx].lang, lang)) return idx;
    }
    return kPluralTable.size();
}

inline constexpr std::array<std::string_view, 11> kRtlScripts{
    "arab", "hebr", "syrc", "thaa", "nkoo", "adlm", "mand", "samr", "mend", "rohg", "yezi",
};

inline constexpr std::array<std::string_view, 25> kRtlLanguages{
    "ar", "he", "iw", "fa", "ur", "yi", "ji", "ps", "sd", "ug", "dv", "ckb", "syr",
    "nqo", "arc", "ks", "prs", "azb", "glk", "mzn", "lrc", "bgn", "pnb", "skr", "khw",
};

constexpr bool isPtPt(std::string_view locale) noexcept {
    return eqAsciiLower(locale, "pt-pt") || eqAsciiLower(locale, "pt_pt");
}

constexpr size_t skipWsAndSign(std::string_view s) noexcept {
    size_t pos = 0;
    while (pos < s.size() && (s[pos] == ' ' || s[pos] == '\t')) ++pos;
    if (pos < s.size() && (s[pos] == '+' || s[pos] == '-')) ++pos;
    return pos;
}

constexpr uint32_t parseCompactExp(std::string_view s, size_t pos) noexcept {
    if (pos >= s.size()) return 0;
    const char ch = s[pos];
    if (ch != 'e' && ch != 'E' && ch != 'c') return 0;
    uint64_t exp = 0;
    parseIntDigits(s, pos + 1, exp);
    return static_cast<uint32_t>(exp);
}

} // namespace detail

constexpr DecimalOperand DecimalOperand::parse(std::string_view decimal) noexcept {
    DecimalOperand op{};
    size_t pos = detail::skipWsAndSign(decimal);
    pos = detail::parseIntDigits(decimal, pos, op.i);
    if (pos < decimal.size() && decimal[pos] == '.') {
        pos = detail::parseFracDigits(decimal, pos + 1, op);
    }
    op.c = detail::parseCompactExp(decimal, pos);
    return op;
}

constexpr size_t supportedPluralLocaleCount() noexcept {
    return detail::kPluralTable.size();
}

constexpr PluralCategory pluralCardinal(std::string_view locale, DecimalOperand operand) noexcept {
    if (detail::isPtPt(locale)) return detail::cardItalian(operand);
    const size_t idx = detail::findPluralEntry(locale);
    if (idx < detail::kPluralTable.size()) return detail::kPluralTable[idx].cardinal(operand);
    return detail::cardOneExact(operand);
}

constexpr PluralCategory pluralCardinal(std::string_view locale, int64_t value) noexcept {
    return pluralCardinal(locale, DecimalOperand::fromInt(value));
}

constexpr PluralCategory pluralOrdinal(std::string_view locale, DecimalOperand operand) noexcept {
    const size_t idx = detail::findPluralEntry(locale);
    if (idx < detail::kPluralTable.size()) return detail::kPluralTable[idx].ordinal(operand);
    return PluralCategory::Other;
}

constexpr PluralCategory pluralOrdinal(std::string_view locale, int64_t value) noexcept {
    return pluralOrdinal(locale, DecimalOperand::fromInt(value));
}

constexpr bool localeIsRtl(std::string_view locale) noexcept {
    if (locale.empty()) return false;
    const auto script = detail::extractScriptSubtag(locale);
    if (!script.empty()) {
        for (auto rtlScript : detail::kRtlScripts) {
            if (detail::eqAsciiLower(script, rtlScript)) return true;
        }
        return false;
    }
    const auto lang = detail::firstSubtag(locale);
    for (auto rtlLang : detail::kRtlLanguages) {
        if (detail::eqAsciiLower(lang, rtlLang)) return true;
    }
    return false;
}

// Normalizes a BCP-47 locale tag (e.g. "pt_br" -> "pt-BR", "zh_hans_cn" -> "zh-Hans-CN").
std::string normalizeLocale(std::string_view locale);

// Produces deduplicated fallback chain (e.g. "pt-BR" -> {"pt-BR", "pt", "en"}).
std::vector<std::string> localeFallbackChain(std::string_view locale,
                                             std::string_view fallback = "en");

struct FormatArg {
    std::string name;
    std::variant<std::string, int64_t, double, DecimalOperand> value;

    FormatArg(std::string key, std::string val) : name(std::move(key)), value(std::move(val)) {}
    FormatArg(std::string key, std::string_view val) : name(std::move(key)), value(std::string(val)) {}
    FormatArg(std::string key, const char* val)
        : name(std::move(key)), value(std::string(val ? val : "")) {}
    FormatArg(std::string key, int64_t val) : name(std::move(key)), value(val) {}
    FormatArg(std::string key, int val) : name(std::move(key)), value(int64_t(val)) {}
    FormatArg(std::string key, double val) : name(std::move(key)), value(val) {}
    FormatArg(std::string key, DecimalOperand val) : name(std::move(key)), value(val) {}

    std::string toString() const;
    std::optional<DecimalOperand> toDecimal() const;
};

// Substitutes typed {name} placeholders; "{{" -> "{" and "}}" -> "}".
std::string formatTemplate(std::string_view tmpl, std::span<const FormatArg> args);
std::string formatTemplate(std::string_view tmpl, std::initializer_list<FormatArg> args);

class MessageCatalog {
public:
    bool loadLocaleJson(std::string_view locale, std::string_view jsonText,
                        core::ParseError* error = nullptr);
    bool loadMultiLocaleJson(std::string_view jsonText, core::ParseError* error = nullptr);
    // Loads compiled Qt .ts JSON: {"locale": "en_US", "messages": {"Ctx\u001fSrc[\u001fDisambig]": "..." | [...]}}.
    bool loadCompiledCatalogJson(std::string_view jsonText, core::ParseError* error = nullptr);

    void setFallbackLocale(std::string locale);
    const std::string& fallbackLocale() const noexcept { return fallbackLocale_; }
    void clear() noexcept;

    bool hasKey(std::string_view locale, std::string_view key) const;
    std::optional<std::string_view> lookupRaw(std::string_view locale, std::string_view key) const;

    std::string translate(std::string_view locale, std::string_view context,
                          std::string_view source, std::string_view disambiguation = {},
                          std::span<const FormatArg> args = {}) const;
    std::string translate(std::string_view locale, std::string_view context,
                          std::string_view source, std::string_view disambiguation,
                          std::initializer_list<FormatArg> args) const;

    std::string translatePlural(std::string_view locale, std::string_view context,
                                std::string_view source, int64_t count,
                                std::string_view disambiguation = {},
                                std::span<const FormatArg> args = {}) const;
    std::string translatePlural(std::string_view locale, std::string_view context,
                                std::string_view source, int64_t count,
                                std::string_view disambiguation,
                                std::initializer_list<FormatArg> args) const;

    std::string format(std::string_view locale, std::string_view key,
                       std::span<const FormatArg> args = {}) const;
    std::string format(std::string_view locale, std::string_view key,
                       std::initializer_list<FormatArg> args) const;

    std::string formatPlural(std::string_view locale, std::string_view key, DecimalOperand count,
                             std::span<const FormatArg> args = {}) const;
    std::string formatPlural(std::string_view locale, std::string_view key, DecimalOperand count,
                             std::initializer_list<FormatArg> args) const;
    std::string formatPlural(std::string_view locale, std::string_view key, int64_t count,
                             std::initializer_list<FormatArg> args = {}) const;

    std::string formatOrdinal(std::string_view locale, std::string_view key, DecimalOperand count,
                              std::span<const FormatArg> args = {}) const;
    std::string formatOrdinal(std::string_view locale, std::string_view key, int64_t count,
                              std::initializer_list<FormatArg> args = {}) const;

private:
    struct MessageEntry {
        std::string simple;
        std::array<std::optional<std::string>, 6> pluralForms;
        bool isPlural{false};
        bool isOrdinal{false};
    };

    using LocaleMessages = std::map<std::string, MessageEntry, std::less<>>;

    struct ResolvedEntry {
        std::string_view locale;
        const MessageEntry* entry{};
    };

    bool loadLocaleObject(const std::string& normLocale, const core::JsonValue::Object& obj,
                          core::ParseError* error, bool compiled = false);
    std::optional<ResolvedEntry> resolve(std::string_view locale, std::string_view key) const;
    std::string_view selectPluralTemplate(const ResolvedEntry& resolved, DecimalOperand count,
                                          bool ordinal) const noexcept;

    std::map<std::string, LocaleMessages, std::less<>> catalogs_;
    std::string fallbackLocale_{"en"};
};

} // namespace nuski::i18n
