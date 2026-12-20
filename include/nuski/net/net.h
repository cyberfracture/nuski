// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/core/event_loop.h>
#include <nuski/core/thread_pool.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace nuski::net {

// A positive count is progress, zero with interest is would-block, zero
// without interest is EOF, negative is failure. TLS may wait in either direction.
struct Io {
    std::ptrdiff_t count;
    ReadinessMask wait = ReadinessMask::None;
};

class Transport {
public:
    virtual ~Transport() = default;
    virtual int fd() const noexcept = 0;
    virtual Io read(std::span<char> destination) = 0;
    virtual Io write(std::string_view bytes) = 0;
};

using Headers = std::vector<std::pair<std::string, std::string>>;
struct Request {
    std::string method = "GET";
    std::string target = "/";
    Headers headers;
    std::string body;
};
struct Response {
    int status = 0;
    Headers headers;
    Headers trailers;
    std::string body;
    bool keepAlive = false;
};

struct Limits {
    std::size_t maxBody = 16 << 20;
    std::size_t maxMessage = 16 << 20;
    std::size_t maxQueued = (16 << 20) + 65536;
};

enum class Event { Open, Text, Binary, Ping, Pong, Close, Error };

// One origin, one outstanding request or WebSocket. Call on the loop thread.
// The loop and any DNS pool must outlive the client. Destruction cancels silently.
class Client {
public:
    using Done = std::function<void(Response, std::string error)>;
    using Listener = std::function<void(Event, std::string payload)>;

    // Plain TCP on POSIX. Supply the second overload for a TLS stream.
    Client(EventLoop&, ThreadPool&, std::string host, std::uint16_t port, Limits = {});
    Client(EventLoop&, std::unique_ptr<Transport>, std::string authority, Limits = {});
    ~Client();
    Client(const Client&) = delete;
    Client& operator=(const Client&) = delete;

    // False means busy, invalid request, closed stream or queue limit exceeded.
    // Accepted operations finish on the loop. cancel() completes synchronously.
    bool request(Request, Done, int timeoutMs = 30000);
    bool webSocket(std::string target, Listener, int handshakeTimeoutMs = 30000);
    bool sendText(std::string_view);
    bool sendBinary(std::string_view);
    bool ping(std::string_view payload = {});
    bool close(std::uint16_t code = 1000, std::string_view reason = {});
    void cancel();

private:
    struct State;
    std::shared_ptr<State> state_;
};

namespace detail {

std::string requestBytes(const Request&, std::string_view authority, std::string_view wsKey,
                         std::size_t limit);
bool hasToken(const Headers&, std::string_view name, std::string_view token);

class HttpDecoder {
public:
    HttpDecoder(std::size_t limit, bool head, bool upgrade)
        : limit_(limit), head_(head), upgrade_(upgrade) {}
    bool feed(std::string_view bytes, bool eof);
    Response response;
    std::string pending;

private:
    enum class Phase { Status, Headers, Fixed, UntilClose, ChunkSize, Chunk, CrLf, Trailers, Done };
    bool step();
    void line(std::string_view);
    void field(std::string_view);
    void framing();
    void selectBody(std::optional<std::size_t>, bool chunked);
    void chunkSize(std::string_view);
    bool body();

    Phase phase_ = Phase::Status;
    std::size_t limit_, remaining_ = 0, metadata_ = 0, scanned_ = 0;
    bool head_, upgrade_, http10_ = false;
};

std::string nonce();
std::string acceptKey(std::string_view key);
bool validUpgrade(const Response&, std::string_view key);
bool validText(std::string_view);
bool validClose(std::string_view);
std::string maskedFrame(unsigned opcode, std::string_view payload);

struct Message {
    Event event;
    std::string payload;
};
class WsDecoder {
public:
    explicit WsDecoder(std::size_t limit) : limit_(limit) {}
    void feed(std::string_view bytes) { pending_.append(bytes); }
    std::optional<Message> next();

private:
    bool header();
    void validate(std::uint64_t length) const;
    std::optional<Message> consume();
    std::size_t limit_, offset_ = 0, length_ = 0;
    std::string pending_, message_;
    unsigned opcode_ = 0, fragmented_ = 0;
    bool final_ = false;
};

} // namespace detail
} // namespace nuski::net
