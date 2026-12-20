// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace nuski::core {

struct Url {
    struct QueryParam {
        std::string key;
        std::optional<std::string> value;
        bool operator==(const QueryParam&) const = default;
    };

    std::string scheme;
    bool hasAuthority = false;
    std::optional<std::string> userinfo;
    std::string host;
    std::optional<std::string> port;
    std::string path;
    std::optional<std::string> query;
    std::optional<std::string> fragment;

    // Components retain their escaped spelling, including brackets around IP literals.
    static std::optional<Url> parse(std::string_view text);
    std::string toString() const;
    Url resolve(const Url& reference) const;

    static std::string percentEncode(std::string_view bytes, std::string_view extraSafe = {});
    static std::optional<std::string> percentDecode(std::string_view bytes);
    // Query parameters use URI encoding, with '+' treated as a literal plus.
    std::vector<QueryParam> queryParams() const;
    void setQueryParams(const std::vector<QueryParam>& params);
    void removeQueryParam(std::string_view key);

    static std::optional<Url> fromLocalPath(const std::filesystem::path& path);
    std::optional<std::filesystem::path> toLocalPath() const;
};

} // namespace nuski::core
