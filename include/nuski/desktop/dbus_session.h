// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/core/dbus_wire.h>
#include <nuski/core/event_loop.h>
#include <nuski/core/signal.h>

namespace nuski::desktop {

// Loop-thread only. The loop must outlive the session. An empty address selects
// the session bus from the environment. Off Linux the session stays offline.
class DbusSession final {
public:
    using Reply = std::function<void(const core::dbus::Message&)>;
    explicit DbusSession(EventLoop&, std::string_view address = {});
#ifdef __linux__
    // Takes ownership of a connected Unix stream, before SASL and Hello.
    DbusSession(EventLoop&, int connectedFd);
#endif
    ~DbusSession();

    [[nodiscard]] bool ready() const noexcept;
    // Descriptor-bearing calls require a negotiated session.
    [[nodiscard]] bool supportsUnixFds() const noexcept;
    // Returns the assigned serial, or zero if the message could not be queued.
    // Queued calls wait for Hello. Destruction cancels outstanding callbacks.
    std::uint32_t call(core::dbus::Message, Reply = {});
    bool send(core::dbus::Message);
    bool addMatch(std::string rule);
    bool watchName(std::string name);
    static bool isNameOwnerChanged(const core::dbus::Message&, std::string_view name);

    Signal<const core::dbus::Message&> signalReceived;
    Signal<const core::dbus::Message&> methodReceived;
    // Transport failure only. Destruction silently cancels pending work.
    Signal<> disconnected;

private:
    struct Impl;
    std::shared_ptr<Impl> impl_;
};

} // namespace nuski::desktop
