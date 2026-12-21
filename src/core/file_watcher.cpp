// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "nuski/core/file_watcher.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>
#include <system_error>
#include <type_traits>

#ifdef __linux__
#include <array>
#include <cerrno>
#include <sys/inotify.h>
#include <unistd.h>
#elif defined(__APPLE__)
#include <cerrno>
#include <fcntl.h>
#include <sys/event.h>
#include <sys/stat.h>
#include <unistd.h>
#elif defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <array>
#include <memory>
#include <windows.h>
#endif

namespace nuski::core {
namespace {

#if defined(__linux__) || defined(__APPLE__) || defined(_WIN32)
using Path = std::filesystem::path;

Path normalizeTarget(const Path& target, std::string* error) {
    if (error) error->clear();
    if (!target.has_filename()) {
        if (error) *error = "A target filename is required";
        return {};
    }
    std::error_code ec;
    auto absolute = std::filesystem::absolute(target, ec);
    if (ec && error) *error = ec.message();
    return absolute;
}
#endif

#ifdef __linux__
constexpr auto changes =
    IN_MODIFY | IN_MOVED_TO | IN_CLOSE_WRITE | IN_CREATE | IN_DELETE | IN_MOVED_FROM;
constexpr auto parentEvents = IN_DELETE_SELF | IN_MOVE_SELF | IN_IGNORED | IN_UNMOUNT;
constexpr auto watchMask = changes | IN_DELETE_SELF | IN_MOVE_SELF | IN_ONLYDIR;

struct WatchState {
    int wd = -1;
};

struct LinuxScan {
    bool found = false;
    bool reattach = false;
    bool ignored = false;
};

void scanEvents(std::string_view bytes, int wd, std::string_view name, LinuxScan& scan) {
    while (bytes.size() >= sizeof(inotify_event)) {
        inotify_event event{};
        std::memcpy(&event, bytes.data(), sizeof(event));
        bytes.remove_prefix(sizeof(event));
        if (event.len > bytes.size()) break;
        auto eventName = bytes.substr(0, event.len);
        bytes.remove_prefix(event.len);
        if ((event.mask & IN_Q_OVERFLOW) != 0) scan.found = true;
        // Removing the old watch queues IN_IGNORED even after a successful rebind.
        if (event.wd != wd) continue;
        eventName = eventName.substr(0, eventName.find('\0'));
        if ((event.mask & parentEvents) != 0) {
            scan.found = true;
            scan.reattach = true;
            scan.ignored |= (event.mask & IN_IGNORED) != 0;
        } else if ((event.mask & changes) != 0 && eventName == name) {
            scan.found = true;
        }
    }
}

LinuxScan drainLinuxEvents(int fd, int wd, std::string_view name) {
    LinuxScan scan;
    std::array<char, 4096> buffer{};
    for (;;) {
        const auto size = ::read(fd, buffer.data(), buffer.size());
        if (size < 0 && errno == EINTR) continue;
        if (size <= 0) return scan;
        scanEvents(std::string_view(buffer.data(), static_cast<std::size_t>(size)), wd, name, scan);
    }
}
#elif defined(__APPLE__)
constexpr unsigned notes = NOTE_WRITE | NOTE_RENAME | NOTE_DELETE | NOTE_EXTEND | NOTE_ATTRIB;

struct FileMeta {
    bool exists = false;
    dev_t dev = 0;
    ino_t ino = 0;
    off_t size = 0;
    std::int64_t mtimeSec = 0;
    std::int64_t mtimeNsec = 0;
};

struct WatchState {
    int fileFd = -1;
    FileMeta meta;
};

bool sameFileMeta(const FileMeta& a, const FileMeta& b) noexcept {
    return a.exists == b.exists && a.dev == b.dev && a.ino == b.ino &&
           a.size == b.size && a.mtimeSec == b.mtimeSec && a.mtimeNsec == b.mtimeNsec;
}

bool sameFileIdentity(const FileMeta& a, const FileMeta& b) noexcept {
    return a.exists == b.exists && (!a.exists || (a.dev == b.dev && a.ino == b.ino));
}

FileMeta statFileMeta(const std::filesystem::path& path) noexcept {
    struct stat info{};
    if (::lstat(path.c_str(), &info) != 0) return {};
    return {true, info.st_dev, info.st_ino, info.st_size,
            static_cast<std::int64_t>(info.st_mtimespec.tv_sec),
            static_cast<std::int64_t>(info.st_mtimespec.tv_nsec)};
}

int openEvtonly(const std::filesystem::path& path) noexcept {
    int fd = -1;
    do { fd = ::open(path.c_str(), O_EVTONLY | O_CLOEXEC); } while (fd < 0 && errno == EINTR);
    return fd;
}

bool registerVnode(int kq, int targetFd) noexcept {
    struct kevent change{};
    EV_SET(&change, targetFd, EVFILT_VNODE, EV_ADD | EV_CLEAR, notes, 0, nullptr);
    int rc = 0;
    do { rc = ::kevent(kq, &change, 1, nullptr, 0, nullptr); } while (rc < 0 && errno == EINTR);
    return rc == 0;
}

void attachAppleFile(int kq, const Path& target, WatchState& info) noexcept {
    if (info.fileFd >= 0) {
        ::close(info.fileFd);
        info.fileFd = -1;
    }
    const int fileFd = openEvtonly(target);
    if (fileFd < 0) return;
    if (registerVnode(kq, fileFd)) {
        info.fileFd = fileFd;
    } else {
        ::close(fileFd);
    }
}

struct AppleDrain {
    bool fileEvent = false;
    bool dirEvent = false;
};

void classifyAppleEvent(const struct kevent& event, int dirFd, int fileFd,
                        AppleDrain& result) noexcept {
    if (event.filter != EVFILT_VNODE || (event.fflags & notes) == 0) return;
    if (fileFd >= 0 && event.ident == static_cast<std::uintptr_t>(fileFd)) {
        result.fileEvent = true;
    }
    if (event.ident == static_cast<std::uintptr_t>(dirFd)) {
        result.dirEvent = true;
    }
}

AppleDrain drainAppleKqueue(int kq, int dirFd, int fileFd) noexcept {
    AppleDrain result;
    const timespec timeout{};
    for (;;) {
        struct kevent events[8]{};
        const int count = ::kevent(kq, nullptr, 0, events, 8, &timeout);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) return result;
        for (int i = 0; i < count; ++i) {
            classifyAppleEvent(events[i], dirFd, fileFd, result);
        }
    }
}
#elif defined(_WIN32)
constexpr auto directoryChanges = FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME |
                                  FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_SIZE;

struct WindowsWatch {
    HANDLE directory = nullptr;
    HANDLE event = nullptr;
    OVERLAPPED overlapped{};
    alignas(DWORD) std::array<unsigned char, 8192> bytes{};
    Path parent;
    std::wstring name;
    bool pending = false;
};

void windowsError(std::string* error, DWORD code = GetLastError()) {
    if (error) *error = std::system_category().message(static_cast<int>(code));
}

bool validHandle(HANDLE handle) noexcept {
    return handle != nullptr && handle != INVALID_HANDLE_VALUE;
}

void destroyWindowsWatch(WindowsWatch* watch) noexcept {
    if (!watch) return;
    if (watch->pending && validHandle(watch->directory)) {
        CancelIoEx(watch->directory, &watch->overlapped);
        DWORD count = 0;
        GetOverlappedResult(watch->directory, &watch->overlapped, &count, TRUE);
    }
    if (validHandle(watch->event)) CloseHandle(watch->event);
    if (validHandle(watch->directory)) CloseHandle(watch->directory);
    delete watch;
}

bool openDirectory(WindowsWatch& watch, std::string* error) {
    if (validHandle(watch.directory)) return true;
    watch.directory = CreateFileW(watch.parent.c_str(), FILE_LIST_DIRECTORY,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, nullptr);
    if (validHandle(watch.directory)) return true;
    windowsError(error);
    return false;
}

void detachDirectory(WindowsWatch& watch) noexcept {
    CloseHandle(watch.directory);
    watch.directory = nullptr;
}

bool issueWindowsWatch(WindowsWatch& watch, std::string* error) {
    if (watch.pending) return true;
    if (!openDirectory(watch, error)) return false;
    watch.overlapped = {};
    watch.overlapped.hEvent = watch.event;
    ResetEvent(watch.event);
    const auto size = static_cast<DWORD>(watch.bytes.size());
    if (ReadDirectoryChangesW(watch.directory, watch.bytes.data(), size, FALSE, directoryChanges,
                              nullptr, &watch.overlapped, nullptr) ||
        GetLastError() == ERROR_IO_PENDING) {
        watch.pending = true;
        return true;
    }
    windowsError(error);
    detachDirectory(watch);
    return false;
}

bool sameWindowsName(const unsigned char* bytes, DWORD size, const std::wstring& name) {
    if (size != name.size() * sizeof(wchar_t)) return false;
    std::wstring candidate(name.size(), L'\0');
    std::memcpy(candidate.data(), bytes, size);
    const auto length = static_cast<int>(name.size());
    return CompareStringOrdinal(candidate.data(), length, name.data(), length, TRUE) == CSTR_EQUAL;
}

bool windowsNotificationChanged(const unsigned char* bytes, DWORD count, const std::wstring& name) {
    constexpr DWORD headerBytes = static_cast<DWORD>(offsetof(FILE_NOTIFY_INFORMATION, FileName));
    DWORD offset = 0;
    while (count - offset >= headerBytes) {
        // Packed records can start immediately after an odd-length UTF-16 name.
        // Only the start of the ReadDirectoryChangesW buffer is DWORD-aligned.
        FILE_NOTIFY_INFORMATION info{};
        std::memcpy(&info, bytes + offset, headerBytes);
        if (info.FileNameLength > count - offset - headerBytes) break;
        if (sameWindowsName(bytes + offset + headerBytes, info.FileNameLength, name)) return true;
        if (info.NextEntryOffset < headerBytes + info.FileNameLength || info.NextEntryOffset > count - offset)
            break;
        offset += info.NextEntryOffset;
    }
    return false;
}

bool completeWindowsWatch(WindowsWatch& watch, bool& found) {
    DWORD count = 0;
    if (GetOverlappedResult(watch.directory, &watch.overlapped, &count, FALSE)) {
        found |= count == 0 || windowsNotificationChanged(watch.bytes.data(), count, watch.name);
    } else {
        const DWORD code = GetLastError();
        if (code == ERROR_IO_INCOMPLETE) return false;
        if (code != ERROR_NOTIFY_ENUM_DIR) {
            watch.pending = false;
            detachDirectory(watch);
            return false;
        }
        found = true;
    }
    watch.pending = false;
    return issueWindowsWatch(watch, nullptr);
}
#endif

#if defined(__linux__) || defined(__APPLE__)
// Keep the private POSIX state and absolute target together in name_ without
// changing FileWatcher's layout. Copy the fixed header to avoid alignment assumptions.
static_assert(std::is_trivially_copyable_v<WatchState>);

void saveState(std::string& storage, const WatchState& state) noexcept {
    std::memcpy(storage.data(), &state, sizeof(state));
}

WatchState loadState(const std::string& storage) noexcept {
    WatchState state;
    std::memcpy(&state, storage.data(), sizeof(state));
    return state;
}

void initState(std::string& storage, const Path& target) {
    storage.resize(sizeof(WatchState));
    saveState(storage, WatchState{});
    storage += target.native();
}

std::string_view watchTarget(const std::string& storage) noexcept {
    return std::string_view(storage).substr(sizeof(WatchState));
}
#endif

} // namespace

