// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "portal_dialog.h"

#if defined(__linux__)
#include "platform_logic.h"
#include <nuski/core/dbus_wire.h>
#include <nuski/core/url.h>
#include <nuski/window/window.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <optional>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <utility>

namespace nuski::window::detail {
namespace {
using namespace core::dbus;
using Clock = std::chrono::steady_clock;
using Deadline = Clock::time_point;
constexpr auto timeout = std::chrono::seconds(5);
constexpr auto bus = "org.freedesktop.DBus";
constexpr auto busPath = "/org/freedesktop/DBus";
constexpr auto portalBus = "org.freedesktop.portal.Desktop";
constexpr auto requestInterface = "org.freedesktop.portal.Request";
constexpr auto desktopPath = "/org/freedesktop/portal/desktop";
constexpr auto responseMatchRule =
    "type='signal',sender='org.freedesktop.portal.Desktop',"
    "interface='org.freedesktop.portal.Request',member='Response'";
enum class Dialog { Open, Save, Folder };

int connectSocket(const UnixAddress& address, Deadline until) {
    sockaddr_un dest{};
    if (address.name.size() >= sizeof dest.sun_path) return -1;
    dest.sun_family = AF_UNIX;
    std::memcpy(dest.sun_path + address.abstract, address.name.data(), address.name.size());
    auto len = static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + address.name.size() + 1);
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd < 0) return -1;
    int result;
    do {
        result = connect(fd, reinterpret_cast<sockaddr*>(&dest), len);
    } while (result < 0 && errno == EINTR && Clock::now() < until);
    if (result == 0 || errno == EINPROGRESS) return fd;
    close(fd);
    return -1;
}

int connectBus(std::string_view address, Deadline until) {
    if (address.empty()) {
        const char* env = std::getenv("DBUS_SESSION_BUS_ADDRESS");
        if (!env || !*env) return -1;
        address = env;
    }
    for (const auto& candidate : parseUnixAddresses(address)) {
        if (Clock::now() >= until) break;
        int fd = connectSocket(candidate, until);
        if (fd >= 0) return fd;
    }
    return -1;
}

bool ready(int fd, short events, Deadline until) {
    pollfd p{fd, events, 0};
    for (;;) {
        int wait = -1;
        if (until != Deadline::max()) {
            auto left = std::chrono::ceil<std::chrono::milliseconds>(until - Clock::now());
            if (left.count() <= 0) return false;
            wait = static_cast<int>(left.count());
        }
        int result = poll(&p, 1, wait);
        if (result < 0 && errno == EINTR) continue;
        return result > 0 && (p.revents & events);
    }
}

bool transient() {
    return errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK;
}

template<class Buffer>
bool sendAll(int fd, const Buffer& bytes, Deadline until) {
    std::size_t offset = 0;
    while (offset < bytes.size()) {
        if (!ready(fd, POLLOUT, until)) return false;
        auto n = send(fd, bytes.data() + offset, bytes.size() - offset, MSG_NOSIGNAL);
        if (n < 0 && transient()) continue;
        if (n <= 0) return false;
        offset += n;
    }
    return offset != 0;
}

std::size_t receive(int fd, void* data, std::size_t size, Deadline until) {
    while (ready(fd, POLLIN, until)) {
        auto n = recv(fd, data, size, 0);
        if (n < 0 && transient()) continue;
        return n > 0 ? static_cast<std::size_t>(n) : 0;
    }
    return 0;
}

bool authenticate(int fd, Deadline until) {
    if (!sendAll(fd, externalAuth(geteuid()), until)) return false;
    std::string line;
    while (line.size() < 256 && !line.ends_with("\r\n")) {
        char c;
        if (!receive(fd, &c, 1, until)) return false;
        line += c;
    }
    return authAccepted(line) && sendAll(fd, beginSession, until);
}

bool isResponseSignal(const Message& m) {
    return m.type == Type::Signal && m.interface == requestInterface && m.member == "Response";
}

