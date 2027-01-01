// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include "nuski/core/ipc.h"

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace nuski::core {

enum class InstanceMode { Activate, Exclusive };
enum class InstanceRole { Primary, Secondary, Unavailable };

// One length-prefixed request per connection. The receiver must acknowledge
// the request, e.g. request.peer.send("ok", 0) on the UI thread.
struct InstanceRequest {
    std::string payload;
    LocalSocket peer;
};

// One owner per lock file. Keep this object alive until the profile is closed.
// Use from a single thread. Separate instances may run on different threads.
class SingleInstance {
public:
    SingleInstance();
    ~SingleInstance();
    SingleInstance(const SingleInstance&) = delete;
    SingleInstance& operator=(const SingleInstance&) = delete;

    // Creates missing parent directories. Exclusive claims (e.g. stdio drivers)
    // neither listen nor connect. Activate retries during startup and shutdown.
    // Timeouts are in milliseconds. Zero attempts once, negatives are invalid.
    [[nodiscard]] InstanceRole claim(const std::filesystem::path& lockFile,
                                     InstanceMode mode = InstanceMode::Activate,
                                     int timeoutMs = 1000, std::string* error = nullptr);
    [[nodiscard]] bool isPrimary() const noexcept;
    // Empty for exclusive or unclaimed instances.
    [[nodiscard]] std::filesystem::path endpoint() const;

    // Secondary only. The timeout covers connection, send and receipt of a
    // response from the primary. A sent message is never retried.
    [[nodiscard]] bool forward(std::string_view payload, std::string& reply,
                               int timeoutMs = 1000, std::string* error = nullptr);

    // Poll from the primary event loop without waiting for clients. Partial
    // frames are retained across polls, with bounded concurrency and lifetime.
    [[nodiscard]] std::optional<InstanceRequest> poll();

    // Stop receiving activations while the primary flushes profile state.
    // Retains exclusive ownership until close() or destruction.
    void stopAccepting() noexcept;

    // Close the listener and pending clients before releasing the lock.
    // The advisory lock file remains in place for the next owner.
    void close() noexcept;

private:
    struct State;
    std::unique_ptr<State> state_;
};

} // namespace nuski::core
