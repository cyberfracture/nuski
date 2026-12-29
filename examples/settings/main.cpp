// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "document_window.h"

#include <nuski/core/cli.h>
#include <nuski/core/version.h>

#include <filesystem>
#include <iostream>
#include <optional>
#include <utility>

namespace {

using namespace nuski;

struct CliConfig {
    bool headlessAudit{};
    bool exitEarly{};
    int exitCode{};
    std::optional<std::filesystem::path> profileDir;
};

bool parseProfileDirOption(const CliResult& result, CliConfig& config) {
    const auto dir = result.value("profile-dir");
    if (!dir) return true;
    std::filesystem::path path(*dir);
    if (path.empty() || !path.is_absolute()) {
        std::cerr << "--profile-dir requires an absolute directory path\n";
        config.exitEarly = true;
        config.exitCode = 2;
        return false;
    }
    config.profileDir = std::move(path);
    return true;
}

CliConfig parseCli(int argc, char** argv) {
    CliConfig config;
    CliParser parser;
    parser.addFlag("headless-audit");
    parser.addOption("profile-dir");
    const auto result = parser.parse(argc, argv);
    if (!result) {
        std::cerr << result.error << '\n';
        config.exitEarly = true;
        config.exitCode = 2;
        return config;
    }
    if (!result.positionals.empty()) {
        std::cerr << "Unexpected argument: " << result.positionals.front() << '\n';
        config.exitEarly = true;
        config.exitCode = 2;
        return config;
    }
    if (result.versionRequested()) {
        std::cout << "nuski_settings " << nuski::core::versionString() << '\n';
        config.exitEarly = true;
        return config;
    }
    if (result.helpRequested()) {
        std::cout << "Usage: nuski_settings [--headless-audit] [--profile-dir <abs-dir>]\n";
        config.exitEarly = true;
        return config;
    }
    config.headlessAudit = result.has("headless-audit");
    parseProfileDirOption(result, config);
    return config;
}

settings::SettingsStore makeStore(const CliConfig& config) {
    if (config.headlessAudit) return settings::SettingsStore::inMemory();
    if (config.profileDir) return settings::SettingsStore(*config.profileDir);
    return settings::SettingsStore();
}

settings::WindowStateStore makeWindowStateStore(const CliConfig& config) {
    if (config.headlessAudit) return settings::WindowStateStore::inMemory();
    if (config.profileDir) return settings::WindowStateStore(*config.profileDir);
    return settings::WindowStateStore();
}

settings::DocumentStore makeDocumentStore(const CliConfig& config) {
    if (config.headlessAudit) return settings::DocumentStore::inMemory();
    return settings::DocumentStore();
}

} // namespace

int main(int argc, char** argv) {
    const auto cli = parseCli(argc, argv);
    if (cli.exitEarly) return cli.exitCode;
    return nuski::settings::WorkspaceApp{
        makeStore(cli), makeWindowStateStore(cli), makeDocumentStore(cli)}
        .run(cli.headlessAudit);
}
