// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <cstddef>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace nuski::core {

// Arguments and environment overrides use UTF-8 on Windows.
// A null value removes the inherited variable.
using Arguments = std::vector<std::string>;
using Environment = std::map<std::string, std::optional<std::string>>;

struct ProcessSpec {
    std::filesystem::path executable;
    Arguments arguments;
    Environment environment;
    std::filesystem::path workingDirectory;
    std::string stdinData;
    int timeoutMs = -1;
    std::size_t maxOutputBytes = 16 * 1024 * 1024;
};

struct ProcessOutput {
    int exitCode = -1;
    std::string stdoutData;
    std::string stderrData;
    bool timedOut = false;
};

class Process {
public:
    using Arguments = nuski::core::Arguments;
    using Environment = nuski::core::Environment;

    static bool spawnDetached(const std::filesystem::path& executable, const Arguments& arguments = {},
                              const Environment& environment = {}, std::string* error = nullptr);
    // Returns the exit status (128 + signal on POSIX), or no value on a launch/wait failure.
    static std::optional<int> run(const std::filesystem::path& executable,
                                  const Arguments& arguments = {}, const Environment& environment = {},
                                  std::string* error = nullptr);
    static std::optional<ProcessOutput> exec(const ProcessSpec& spec, std::string* error = nullptr);
};

} // namespace nuski::core
