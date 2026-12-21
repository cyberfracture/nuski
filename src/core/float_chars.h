// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <charconv>
#include <type_traits>

#if defined(__APPLE__)
#include <array>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <xlocale.h>
#endif

namespace nuski::core::detail {

#if defined(__APPLE__)

inline bool isAsciiDigit(char c) noexcept {
    return c >= '0' && c <= '9';
}

inline const char* skipDigits(const char* p, const char* last) noexcept {
    while (p < last && isAsciiDigit(*p)) ++p;
    return p;
}

inline const char* scanExponent(const char* p, const char* last) noexcept {
    if (p >= last || (*p != 'e' && *p != 'E')) return p;
    const char* cur = p + 1;
    if (cur < last && (*cur == '+' || *cur == '-')) ++cur;
    const char* digitsEnd = skipDigits(cur, last);
    return digitsEnd == cur ? p : digitsEnd;
}

inline const char* scanDecimalFloat(const char* first, const char* last) noexcept {
    const char* p = first;
    if (p < last && *p == '-') ++p;
    const char* intEnd = skipDigits(p, last);
    const bool hasInt = intEnd != p;
    p = intEnd;
    bool hasFrac = false;
    if (p < last && *p == '.') {
        const char* fracStart = p + 1;
        const char* fracEnd = skipDigits(fracStart, last);
        hasFrac = fracEnd != fracStart;
        p = fracEnd;
    }
    if (!hasInt && !hasFrac) return first;
    return scanExponent(p, last);
}

template <class T>
inline std::from_chars_result parseNullTerminatedFloat(const char* cstr,
                                                       const char* originalFirst,
                                                       const char* scanEnd,
                                                       T& value) noexcept {
    errno = 0;
    char* endPtr = nullptr;
    T parsed{};
    if constexpr (std::is_same_v<T, float>) {
        parsed = ::strtof_l(cstr, &endPtr, nullptr);
    } else {
        parsed = ::strtod_l(cstr, &endPtr, nullptr);
    }
    if (endPtr == cstr) return {originalFirst, std::errc::invalid_argument};
    if (errno == ERANGE && (!std::isfinite(parsed) || parsed == T(0))) {
        return {scanEnd, std::errc::result_out_of_range};
    }
    value = parsed;
    return {scanEnd, std::errc{}};
}

template <class T>
requires std::is_floating_point_v<T>
inline std::from_chars_result fromCharsFloat(const char* first, const char* last,
                                             T& value) noexcept {
    const char* scanEnd = scanDecimalFloat(first, last);
    if (scanEnd == first) return {first, std::errc::invalid_argument};
    const auto len = static_cast<std::size_t>(scanEnd - first);
    if (len < 256u) {
        std::array<char, 256> buf{};
        std::memcpy(buf.data(), first, len);
        buf[len] = '\0';
        return parseNullTerminatedFloat(buf.data(), first, scanEnd, value);
    }
    try {
        std::string copy(first, len);
        return parseNullTerminatedFloat(copy.c_str(), first, scanEnd, value);
    } catch (...) {
        return {first, std::errc::result_out_of_range};
    }
}

inline int formatShortestGeneral(char* buf, std::size_t cap, double value) noexcept {
    for (int prec = 15; prec <= 17; ++prec) {
        const int n = ::snprintf_l(buf, cap, nullptr, "%.*g", prec, value);
        if (n < 0 || static_cast<std::size_t>(n) >= cap) return -1;
        if (prec == 17) return n;
        char* endPtr = nullptr;
        const double roundTrip = ::strtod_l(buf, &endPtr, nullptr);
        if (endPtr == buf + n && roundTrip == value) return n;
    }
    return -1;
}

inline std::to_chars_result copySlice(char* first, char* last, const char* src,
                                      std::size_t len) noexcept {
    if (len > static_cast<std::size_t>(last - first)) {
        return {last, std::errc::value_too_large};
    }
    std::memcpy(first, src, len);
    return {first + len, std::errc{}};
}

inline std::to_chars_result writeFixedSmall(char* p, char* last, const char* digits,
                                            std::size_t dlen, int newDec) noexcept {
    const auto zeros = static_cast<std::size_t>(-newDec);
    if (2u + zeros + dlen > static_cast<std::size_t>(last - p)) {
        return {last, std::errc::value_too_large};
    }
    *p++ = '0';
    *p++ = '.';
    std::memset(p, '0', zeros);
    p += zeros;
    std::memcpy(p, digits, dlen);
    return {p + dlen, std::errc{}};
}

inline std::to_chars_result writeFixedParts(char* first, char* last, bool negative,
                                            const char* digits, std::size_t dlen,
                                            int newDec) noexcept {
    char* p = first;
    if (negative) {
        if (p == last) return {last, std::errc::value_too_large};
        *p++ = '-';
    }
    if (newDec <= 0) return writeFixedSmall(p, last, digits, dlen, newDec);
    const auto split = static_cast<std::size_t>(newDec);
    if (split >= dlen) {
        if (split > static_cast<std::size_t>(last - p)) return {last, std::errc::value_too_large};
        std::memcpy(p, digits, dlen);
        std::memset(p + dlen, '0', split - dlen);
        return {p + split, std::errc{}};
    }
    if (dlen + 1u > static_cast<std::size_t>(last - p)) return {last, std::errc::value_too_large};
    std::memcpy(p, digits, split);
    p[split] = '.';
    std::memcpy(p + split + 1u, digits + split, dlen - split);
    return {p + dlen + 1u, std::errc{}};
}

inline const char* findExpChar(const char* src, const char* end) noexcept {
    for (const char* p = src; p < end; ++p) {
        if (*p == 'e' || *p == 'E') return p;
    }
    return nullptr;
}

inline int extractMantissaDigits(const char* begin, const char* end, char* digits,
                                 std::size_t cap, std::size_t& dlen) noexcept {
    int decPos = -1;
    dlen = 0;
    for (const char* p = begin; p < end; ++p) {
        if (*p == '.') {
            decPos = static_cast<int>(dlen);
        } else if (dlen < cap) {
            digits[dlen++] = *p;
        }
    }
    return decPos < 0 ? static_cast<int>(dlen) : decPos;
}

inline std::to_chars_result expandScientificToFixed(const char* src, std::size_t len,
                                                    char* first, char* last) noexcept {
    const char* const end = src + len;
    const char* const expChar = findExpChar(src, end);
    if (!expChar) return copySlice(first, last, src, len);
    const bool negative = (*src == '-');
    std::array<char, 32> digits{};
    std::size_t dlen = 0;
    const int decPos =
        extractMantissaDigits(negative ? src + 1 : src, expChar, digits.data(), digits.size(), dlen);
    const char* expStart = expChar + 1;
    if (expStart < end && *expStart == '+') ++expStart;
    int exp = 0;
    const auto parsed = std::from_chars(expStart, end, exp);
    if (parsed.ec != std::errc{} || parsed.ptr != end) return {last, std::errc::value_too_large};
    return writeFixedParts(first, last, negative, digits.data(), dlen, decPos + exp);
}

inline std::to_chars_result toCharsFloat(char* first, char* last, double value) noexcept {
    std::array<char, 64> tmp{};
    const int n = formatShortestGeneral(tmp.data(), tmp.size(), value);
    if (n < 0) return {last, std::errc::value_too_large};
    return copySlice(first, last, tmp.data(), static_cast<std::size_t>(n));
}

inline std::to_chars_result toCharsFloat(char* first, char* last, double value,
                                         std::chars_format fmt) noexcept {
    if (fmt != std::chars_format::fixed) return toCharsFloat(first, last, value);
    std::array<char, 64> tmp{};
    const int n = formatShortestGeneral(tmp.data(), tmp.size(), value);
    if (n < 0) return {last, std::errc::value_too_large};
    if (!std::isfinite(value)) return copySlice(first, last, tmp.data(), static_cast<std::size_t>(n));
    return expandScientificToFixed(tmp.data(), static_cast<std::size_t>(n), first, last);
}

inline const char* formatSpecFor(std::chars_format fmt) noexcept {
    if (fmt == std::chars_format::fixed) return "%.*f";
    if (fmt == std::chars_format::scientific) return "%.*e";
    return "%.*g";
}

inline std::to_chars_result toCharsFloat(char* first, char* last, double value,
                                         std::chars_format fmt, int precision) noexcept {
    std::array<char, 512> tmp{};
    const int n = ::snprintf_l(tmp.data(), tmp.size(), nullptr, formatSpecFor(fmt), precision, value);
    if (n < 0 || static_cast<std::size_t>(n) >= tmp.size()) {
        return {last, std::errc::value_too_large};
    }
    return copySlice(first, last, tmp.data(), static_cast<std::size_t>(n));
}

#else

template <class T>
requires std::is_floating_point_v<T>
inline std::from_chars_result fromCharsFloat(const char* first, const char* last,
                                             T& value) noexcept {
    T parsed{};
    const auto res = std::from_chars(first, last, parsed);
    if (res.ec == std::errc{}) value = parsed;
    return res;
}

inline std::to_chars_result toCharsFloat(char* first, char* last, double value) noexcept {
    return std::to_chars(first, last, value);
}

inline std::to_chars_result toCharsFloat(char* first, char* last, double value,
                                         std::chars_format fmt) noexcept {
    return std::to_chars(first, last, value, fmt);
}

inline std::to_chars_result toCharsFloat(char* first, char* last, double value,
                                         std::chars_format fmt, int precision) noexcept {
    return std::to_chars(first, last, value, fmt, precision);
}

#endif

} // namespace nuski::core::detail
