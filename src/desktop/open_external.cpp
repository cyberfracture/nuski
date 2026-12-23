// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/desktop/open_external.h>
#include <algorithm>
#include <string>
#ifdef __linux__
#include <nuski/desktop/dbus_session.h>
#include <memory>
#include <optional>
#include <utility>
#endif
#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#include <shellapi.h>
#include <climits>
#else
#include <nuski/core/process.h>
#endif

namespace nuski::desktop {
namespace {
bool isValidExternalTarget(std::string_view target) {
    if (target.empty() || target.front() == '-' || target.find_first_not_of(' ') == target.npos)
        return false;
    return !std::any_of(target.begin(), target.end(),
                        [](unsigned char c) { return c < 32 || c == 127; });
}
} // namespace

bool openExternal(std::string_view target) {
    if (!isValidExternalTarget(target))
        return false;
#ifdef _WIN32
    if (target.size() > INT_MAX)
        return false;
    std::wstring wide(target.size(), L'\0');
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, target.data(),
                             static_cast<int>(target.size()), wide.data(), static_cast<int>(wide.size())))
        return false;
    auto result = ShellExecuteW(nullptr, L"open", wide.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    return reinterpret_cast<INT_PTR>(result) > 32;
#elif defined(__APPLE__)
    return core::Process::spawnDetached("open", {std::string(target)});
#elif defined(__linux__)
    return core::Process::spawnDetached("xdg-open", {std::string(target)});
#else
    return false;
#endif
}

#ifdef __linux__
namespace {
using namespace core::dbus;
using V = Value;
constexpr auto portal = "org.freedesktop.portal.Desktop";
constexpr auto desktopPath = "/org/freedesktop/portal/desktop";
constexpr auto printInterface = "org.freedesktop.portal.Print";
constexpr auto responseRule = "type='signal',sender='org.freedesktop.portal.Desktop',"
                              "interface='org.freedesktop.portal.Request',member='Response'";

struct PortalResponse {
    std::string sender, path;
    bool success{};
    std::optional<std::uint32_t> token;
};

PortalResponse responseOf(const Message& m) {
    PortalResponse result{m.sender, m.path, false, {}};
    if (m.signature() != "ua{sv}" || m.body[0].bits)
        return result;
    result.success = true;
    for (const auto& entry : m.body[1].items) {
        const auto& value = entry.items[1].items[0];
        if (entry.items[0].string == "token" && value.signature == "u")
            result.token = static_cast<std::uint32_t>(value.bits);
    }
    return result;
}

struct PortalRequest : std::enable_shared_from_this<PortalRequest> {
    DbusSession& session;
    OwnedFd file;
    std::string parent, title;
    std::function<void(bool)> done;
    ScopedConnection signals, disconnect;
    std::string sender, handle;
    std::vector<PortalResponse> early;
    bool preparing{};

    PortalRequest(DbusSession& session, int fd, std::string_view parent, std::string_view title,
                  std::function<void(bool)> done)
        : session(session), file(OwnedFd::duplicate(fd)), parent(parent), title(title), done(std::move(done)) {}

    void finish(bool success) {
        signals.disconnect();
        disconnect.disconnect();
        file = {};
        auto callback = std::move(done);
        if (callback)
            callback(success);
    }

    bool submit(Message m) {
        handle.clear();
        early.clear();
        if (!preparing)
            m.fds.push_back(std::move(file));
        auto reply = [weak = weak_from_this()](const Message& response) {
            if (auto self = weak.lock())
                self->onReply(response);
        };
        if (session.call(std::move(m), std::move(reply)))
            return true;
        finish(false);
        return false;
    }

    bool start(bool print) {
        if (!file.valid() || !session.supportsUnixFds() || !session.addMatch(responseRule) ||
            !session.watchName(portal)) {
            finish(false);
            return false;
        }
        // Session slots own the operation until completion. ScopedConnection
        // holds a weak link back to the slot, including during session teardown.
        signals = session.signalReceived.connect([self = shared_from_this()](const Message& m) {
            self->onSignal(m);
        });
        disconnect = session.disconnected.connect([self = shared_from_this()] { self->finish(false); });
        preparing = print;
        if (!print)
            return submit(Message::call(portal, desktopPath, "org.freedesktop.portal.OpenURI", "OpenFile",
                                        {V::text(parent), V::unixFd(0), V::array("{sv}")}));
        return submit(Message::call(portal, desktopPath, printInterface, "PreparePrint",
                                    {V::text(parent), V::text(title), V::array("{sv}"), V::array("{sv}"),
                                     V::array("{sv}", {V::entry("supported_output_file_formats",
                                                               V::array("s", {V::text("pdf")}))})}));
    }

    void onReply(const Message& m) {
        if (m.type != Type::Return || m.signature() != "o" || m.sender.empty())
            return finish(false);
        if (!sender.empty() && m.sender != sender)
            return finish(false);
        sender = m.sender;
        handle = m.body[0].string;
        auto queued = std::move(early);
        for (const auto& response : queued)
            if (response.sender == sender && response.path == handle)
                return complete(response);
    }

    void ownerChanged(const std::string& oldOwner, const std::string& newOwner) {
        // Activation is expected, but the portal can exit before returning a handle.
        if (!oldOwner.empty() && oldOwner != newOwner && (sender.empty() || sender == oldOwner))
            finish(false);
    }

    void onSignal(const Message& m) {
        if (DbusSession::isNameOwnerChanged(m, portal))
            return ownerChanged(m.body[1].string, m.body[2].string);
        if (m.interface != "org.freedesktop.portal.Request" || m.member != "Response")
            return;
        if (handle.empty()) {
            // A fast portal can emit Response before returning the request path.
            if (early.size() >= 32)
                return finish(false);
            early.push_back(responseOf(m));
        } else if (sender == m.sender && handle == m.path) {
            complete(responseOf(m));
        }
    }

    void complete(const PortalResponse& response) {
        if (!response.success || !preparing)
            return finish(response.success);
        if (!response.token)
            return finish(false);
        preparing = false;
        auto options = V::array("{sv}", {V::entry("token", V::number('u', *response.token))});
        submit(Message::call(portal, desktopPath, printInterface, "Print",
                             {V::text(parent), V::text(title), V::unixFd(0), std::move(options)}));
    }
};
} // namespace

bool openFileViaPortal(DbusSession& session, int fd, std::string_view parent, std::function<void(bool)> done) {
    return std::make_shared<PortalRequest>(session, fd, parent, "", std::move(done))->start(false);
}

bool printPdfViaPortal(DbusSession& session, int fd, std::string_view title, std::string_view parent,
                       std::function<void(bool)> done) {
    return std::make_shared<PortalRequest>(session, fd, parent, title, std::move(done))->start(true);
}
#endif
} // namespace nuski::desktop
