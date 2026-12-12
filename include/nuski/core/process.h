#pragma once

#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace nuski::core {

class Process {
public:
    // Arguments and environment overrides use UTF-8 on Windows.
    // A null value removes the inherited variable.
    using Arguments = std::vector<std::string>;
    using Environment = std::map<std::string, std::optional<std::string>>;

    static bool spawnDetached(const std::filesystem::path& executable, const Arguments& arguments = {},
                              const Environment& environment = {}, std::string* error = nullptr);
    // Returns the exit status (128 + signal on POSIX), or no value on a launch/wait failure.
    static std::optional<int> run(const std::filesystem::path& executable,
                                  const Arguments& arguments = {}, const Environment& environment = {},
                                  std::string* error = nullptr);
};

} // namespace nuski::core
