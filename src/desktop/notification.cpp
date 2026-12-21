// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/desktop/notification.h>
#include <utility>

namespace nuski::desktop {
using namespace core::dbus;
namespace {
constexpr auto service = "org.freedesktop.Notifications";
constexpr auto path = "/org/freedesktop/Notifications";

bool defaultAction(const Message& m) {
    return m.member == "ActionInvoked" && m.signature() == "us" && m.body[1].string == "default";
}

#ifdef __linux__
std::string escapeBody(std::string_view body) {
    std::string result;
    for (char c : body) {
        switch (c) {
        case '&': result += "&amp;"; break;
        case '<': result += "&lt;"; break;
        case '>': result += "&gt;"; break;
        case '"': result += "&quot;"; break;
        case '\'': result += "&apos;"; break;
        default: result += c;
        }
    }
    return result;
}

Message notify(const NotificationOptions& options, std::string title, std::string_view body) {
    auto hints = Value::array("{sv}", {
        Value::entry("urgency", Value::number('y', static_cast<std::uint8_t>(options.urgency)))});
    if (!options.desktopEntry.empty())
        hints.items.push_back(Value::entry("desktop-entry", Value::text(options.desktopEntry)));
    auto actions = Value::array("s", {Value::text("default"), Value::text(options.defaultActionLabel)});
    return Message::call(service, path, service, "Notify",
                         {Value::text(options.appName), Value::number('u', 0),
                          Value::text(options.iconName), Value::text(std::move(title)),
                          Value::text(escapeBody(body)), std::move(actions), std::move(hints),
                          Value::integer(options.timeoutMs)});
}
#endif
} // namespace

DesktopNotification::DesktopNotification(DbusSession& session, NotificationOptions options)
    : session_(session), options_(std::move(options)) {
#ifdef __linux__
    session_.watchName(service);
    session_.addMatch("type='signal',sender='org.freedesktop.Notifications',"
                      "interface='org.freedesktop.Notifications',path='/org/freedesktop/Notifications'");
    signals_ = session_.signalReceived.connect(WeakRef(lifetime_, *this), &DesktopNotification::receive);
#endif
}

bool DesktopNotification::show(std::string title, std::string body) {
#ifdef __linux__
    auto reply = [weak = WeakRef(lifetime_, *this), generation = server_generation_](const Message& m) {
        weak.invoke([&](DesktopNotification& target) { target.remember(m, generation); });
    };
    return session_.call(notify(options_, std::move(title), body), std::move(reply)) != 0;
#else
    if (!fallback)
        return false;
    auto callback = fallback;
    callback(title, body);
    return true;
#endif
}

void DesktopNotification::remember(const Message& m, std::uint64_t generation) {
    if (generation != server_generation_ || m.type != Type::Return || m.signature() != "u")
        return;
    if (m.sender.empty() || (!server_.empty() && m.sender != server_))
        return;
    server_ = m.sender;
    notification_ids_.insert(static_cast<std::uint32_t>(m.body[0].bits));
}

void DesktopNotification::receive(const Message& m) {
    if (DbusSession::isNameOwnerChanged(m, service)) {
        ++server_generation_;
        notification_ids_.clear();
        server_ = m.body[2].string;
        return;
    }
    if (m.sender != server_ || m.interface != service || m.path != path)
        return;
    if (m.member == "NotificationClosed" && m.signature() == "uu")
        notification_ids_.erase(static_cast<std::uint32_t>(m.body[0].bits));
    if (defaultAction(m) && notification_ids_.erase(static_cast<std::uint32_t>(m.body[0].bits)) != 0)
        clicked.emit();
}
} // namespace nuski::desktop
