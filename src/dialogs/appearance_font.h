// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/core/unicode_norm.h>

#include <filesystem>
#include <string>
#include <string_view>

namespace nuski::appearance::detail {

inline std::filesystem::path fontPath(std::string_view text) {
    if (text.empty() || text.size() > 4096 || text.find('\0') != text.npos || !core::isValidUtf8(text))
        return {};
    return std::filesystem::path(std::u8string(text.begin(), text.end()));
}

inline std::string fontName(std::string_view text) {
    const auto name = fontPath(text).stem().u8string();
    return std::string(name.begin(), name.end());
}

inline bool validFontFile(const std::filesystem::path& path) {
    if (!path.is_absolute()) return false;
    auto extension = path.extension().u8string();
    for (auto& c : extension) {
        if (c >= u8'A' && c <= u8'Z') c += u8'a' - u8'A';
    }
    if (extension != u8".ttf") return false;
    std::error_code error;
    return std::filesystem::is_regular_file(path, error) &&
           std::filesystem::file_size(path, error) <= 64 * 1024 * 1024 && !error;
}

} // namespace nuski::appearance::detail
