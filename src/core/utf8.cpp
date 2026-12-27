// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/core/unicode_norm.h>
#include "utf8_scalar.h"

#include <algorithm>
#include <stdexcept>

namespace nuski::core {

bool isValidUtf8(std::string_view text) noexcept {
    while (!text.empty()) {
        const auto size = detail::utf8ScalarSize(text);
        if (size == 0) return false;
        text.remove_prefix(size);
    }
    return true;
}

std::string truncateUtf8Bytes(std::string_view text, std::size_t maxBytes) {
    auto end = std::min(maxBytes, text.size());
    while (end > 0 && end < text.size() &&
           (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80) {
        --end;
    }
    const auto prefix = text.substr(0, end);
    if (!isValidUtf8(prefix)) throw std::invalid_argument("Invalid UTF-8 input");
    return std::string(prefix);
}

} // namespace nuski::core
