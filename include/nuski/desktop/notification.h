// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/desktop/dbus_session.h>
#include <unordered_set>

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

// The session must outlive this object. Keep it alive to receive clicks.
class DesktopNotification final {
public:
    explicit DesktopNotification(DbusSession&, NotificationOptions = {});
    // Returns true if queued or handed to the non-Linux fallback.
    bool show(std::string title, std::string body);
    std::function<void(std::string_view title, std::string_view body)> fallback;
    Signal<> clicked;

private:
    void receive(const core::dbus::Message&);
    void remember(const core::dbus::Message&, std::uint64_t generation);
    [[maybe_unused]] DbusSession& session_;
    NotificationOptions options_;
    std::unordered_set<std::uint32_t> notification_ids_;
    std::uint64_t server_generation_{};
    std::string server_;
    ScopedConnection signals_;
    WeakAnchor lifetime_;
};

} // namespace nuski::desktop
