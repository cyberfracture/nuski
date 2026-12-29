// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/desktop/dbus_session.h>
#include <unordered_map>

namespace nuski::desktop {

enum class NotificationUrgency : std::uint8_t { Low, Normal, Critical };

struct NotificationOptions {
    std::string appName{"Nuski"};
    std::string iconName;
    std::string desktopEntry;
    NotificationUrgency urgency{NotificationUrgency::Normal};
    std::string defaultActionLabel{"Open"};
    std::int32_t timeoutMs{10000};
};

struct NotificationAction {
    std::string key, label;
};

struct NotificationRequest {
    std::string title, body;
    std::uint32_t replacesId{};
    std::string category, soundName;
    bool suppressSound{};
    std::vector<NotificationAction> actions;
    std::int32_t timeoutMs{10000};
};

// The session must outlive this object. Keep it alive to receive clicks.
class DesktopNotification final {
public:
    explicit DesktopNotification(DbusSession&, NotificationOptions = {});
    // Returns true if queued or handed to the non-Linux fallback.
    bool show(std::string title, std::string body);
    // Returns whether queued. A failed reply or a fallback yields ID zero.
    bool send(NotificationRequest, std::function<void(std::uint32_t)> callback = {});
    bool close(std::uint32_t id);
    std::function<void(std::string_view title, std::string_view body)> fallback;
    // At most once per successful notification, including replacements.
    // actionInvoked still reports each action sent by the server.
    Signal<> clicked;
    Signal<std::uint32_t, std::string> actionInvoked;
    Signal<std::uint32_t, std::uint32_t> closed;
    Signal<std::uint32_t, std::string> activationTokenReceived;

private:
    void receive(const core::dbus::Message&);
    void notificationEvent(const core::dbus::Message&, std::uint32_t id);
    std::uint32_t remember(const core::dbus::Message&, std::uint64_t generation, std::uint32_t replaces);
    [[maybe_unused]] DbusSession& session_;
    NotificationOptions options_;
    std::unordered_map<std::uint32_t, bool> click_delivered_;
    std::uint64_t server_generation_{};
    std::string server_;
    ScopedConnection signals_;
    WeakAnchor lifetime_;
};

} // namespace nuski::desktop