// One private connection per dialog. Keep the parser and unread messages across
// calls because a method reply and the Response can share a single socket read.
class Session {
public:
    explicit Session(std::string_view address, Deadline until = Deadline::max())
        : fd_(connectBus(address, until)), deadline_(until) {}
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;
    ~Session() {
        if (fd_ >= 0) close(fd_);
    }

    bool hello() {
        if (fd_ < 0 || !authenticate(fd_, callDeadline())) return false;
        auto reply = call(Message::call(bus, busPath, bus, "Hello"));
        if (!reply || reply->signature() != "s") return false;
        const auto& name = reply->body.front().string;
        return name.size() > 1 && name.starts_with(':');
    }

    bool subscribe() {
        auto match = Message::call(bus, busPath, bus, "AddMatch", {Value::text(responseMatchRule)});
        return call(std::move(match)).has_value();
    }

    std::optional<Message> call(Message request) {
        request.serial = ++serial_;
        const auto until = callDeadline();
        if (!sendAll(fd_, encode(request), until)) return {};
        while (auto m = next(until)) {
            if (isResponseSignal(*m)) early_.push_back(std::move(*m));
            else if (m->replySerial != request.serial) continue;
            else if (m->type == Type::Error) return {};
            else if (m->type == Type::Return) return m;
        }
        return {};
    }

    std::optional<Message> response(const std::string& path, const std::string& sender) {
        for (;;) {
            auto m = nextCandidate();
            if (!m) return {};
            if (isResponseSignal(*m) && m->path == path && m->sender == sender) return m;
        }
    }

private:
    Deadline callDeadline() const { return std::min(deadline_, Clock::now() + timeout); }

    std::optional<Message> nextCandidate() {
        if (!early_.empty()) {
            auto m = std::move(early_.front());
            early_.pop_front();
            return m;
        }
        return next(Deadline::max());
    }

    std::optional<Message> next(Deadline until) {
        while (index_ == messages_.size()) {
            messages_.clear();
            index_ = 0;
            std::uint8_t bytes[8192];
            auto n = receive(fd_, bytes, sizeof bytes, until);
            if (!n || !parser_.feed({bytes, n}, messages_)) return {};
        }
        return std::move(messages_[index_++]);
    }

    int fd_;
    Deadline deadline_;
    std::uint32_t serial_{};
    StreamParser parser_;
    std::vector<Message> messages_;
    std::size_t index_{};
    std::deque<Message> early_;
};

std::string parentWindow(const Window* parent) {
    std::string handle;
    if (parent) parent->exportPortalParentHandle([&](std::string value) { handle = std::move(value); });
    return handle;
}

std::string formatPortalGlob(std::string_view ext) {
    if (ext.empty()) return {};
    if (ext.find('*') != std::string_view::npos) return std::string(ext);
    if (ext.front() == '.') return "*" + std::string(ext);
    return "*." + std::string(ext);
}

Value filters(const std::vector<FileFilter>& list) {
    auto result = Value::array("(sa(us))");
    for (const auto& filter : list) {
        auto patterns = Value::array("(us)");
        std::string fallbackName;
        for (const auto& ext : filter.extensions) {
            auto glob = formatPortalGlob(ext);
            if (glob.empty()) continue;
            if (!fallbackName.empty()) fallbackName.push_back(' ');
            fallbackName += glob;
            patterns.items.push_back(
                Value::structure({Value::number('u', 0), Value::text(std::move(glob))}));
        }
        if (patterns.items.empty()) continue;
        const auto& name = filter.name.empty() ? fallbackName : filter.name;
        result.items.push_back(Value::structure({Value::text(name), std::move(patterns)}));
    }
    return result;
}

Value byteString(std::string_view text) {
    auto bytes = Value::array("y");
    for (unsigned char c : text) bytes.items.push_back(Value::number('y', c));
    bytes.items.push_back(Value::number('y', 0));
    return bytes;
}