FileWatcher::~FileWatcher() { close(); }

#ifdef __linux__
bool FileWatcher::watch(const Path& target, std::string* error) {
    close();
    const auto path = normalizeTarget(target, error);
    if (path.empty()) return false;
    initState(name_, path);
    fd_ = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    const int wd = fd_ >= 0 ? inotify_add_watch(fd_, path.parent_path().c_str(), watchMask) : -1;
    if (wd >= 0) {
        saveState(name_, WatchState{wd});
        return true;
    }
    const int code = errno;
    close();
    if (error) *error = std::generic_category().message(code);
    return false;
}

void FileWatcher::close() noexcept {
    if (fd_ >= 0) ::close(fd_);
    fd_ = -1;
    name_.clear();
}

bool FileWatcher::poll() {
    if (fd_ < 0) return false;
    auto state = loadState(name_);
    const auto target = watchTarget(name_);
    const auto name = target.substr(target.rfind('/') + 1);
    const auto scan = drainLinuxEvents(fd_, state.wd, name);
    if (state.wd >= 0 && !scan.reattach) return scan.found;
    const auto parent = Path(target).parent_path();
    if (state.wd >= 0 && !scan.ignored) (void)inotify_rm_watch(fd_, state.wd);
    state.wd = inotify_add_watch(fd_, parent.c_str(), watchMask);
    saveState(name_, state);
    // Changes may have been missed while the directory was absent.
    return scan.found || state.wd >= 0;
}
#elif defined(__APPLE__)
bool FileWatcher::watch(const Path& target, std::string* error) {
    close();
    const auto path = normalizeTarget(target, error);
    if (path.empty()) return false;
    initState(name_, path);
    directoryFd_ = openEvtonly(path.parent_path());
    fd_ = directoryFd_ >= 0 ? ::kqueue() : -1;
    if (fd_ >= 0 && ::fcntl(fd_, F_SETFD, FD_CLOEXEC) == 0 && registerVnode(fd_, directoryFd_)) {
        WatchState state{-1, statFileMeta(path)};
        attachAppleFile(fd_, path, state);
        saveState(name_, state);
        return true;
    }
    const int code = errno;
    close();
    if (error) *error = std::generic_category().message(code);
    return false;
}

