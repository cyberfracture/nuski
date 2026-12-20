// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <filesystem>
#include <string>

namespace nuski::core {

class FileWatcher {
public:
    FileWatcher() = default;
    ~FileWatcher();
    FileWatcher(const FileWatcher&) = delete;
    FileWatcher& operator=(const FileWatcher&) = delete;

    bool watch(const std::filesystem::path& target, std::string* error = nullptr);
    void close() noexcept;
    int fd() const noexcept { return fd_; }
    // Drains pending notifications and reports a change to the watched filename.
    bool poll();

private:
    int fd_ = -1;
#ifdef __APPLE__
    int directoryFd_ = -1;
#endif
#ifdef _WIN32
    void* state_ = nullptr;
#endif
    std::string name_;
};

} // namespace nuski::core
