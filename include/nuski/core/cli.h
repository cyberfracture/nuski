// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace nuski {

class CliParser;

class CliResult {
public:
    [[nodiscard]] explicit operator bool() const noexcept { return error.empty(); }
    [[nodiscard]] bool has(std::string_view name) const;
    [[nodiscard]] std::optional<std::string_view> value(std::string_view name) const;
    [[nodiscard]] bool helpRequested() const { return has("help"); }
    [[nodiscard]] bool versionRequested() const { return has("version"); }

    std::vector<std::string> positionals;
    std::string error;

private:
    friend class CliParser;
    std::map<std::string, std::optional<std::string>, std::less<>> options_;
};

class CliParser {
public:
    CliParser();

    // Register bare names such as "output". Repeated options use the last value.
    void addFlag(std::string name);
    void addOption(std::string name);

    // The span contains arguments only. The argc/argv overload skips argv[0].
    [[nodiscard]] CliResult parse(std::span<const std::string_view> args) const;
    [[nodiscard]] CliResult parse(int argc, const char* const* argv) const;

private:
    enum class Kind { Flag, Value };

    void add(std::string name, Kind kind);
    void parseLongOption(std::span<const std::string_view>& args, CliResult& result) const;

    std::map<std::string, Kind, std::less<>> options_;
};

} // namespace nuski