void FileWatcher::close() noexcept {
    if (fd_ >= 0) {
        const auto state = loadState(name_);
        if (state.fileFd >= 0) ::close(state.fileFd);
        ::close(fd_);
    }
    if (directoryFd_ >= 0) ::close(directoryFd_);
    fd_ = -1;
    directoryFd_ = -1;
    name_.clear();
}

bool FileWatcher::poll() {
    if (fd_ < 0) return false;
    auto state = loadState(name_);
    const auto drained = drainAppleKqueue(fd_, directoryFd_, state.fileFd);
    if (!drained.fileEvent && !drained.dirEvent) return false;
    const Path target(watchTarget(name_));
    const auto next = statFileMeta(target);
    const bool metaChanged = !sameFileMeta(state.meta, next);
    if (!sameFileIdentity(state.meta, next) || (next.exists && state.fileFd < 0))
        attachAppleFile(fd_, target, state);
    state.meta = next;
    saveState(name_, state);
    return drained.fileEvent || metaChanged;
}
#elif defined(_WIN32)
bool FileWatcher::watch(const Path& target, std::string* error) {
    close();
    const auto path = normalizeTarget(target, error);
    if (path.empty()) return false;
    auto watch = std::make_unique<WindowsWatch>();
    watch->name = path.filename().native();
    watch->parent = path.parent_path();
    watch->event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!watch->event) {
        windowsError(error);
    } else if (issueWindowsWatch(*watch, error)) {
        state_ = watch.release();
        return true;
    }
    destroyWindowsWatch(watch.release());
    return false;
}

void FileWatcher::close() noexcept {
    destroyWindowsWatch(static_cast<WindowsWatch*>(state_));
    state_ = nullptr;
    fd_ = -1;
    name_.clear();
}

bool FileWatcher::poll() {
    auto* watch = static_cast<WindowsWatch*>(state_);
    if (!watch) return false;
    bool found = !watch->pending;
    if (!issueWindowsWatch(*watch, nullptr)) return false;
    while (WaitForSingleObject(watch->event, 0) == WAIT_OBJECT_0) {
        if (!completeWindowsWatch(*watch, found)) break;
    }
    return found;
}
#else
bool FileWatcher::watch(const std::filesystem::path&, std::string* error) {
    if (error) *error = "File watching is unavailable on this platform";
    return false;
}

void FileWatcher::close() noexcept {}
bool FileWatcher::poll() { return false; }
#endif

} // namespace nuski::core
