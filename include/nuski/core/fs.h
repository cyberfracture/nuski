// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace nuski::core {

#ifdef _WIN32
using NativeFileHandle = void*;
#else
using NativeFileHandle = int;
#endif

// Durably flushes file data and metadata to stable storage (F_FULLFSYNC on macOS
// with fsync fallback when unsupported, fsync on POSIX, FlushFileBuffers on Windows).
bool syncFileDurable(NativeFileHandle handle, std::string* error = nullptr);

// Durably flushes directory entries (e.g. after atomic rename) to stable storage.
// On Windows/NTFS, AtomicFile::commit(..., true) uses MOVEFILE_WRITE_THROUGH for
// durable rename metadata; standalone fsyncDir validates the directory exists,
// attempts a FILE_FLAG_BACKUP_SEMANTICS flush when permitted, and only ignores
// ERROR_ACCESS_DENIED when NTFS disallows unelevated directory-handle flushes.
bool fsyncDir(const std::filesystem::path& directory, std::string* error = nullptr);

class AtomicFile {
public:
    explicit AtomicFile(std::filesystem::path destination);
    ~AtomicFile();
    AtomicFile(const AtomicFile&) = delete;
    AtomicFile& operator=(const AtomicFile&) = delete;
    AtomicFile(AtomicFile&&) noexcept;
    AtomicFile& operator=(AtomicFile&&) noexcept;

    bool append(std::string_view bytes, std::string* error = nullptr);
    bool commit(bool syncParentDir = false, std::string* error = nullptr);
    void abort() noexcept;
    [[nodiscard]] bool isOpen() const noexcept;

    static bool write(const std::filesystem::path& path, std::string_view bytes,
                      std::string* error = nullptr, bool syncParentDir = false);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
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
