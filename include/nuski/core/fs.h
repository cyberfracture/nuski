#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace nuski::core {

class AtomicFile {
public:
    static bool write(const std::filesystem::path& path, std::string_view bytes,
                      std::string* error = nullptr);
};

class StandardPaths {
public:
    static std::filesystem::path homeDir();
    static std::filesystem::path configDir();
    static std::filesystem::path cacheDir();
    // Returns the standard runtime location. It may need to be created by the caller.
    static std::filesystem::path runtimeDir();
    static std::optional<std::filesystem::path> findExecutable(const std::filesystem::path& name);
};

std::string sha256(std::string_view bytes);
std::string uuidV4();

} // namespace nuski::core