void appendFilters(std::vector<Value>& items, Dialog dialog, const std::vector<FileFilter>& list) {
    if (dialog == Dialog::Folder || list.empty()) return;
    if (auto built = filters(list); !built.items.empty())
        items.push_back(Value::entry("filters", std::move(built)));
}

Value options(Dialog dialog, const FileDialogOptions& opts, const std::string& token) {
    auto dict = Value::array("{sv}", {Value::entry("handle_token", Value::text(token))});
    auto& items = dict.items;
    if (dialog != Dialog::Save)
        items.push_back(Value::entry("multiple", Value::boolean(dialog == Dialog::Open && opts.multiple)));
    if (dialog == Dialog::Folder)
        items.push_back(Value::entry("directory", Value::boolean(true)));
    if (!opts.initialDir.empty())
        items.push_back(Value::entry("current_folder", byteString(opts.initialDir)));
    if (dialog == Dialog::Save && !opts.defaultName.empty())
        items.push_back(Value::entry("current_name", Value::text(opts.defaultName)));
    appendFilters(items, dialog, opts.filters);
    return dict;
}

PortalResult selected(const Value& uris) {
    if (uris.signature != "as") return {};
    PortalResult result{PortalStatus::Selected, {}};
    for (const auto& uri : uris.items) {
        auto url = core::Url::parse(uri.string);
        if (!url || !url->hasAuthority) return {};
        auto path = url->toLocalPath();
        if (!path) return {};
        result.paths.push_back(path->string());
    }
    return result;
}

PortalResult parseResponse(const Message& m) {
    if (m.signature() != "ua{sv}") return {};
    if (m.body[0].bits == 1) return {PortalStatus::Cancelled, {}};
    if (m.body[0].bits != 0) return {};
    for (const auto& entry : m.body[1].items) {
        if (entry.items[0].string == "uris") return selected(entry.items[1].items.front());
    }
    return {};
}

PortalResult choose(Dialog dialog, const Window* parent, const FileDialogOptions& opts,
                    std::string_view address) {
    Session session(address);
    // Subscribe before calling the chooser so even unpredicted v1 paths cannot race.
    if (!session.hello() || !session.subscribe()) return {};
    static std::atomic<unsigned> counter{};
    auto token = "nuski_" + std::to_string(getpid()) + "_" + std::to_string(++counter);
    auto request = Message::call(portalBus, desktopPath, "org.freedesktop.portal.FileChooser",
                                 dialog == Dialog::Save ? "SaveFile" : "OpenFile",
                                 {Value::text(parentWindow(parent)), Value::text(opts.title),
                                  options(dialog, opts, token)});
    auto reply = session.call(std::move(request));
    if (!reply || reply->signature() != "o") return {};
    auto response = session.response(reply->body.front().string, reply->sender);
    return response ? parseResponse(*response) : PortalResult{};
}
} // namespace

std::optional<bool> portalDarkPreference() {
    Session session({}, Clock::now() + std::chrono::milliseconds(250));
    if (!session.hello()) return {};
    auto reply = session.call(Message::call(portalBus, desktopPath,
        "org.freedesktop.portal.Settings", "Read",
        {Value::text("org.freedesktop.appearance"), Value::text("color-scheme")}));
    if (!reply || reply->signature() != "v") return {};
    const auto* scheme = &reply->body.front().items.front();
    if (scheme->signature == "v") scheme = &scheme->items.front();
    if (scheme->signature != "u" || scheme->bits == 0 || scheme->bits > 2) return {};
    return scheme->bits == 1;
}

PortalResult portalOpenFileDialog(const Window* parent, const FileDialogOptions& opts,
                                  std::string_view address) {
    return choose(Dialog::Open, parent, opts, address);
}

PortalResult portalSaveFileDialog(const Window* parent, const FileDialogOptions& opts,
                                  std::string_view address) {
    return choose(Dialog::Save, parent, opts, address);
}

PortalResult portalSelectFolderDialog(const Window* parent, const FileDialogOptions& opts,
                                      std::string_view address) {
    return choose(Dialog::Folder, parent, opts, address);
}
} // namespace nuski::window::detail
#endif
