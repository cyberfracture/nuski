// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include "nuski/core/json.h"

#include <filesystem>
#include <memory>

namespace nuski::core {

enum class Framing { Newline, LengthPrefixed };

enum class ReceiveStatus { Ok, Timeout, Closed, TooLong };

struct ReceiveResult {
    ReceiveStatus status{ReceiveStatus::Closed};
    std::string payload;
    std::string error;
    bool partial{false};
};

class LocalSocket {
public:
    static constexpr std::size_t maxMessageBytes = 4 * 1024 * 1024;

    LocalSocket();
    ~LocalSocket();
    LocalSocket(LocalSocket&&) noexcept;
    LocalSocket& operator=(LocalSocket&&) noexcept;

    bool connect(const std::filesystem::path& endpoint, Framing framing = Framing::Newline,
                 int timeoutMs = -1, std::string* error = nullptr);
    void close() noexcept;
    bool isOpen() const noexcept;

    // Send and receive may run concurrently. Synchronize changes to the connection
    // with its users. Negative timeouts wait indefinitely.
    bool send(std::string_view message, int timeoutMs = -1, std::string* error = nullptr);
    std::optional<std::string> receive(int timeoutMs = -1, std::string* error = nullptr);
    ReceiveResult receiveResult(int timeoutMs = -1);
    bool sendJson(const JsonValue& value, int timeoutMs = -1, std::string* error = nullptr);
    std::optional<JsonValue> receiveJson(int timeoutMs = -1, std::string* error = nullptr);

private:
    friend class LocalServer;
    struct Connection;
    std::unique_ptr<Connection> connection_;
};

class LocalServer {
public:
    LocalServer();
    ~LocalServer();
    LocalServer(const LocalServer&) = delete;
    LocalServer& operator=(const LocalServer&) = delete;

    // On Unix the endpoint's parent must be owned by this user with mode 0700.
    // A missing immediate parent is created with that mode.
    bool listen(const std::filesystem::path& endpoint, Framing framing = Framing::Newline,
                std::string* error = nullptr);
    std::optional<LocalSocket> accept(int timeoutMs = -1, std::string* error = nullptr);
    void close() noexcept;
    bool isListening() const noexcept;

private:
    struct Listener;
    std::unique_ptr<Listener> listener_;
};

} // namespace nuski::core
