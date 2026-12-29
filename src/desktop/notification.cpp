// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/desktop/notification.h>
#include <utility>

namespace nuski::desktop {
using namespace core::dbus;
namespace {
constexpr auto service = "org.freedesktop.Notifications";
constexpr auto path = "/org/freedesktop/Notifications";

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

Message notify(const NotificationOptions& options, NotificationRequest request) {
    auto hints = Value::array("{sv}", {
        Value::entry("urgency", Value::number('y', static_cast<std::uint8_t>(options.urgency)))});
    if (!options.desktopEntry.empty())
        hints.items.push_back(Value::entry("desktop-entry", Value::text(options.desktopEntry)));
    if (!request.category.empty())
        hints.items.push_back(Value::entry("category", Value::text(std::move(request.category))));
    if (!request.soundName.empty())
        hints.items.push_back(Value::entry("sound-name", Value::text(std::move(request.soundName))));
    if (request.suppressSound)
        hints.items.push_back(Value::entry("suppress-sound", Value::boolean(true)));
    auto actions = Value::array("s");
    for (auto& action : request.actions) {
        actions.items.push_back(Value::text(std::move(action.key)));
        actions.items.push_back(Value::text(std::move(action.label)));
    }
    return Message::call(service, path, service, "Notify",
                         {Value::text(options.appName), Value::number('u', request.replacesId),
                          Value::text(options.iconName), Value::text(std::move(request.title)),
                          Value::text(escapeBody(request.body)), std::move(actions), std::move(hints),
                          Value::integer(request.timeoutMs)});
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
    NotificationRequest request;
    request.title = std::move(title);
    request.body = std::move(body);
    request.actions.push_back({"default", options_.defaultActionLabel});
    request.timeoutMs = options_.timeoutMs;
    return send(std::move(request));
}

bool DesktopNotification::send(NotificationRequest request, std::function<void(std::uint32_t)> callback) {
#ifdef __linux__
    auto reply = [weak = WeakRef(lifetime_, *this), generation = server_generation_,
                  replaces = request.replacesId, callback = std::move(callback)](const Message& m) {
        weak.invoke([&](DesktopNotification& target) {
            auto id = target.remember(m, generation, replaces);
            if (callback)
                callback(id);
        });
    };
    return session_.call(notify(options_, std::move(request)), std::move(reply)) != 0;
#else
    if (!fallback)
        return false;
    auto deliver = fallback;
    deliver(request.title, request.body);
    if (callback)
        callback(0);
    return true;
#endif
}

bool DesktopNotification::close(std::uint32_t id) {
    if (!click_delivered_.contains(id))
        return false;
    return session_.call(Message::call(service, path, service, "CloseNotification",
                                       {Value::number('u', id)})) != 0;
}

std::uint32_t DesktopNotification::remember(const Message& m, std::uint64_t generation,
                                           std::uint32_t replaces) {
    if (generation != server_generation_ || m.type != Type::Return || m.signature() != "u")
        return 0;
    if (m.sender.empty() || (!server_.empty() && m.sender != server_))
        return 0;
    auto id = static_cast<std::uint32_t>(m.body[0].bits);
    if (!id)
        return 0;
    server_ = m.sender;
    click_delivered_.erase(replaces);
    click_delivered_.insert_or_assign(id, false);
    return id;
}

void DesktopNotification::receive(const Message& m) {
    if (DbusSession::isNameOwnerChanged(m, service)) {
        // A Notify reply can identify the server before its acquisition signal arrives.
        const auto& previous = server_.empty() ? m.body[1].string : server_;
        const auto& next = m.body[2].string;
        if (!previous.empty() && previous != next) {
            ++server_generation_;
            click_delivered_.clear();
        }
        server_ = next;
        return;
    }
    if (m.sender != server_ || m.interface != service || m.path != path || m.body.empty())
        return;
    auto id = static_cast<std::uint32_t>(m.body[0].bits);
    if (click_delivered_.contains(id))
        notificationEvent(m, id);
}

void DesktopNotification::notificationEvent(const Message& m, std::uint32_t id) {
    if (m.member == "NotificationClosed" && m.signature() == "uu") {
        click_delivered_.erase(id);
        return closed.emit(id, static_cast<std::uint32_t>(m.body[1].bits));
    }
    if (m.signature() != "us")
        return;
    const auto& key = m.body[1].string;
    if (m.member == "ActivationToken")
        return activationTokenReceived.emit(id, key);
    if (m.member != "ActionInvoked")
        return;
    // Mark it before dispatch. A listener can reenter, replace or destroy us.
    const bool clickedNow = key == "default" && !std::exchange(click_delivered_.at(id), true);
    auto weak = WeakRef(lifetime_, *this);
    actionInvoked.emit(id, key);
    if (clickedNow)
        weak.invoke([](DesktopNotification& target) { target.clicked.emit(); });
}
} // namespace nuski::desktop
