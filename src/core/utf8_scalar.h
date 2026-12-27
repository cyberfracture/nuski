// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <array>
#include <cstddef>
#include <string_view>

namespace nuski::core::detail {

constexpr bool isSurrogate(char32_t cp) noexcept {
    return cp >= 0xD800 && cp <= 0xDFFF;
}

constexpr std::size_t utf8SequenceSize(unsigned char lead) noexcept {
    if (lead < 0x80) return 1;
    if (lead < 0xC2 || lead > 0xF4) return 0;
    if (lead < 0xE0) return 2;
    return lead < 0xF0 ? 3 : 4;
}

constexpr std::size_t utf8ScalarSize(std::string_view bytes) noexcept {
    if (bytes.empty()) return 0;
    const auto lead = static_cast<unsigned char>(bytes.front());
    const auto size = utf8SequenceSize(lead);
    if (size <= 1) return size;
    if (bytes.size() < size) return 0;
    char32_t cp = lead & (0x7Fu >> size);
    for (std::size_t i = 1; i < size; ++i) {
        const auto byte = static_cast<unsigned char>(bytes[i]);
        if ((byte & 0xC0) != 0x80) return 0;
        cp = (cp << 6) | (byte & 0x3F);
    }
    constexpr std::array minimum{0u, 0u, 0x80u, 0x800u, 0x10000u};
    return cp >= minimum[size] && cp <= 0x10FFFF && !isSurrogate(cp) ? size : 0;
}

} // namespace nuski::core::detail
