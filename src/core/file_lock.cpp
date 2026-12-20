// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "nuski/core/file_lock.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <system_error>
#include <thread>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace nuski::core {
namespace {

#ifdef _WIN32
void reportError(std::string* error, int code) {
    if (error) *error = std::system_category().message(code);
}
#else
void reportError(std::string* error, int code) {
    if (error) *error = std::generic_category().message(code);
}

int openLockFile(const std::filesystem::path& path) {
    int fd = -1;
    do {
        fd = ::open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
    } while (fd < 0 && errno == EINTR);
    return fd;
}
#endif

bool validLockPath(const std::filesystem::path& path, std::string* error) {
    using Path = std::filesystem::path;
    if (!path.empty() && path.native().find(Path::value_type{}) == Path::string_type::npos)
        return true;
    if (error) *error = "Invalid lock path";
    return false;
}

std::chrono::steady_clock::time_point lockDeadline(int timeoutMs) {
    using namespace std::chrono;
    return timeoutMs < 0 ? steady_clock::time_point::max()
                         : steady_clock::now() + milliseconds(timeoutMs);
}

} // namespace

FileLock::FileLock(std::filesystem::path path) : path_(std::move(path)) {}
FileLock::~FileLock() { unlock(); }

#ifdef _WIN32
FileLock::Attempt FileLock::acquire(std::string* error) {
    if (isLocked()) return Attempt::Acquired;
    auto handle = CreateFileW(path_.c_str(), GENERIC_READ | GENERIC_WRITE,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        const auto status = GetLastError();
        if (status == ERROR_SHARING_VIOLATION) return Attempt::Busy;
        reportError(error, static_cast<int>(status));
        return Attempt::Failed;
    }
    OVERLAPPED offset{};
    if (LockFileEx(handle, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &offset)) {
        handle_ = handle;
        return Attempt::Acquired;
    }
    const auto status = GetLastError();
    CloseHandle(handle);
    if (status == ERROR_LOCK_VIOLATION || status == ERROR_SHARING_VIOLATION) return Attempt::Busy;
    reportError(error, static_cast<int>(status));
    return Attempt::Failed;
}

bool FileLock::isLocked() const noexcept { return handle_ != nullptr; }

void FileLock::unlock() noexcept {
    if (!isLocked()) return;
    OVERLAPPED offset{};
    UnlockFileEx(handle_, 0, 1, 0, &offset);
    CloseHandle(handle_);
    handle_ = nullptr;
}
#else
FileLock::Attempt FileLock::acquire(std::string* error) {
    if (isLocked()) return Attempt::Acquired;
    const int fd = openLockFile(path_);
    if (fd < 0) {
        reportError(error, errno);
        return Attempt::Failed;
    }
    int result;
    do { result = ::flock(fd, LOCK_EX | LOCK_NB); } while (result < 0 && errno == EINTR);
    if (result == 0) {
        fd_ = fd;
        return Attempt::Acquired;
    }
    const auto code = errno;
    ::close(fd);
    if (code == EWOULDBLOCK || code == EAGAIN) return Attempt::Busy;
    reportError(error, code);
    return Attempt::Failed;
}

bool FileLock::isLocked() const noexcept { return fd_ >= 0; }

void FileLock::unlock() noexcept {
    if (!isLocked()) return;
    ::close(fd_);
    fd_ = -1;
}
#endif

bool FileLock::tryLock(std::string* error) { return lock(0, error); }

bool FileLock::lock(int timeoutMs, std::string* error) {
    using namespace std::chrono;
    if (error) error->clear();
    if (!validLockPath(path_, error)) return false;
    const auto deadline = lockDeadline(timeoutMs);
    for (;;) {
        const auto result = acquire(error);
        if (result != Attempt::Busy) return result == Attempt::Acquired;
        const auto now = steady_clock::now();
        if (now >= deadline) break;
        std::this_thread::sleep_until(std::min(deadline, now + milliseconds(5)));
    }
    if (error) *error = "File lock is busy";
    return false;
}

} // namespace nuski::core
