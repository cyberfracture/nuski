// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/core/cli.h>

#include <stdexcept>
#include <utility>

namespace nuski {
namespace {

std::string_view consume(std::span<const std::string_view>& args) {
    const auto arg = args.front();
    args = args.subspan(1);
    return arg;
}

} // namespace

bool CliResult::has(std::string_view name) const {
    return options_.contains(name);
}

std::optional<std::string_view> CliResult::value(std::string_view name) const {
    const auto it = options_.find(name);
    if (it == options_.end() || !it->second) {
        return std::nullopt;
    }
    return *it->second;
}

CliParser::CliParser() {
    addFlag("help");
    addFlag("version");
}

void CliParser::addFlag(std::string name) { add(std::move(name), Kind::Flag); }

void CliParser::addOption(std::string name) { add(std::move(name), Kind::Value); }

void CliParser::add(std::string name, Kind kind) {
    if (name.empty() || name.front() == '-' || name.find_first_of("= \t\r\n") != std::string::npos) {
        throw std::invalid_argument("Invalid long option name: " + name);
    }
    if (!options_.emplace(name, kind).second) {
        throw std::invalid_argument("Duplicate long option: --" + name);
    }
}

void CliParser::parseLongOption(std::span<const std::string_view>& args, CliResult& result) const {
    const auto arg = consume(args).substr(2);
    const auto equals = arg.find('=');
    const std::string name(arg.substr(0, equals));
    const bool joined = equals != std::string_view::npos;
    const auto option = options_.find(name);
    if (option == options_.end()) {
        result.error = "Unknown option: --" + name;
        return;
    }
    if (option->second == Kind::Flag) {
        if (joined) {
            result.error = "Flag takes no value: --" + name;
        } else {
            result.options_.insert_or_assign(name, std::nullopt);
        }
        return;
    }
    if (!joined && (args.empty() || args.front().starts_with("--"))) {
        result.error = "Missing value for --" + name;
        return;
    }
    result.options_.insert_or_assign(name, std::string(joined ? arg.substr(equals + 1) : consume(args)));
}

CliResult CliParser::parse(std::span<const std::string_view> args) const {
    CliResult result;
    while (!args.empty()) {
        if (args.front() == "--") {
            args = args.subspan(1);
            break;
        }
        if (args.front().starts_with("--")) {
            parseLongOption(args, result);
            if (!result) {
                return result;
            }
        } else {
            result.positionals.emplace_back(consume(args));
        }
    }
    result.positionals.insert(result.positionals.end(), args.begin(), args.end());
    return result;
}

CliResult CliParser::parse(int argc, const char* const* argv) const {
    std::vector<std::string_view> args;
    for (int index = 1; index < argc; ++index) {
        args.emplace_back(argv[index]);
    }
    return parse(args);
}

} // namespace nuski
