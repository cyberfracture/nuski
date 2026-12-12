#include "nuski/core/file_watcher.h"

#ifdef __linux__
#include <array>
#include <cerrno>
#include <cstring>
#include <string_view>
#include <sys/inotify.h>
#include <unistd.h>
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
#else
bool FileWatcher::watch(const std::filesystem::path&, std::string* error) {
    if (error) *error = "File watching is unavailable on this platform";
    return false;
}

void FileWatcher::close() noexcept {}
bool FileWatcher::poll() { return false; }
#endif

} // namespace nuski::core
