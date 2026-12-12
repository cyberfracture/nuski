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
    std::string name_;
};

} // namespace nuski::core
