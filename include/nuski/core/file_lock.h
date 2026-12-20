// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <filesystem>
#include <string>

namespace nuski::core {

class FileLock {
public:
    explicit FileLock(std::filesystem::path path);
    ~FileLock();
    FileLock(const FileLock&) = delete;
    FileLock& operator=(const FileLock&) = delete;

    bool tryLock(std::string* error = nullptr);
    // Zero attempts once. Negative values wait indefinitely.
    bool lock(int timeoutMs = -1, std::string* error = nullptr);
    void unlock() noexcept;
    bool isLocked() const noexcept;

private:
    enum class Attempt { Acquired, Busy, Failed };
    Attempt acquire(std::string* error);

    std::filesystem::path path_;
#ifdef _WIN32
    void* handle_ = nullptr;
#else
    int fd_ = -1;
#endif
};

} // namespace nuski::core
