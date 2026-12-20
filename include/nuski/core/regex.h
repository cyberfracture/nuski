// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace nuski::core {

class Regex {
public:
    // Matches bytes, with ASCII character classes and case folding.
    static std::optional<Regex> compile(std::string_view pattern, bool caseInsensitive = false,
                                        std::string* error = nullptr);
    bool match(std::string_view text) const;
    bool search(std::string_view text) const;

private:
    struct Program;
    explicit Regex(std::shared_ptr<const Program> program);
    std::shared_ptr<const Program> program_;
};

class Glob {
public:
    // Matches the whole string. '*' spans any number of bytes, and '?' spans one.
    static bool match(std::string_view pattern, std::string_view text, bool caseInsensitive = false);
};

} // namespace nuski::core
