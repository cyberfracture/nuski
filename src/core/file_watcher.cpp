#include "nuski/core/file_watcher.h"

#include <cstddef>
#include <cstring>
#include <string_view>

#ifdef __linux__
#include <array>
#include <cerrno>
#include <sys/inotify.h>
#include <unistd.h>
#elif defined(__APPLE__)
#include <cerrno>
#include <fcntl.h>
#include <sys/event.h>
#include <unistd.h>
#elif defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <memory>
#include <system_error>
#include <vector>
#include <windows.h>
#endif

namespace nuski::core {
namespace {

#ifdef __linux__
constexpr auto changes = IN_MOVED_TO | IN_CLOSE_WRITE | IN_CREATE | IN_DELETE | IN_MOVED_FROM;

bool changed(std::string_view bytes, const std::string& name) {
    bool found = false;
    while (bytes.size() >= sizeof(inotify_event)) {
        inotify_event event{};
        std::memcpy(&event, bytes.data(), sizeof(event));
        bytes.remove_prefix(sizeof(event));
        if (event.len > bytes.size()) break;
        auto eventName = bytes.substr(0, event.len);
        eventName = eventName.substr(0, eventName.find('\0'));
        if ((event.mask & IN_Q_OVERFLOW) || ((event.mask & changes) && eventName == name))
            found = true;
        bytes.remove_prefix(event.len);
    }
    return found;
}
#elif defined(__APPLE__)
constexpr unsigned notes = NOTE_WRITE | NOTE_RENAME | NOTE_DELETE | NOTE_EXTEND;
#elif defined(_WIN32)
constexpr auto directoryChanges = FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME |
                                  FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_SIZE;

struct WindowsWatch {
    HANDLE directory = nullptr;
    HANDLE event = nullptr;
    OVERLAPPED overlapped{};
    std::vector<unsigned char> bytes{8192};
    std::wstring name;
    bool pending = false;
};

void windowsError(std::string* error, DWORD code = GetLastError()) {
    if (error) *error = std::system_category().message(static_cast<int>(code));
}

void destroyWindowsWatch(WindowsWatch* watch) noexcept {
    if (!watch) return;
    if (watch->pending) {
        CancelIoEx(watch->directory, &watch->overlapped);
        DWORD count = 0;
        GetOverlappedResult(watch->directory, &watch->overlapped, &count, TRUE);
    }
    if (watch->event) CloseHandle(watch->event);
    if (watch->directory) CloseHandle(watch->directory);
    delete watch;
}

bool issueWindowsWatch(WindowsWatch& watch, std::string* error) {
    if (watch.pending) return true;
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
    return false;
}

bool sameWindowsName(const FILE_NOTIFY_INFORMATION& info, const std::wstring& name) {
    const auto length = static_cast<int>(info.FileNameLength / sizeof(wchar_t));
    return CompareStringOrdinal(info.FileName, length, name.c_str(), -1, TRUE) == CSTR_EQUAL;
}

bool windowsNotificationChanged(const unsigned char* bytes, DWORD count, const std::wstring& name) {
    bool found = false;
    DWORD offset = 0;
    while (count - offset >= sizeof(FILE_NOTIFY_INFORMATION)) {
        const auto* info = reinterpret_cast<const FILE_NOTIFY_INFORMATION*>(bytes + offset);
        const auto available = count - offset - offsetof(FILE_NOTIFY_INFORMATION, FileName);
        if (info->FileNameLength > available) break;
        found |= sameWindowsName(*info, name);
        if (info->NextEntryOffset == 0) break;
        if (info->NextEntryOffset > count - offset) break;
        offset += info->NextEntryOffset;
    }
    return found;
}
#endif

} // namespace

FileWatcher::~FileWatcher() { close(); }

#ifdef __linux__
bool FileWatcher::watch(const std::filesystem::path& target, std::string* error) {
    close();
    if (error) error->clear();
    name_ = target.filename().native();
    if (name_.empty()) {
        if (error) *error = "A target filename is required";
        return false;
    }
    auto parent = target.parent_path();
    if (parent.empty()) parent = ".";
    fd_ = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (fd_ >= 0 && inotify_add_watch(fd_, parent.c_str(), changes | IN_ONLYDIR) >= 0) return true;
    const int code = errno;
    close();
    if (error) *error = std::strerror(code);
    return false;
}

void FileWatcher::close() noexcept {
    if (fd_ >= 0) ::close(fd_);
    fd_ = -1;
    name_.clear();
}

bool FileWatcher::poll() {
    if (fd_ < 0) return false;
    bool found = false;
    std::array<char, 4096> buffer{};
    for (;;) {
        const auto size = ::read(fd_, buffer.data(), buffer.size());
        if (size < 0 && errno == EINTR) continue;
        if (size <= 0) return found;
        if (changed(std::string_view(buffer.data(), static_cast<std::size_t>(size)), name_))
            found = true;
    }
}
#elif defined(__APPLE__)
bool FileWatcher::watch(const std::filesystem::path& target, std::string* error) {
    close();
    if (error) error->clear();
    name_ = target.filename().native();
    if (name_.empty()) {
        if (error) *error = "A target filename is required";
        return false;
    }
    auto parent = target.parent_path();
    if (parent.empty()) parent = ".";
    directoryFd_ = ::open(parent.c_str(), O_EVTONLY | O_CLOEXEC);
    fd_ = directoryFd_ >= 0 ? ::kqueue() : -1;
    if (fd_ >= 0) {
        ::fcntl(fd_, F_SETFD, FD_CLOEXEC);
        struct kevent change{};
        EV_SET(&change, directoryFd_, EVFILT_VNODE, EV_ADD | EV_CLEAR, notes, 0, nullptr);
        if (::kevent(fd_, &change, 1, nullptr, 0, nullptr) == 0) return true;
    }
    const int code = errno;
    close();
    if (error) *error = std::strerror(code);
    return false;
}

void FileWatcher::close() noexcept {
    if (fd_ >= 0) ::close(fd_);
    if (directoryFd_ >= 0) ::close(directoryFd_);
    fd_ = -1;
    directoryFd_ = -1;
    name_.clear();
}

bool FileWatcher::poll() {
    if (fd_ < 0) return false;
    bool found = false;
    const timespec timeout{};
    for (;;) {
        struct kevent events[8]{};
        const int count = ::kevent(fd_, nullptr, 0, events, 8, &timeout);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) return found;
        for (int i = 0; i < count; ++i) {
            if (events[i].filter == EVFILT_VNODE && (events[i].fflags & notes) != 0) found = true;
        }
    }
}
#elif defined(_WIN32)
bool FileWatcher::watch(const std::filesystem::path& target, std::string* error) {
    close();
    if (error) error->clear();
    auto name = target.filename().native();
    if (name.empty()) {
        if (error) *error = "A target filename is required";
        return false;
    }
    auto parent = target.parent_path();
    if (parent.empty()) parent = ".";
    auto watch = std::make_unique<WindowsWatch>();
    watch->name = std::move(name);
    watch->directory = CreateFileW(parent.c_str(), FILE_LIST_DIRECTORY,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, nullptr);
    if (watch->directory == INVALID_HANDLE_VALUE) {
        windowsError(error);
        return false;
    }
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
    bool found = false;
    while (watch && watch->pending && WaitForSingleObject(watch->event, 0) == WAIT_OBJECT_0) {
        DWORD count = 0;
        if (!GetOverlappedResult(watch->directory, &watch->overlapped, &count, FALSE)) {
            watch->pending = false;
            return found;
        }
        watch->pending = false;
        found |= count == 0 || windowsNotificationChanged(watch->bytes.data(), count, watch->name);
        if (!issueWindowsWatch(*watch, nullptr)) return found;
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
