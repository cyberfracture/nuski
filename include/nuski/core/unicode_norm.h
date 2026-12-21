// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace nuski::core {

bool isValidUtf8(std::string_view text) noexcept;

// Unicode normalization and case mapping. These functions throw std::invalid_argument
// when the input is not well-formed UTF-8.
std::string normalizeNfc(std::string_view text);
std::string normalizeNfkc(std::string_view text);
std::string caseFold(std::string_view text);
std::string toLower(std::string_view text);

bool isLetterOrNumber(char32_t codepoint) noexcept;

// Returns the longest well-formed UTF-8 prefix of text whose length is at most maxBytes.
// Throws std::invalid_argument if that candidate prefix is malformed due to invalid input.
std::string truncateUtf8Bytes(std::string_view text, std::size_t maxBytes);

} // namespace nuski::core
