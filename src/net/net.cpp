// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/net/net.h>

#include <array>
#include <cerrno>
#include <cstring>
#include <stdexcept>

#ifndef _WIN32
#include <fcntl.h>
#include <netdb.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace nuski::net {
namespace {

using Mask = ReadinessMask;
using View = std::string_view;

#ifndef _WIN32
struct Address {
    sockaddr_storage address{};
    socklen_t size;
};

std::string stripBrackets(View host) {
    if (host.size() >= 2 && host.front() == '[' && host.back() == ']') {
        return std::string(host.substr(1, host.size() - 2));
    }
    return std::string(host);
}

std::vector<Address> resolve(const std::string& host, std::uint16_t port) {
    addrinfo hints{};
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* list = nullptr;
    if (getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &list)) return {};
    std::unique_ptr<addrinfo, void (*)(addrinfo*)> cleanup(list, freeaddrinfo);
    std::vector<Address> result;
    for (auto* p = list; p; p = p->ai_next) {
        Address item{};
        if (p->ai_addrlen > sizeof(item.address)) continue;
        item.size = p->ai_addrlen;
        std::memcpy(&item.address, p->ai_addr, item.size);
        result.push_back(item);
    }
    return result;
}

Io transfer(ssize_t n, Mask interest) {
    if (n >= 0) return {n};
    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) return {0, interest};
    return {-1};
}

class Tcp final : public Transport {
public:
    ~Tcp() override { if (socket_ >= 0) ::close(socket_); }
    int fd() const noexcept override { return socket_; }

    static int openSocket(int family) {
#ifdef __linux__
        return ::socket(family, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
#else
        const int fd = ::socket(family, SOCK_STREAM, 0);
        if (fd < 0) return -1;
        const int flags = ::fcntl(fd, F_GETFL, 0);
        if (::fcntl(fd, F_SETFD, FD_CLOEXEC) < 0 || flags < 0 ||
            ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) {
            ::close(fd);
            return -1;
        }
        return fd;
#endif
    }

    bool start(const Address& item) {
        auto addr = reinterpret_cast<const sockaddr*>(&item.address);
        socket_ = openSocket(addr->sa_family);
        if (socket_ < 0) return false;
#ifdef SO_NOSIGPIPE
        int yes = 1;
        if (::setsockopt(socket_, SOL_SOCKET, SO_NOSIGPIPE, &yes, sizeof(yes)) != 0) return false;
#endif
        return ::connect(socket_, addr, item.size) == 0 ||
               errno == EINPROGRESS || errno == EINTR;
    }

    bool connected() const {
        int error = 0;
        socklen_t size = sizeof(error);
        return getsockopt(socket_, SOL_SOCKET, SO_ERROR, &error, &size) == 0 && !error;
    }

    Io read(std::span<char> dest) override {
        return transfer(recv(socket_, dest.data(), dest.size(), 0), Mask::Readable);
    }
    Io write(View bytes) override {
#ifdef MSG_NOSIGNAL
        constexpr int flags = MSG_NOSIGNAL;
#else
        constexpr int flags = 0;
#endif
        return transfer(send(socket_, bytes.data(), bytes.size(), flags), Mask::Writable);
    }

private:
    int socket_ = -1;
};
#endif

std::size_t checked(Io io, std::size_t max) {
    if (io.count < 0 || static_cast<std::size_t>(io.count) > max)
        throw std::runtime_error("Transport failure");
    return static_cast<std::size_t>(io.count);
}

} // namespace

struct Client::State : std::enable_shared_from_this<State> {
    EventLoop& loop;
    Limits limits;
    std::string authority;
    ThreadPool* pool = nullptr;
    std::string host;
    std::uint16_t port = 0;
    std::unique_ptr<Transport> stream;
#ifndef _WIN32
    std::vector<Address> addresses;
    std::size_t candidate = 0;
    bool connecting = false;
#endif
    EventLoop::FdWatchId watch = 0;
    EventLoop::TimerId timer = 0;
    std::uint64_t epoch = 0;
    Done done;
    std::shared_ptr<Listener> listener;
    std::optional<detail::HttpDecoder> http;
    detail::WsDecoder ws;
    std::string key, output;
    std::size_t sent = 0;
    bool open = false, closing = false, receivedClose = false;
    std::string closePayload;

    State(EventLoop& l, Limits lim, std::string origin)
        : loop(l), limits(lim), authority(std::move(origin)), ws(lim.maxMessage) {}

    void unwatch() {
        if (watch) loop.removeFdWatch(std::exchange(watch, 0));
    }

    void untimer() {
        if (timer) loop.cancelTimer(std::exchange(timer, 0));
    }

    void stop(bool keep = false) {
        ++epoch;
        unwatch();
        untimer();
        if (!keep) stream.reset();
        http.reset();
        ws = detail::WsDecoder(limits.maxMessage);
        output.clear();
        sent = 0;
        open = closing = receivedClose = false;
        done = {};
        listener = {};
#ifndef _WIN32
        connecting = false;
        addresses.clear();
#endif
    }

    void fail(std::string error) {
        auto completion = std::move(done);
        auto notify = std::move(listener);
        stop();
        if (completion) completion({}, error);
        if (notify) (*notify)(Event::Error, std::move(error));
    }

    void deadline(int timeout) {
        timer = loop.addTimer(timeout, false, [weak = weak_from_this(), id = epoch] {
            if (auto self = weak.lock(); self && self->epoch == id) self->fail("Timeout");
        });
    }

    auto resume() {
        return [weak = weak_from_this(), id = epoch] {
            if (auto self = weak.lock(); self && self->epoch == id) self->pump();
        };
    }

    void wait(Mask mask) {
        watch = loop.addReadinessWatch(stream->fd(), mask, resume());
    }

#ifndef _WIN32
    void connectNext() {
        while (candidate < addresses.size()) {
            auto tcp = std::make_unique<Tcp>();
            if (!tcp->start(addresses[candidate++])) continue;
            stream = std::move(tcp);
            connecting = true;
            wait(Mask::Writable);
            return;
        }
        fail("TCP connection failed");
    }

    bool connected() {
        if (!connecting) return true;
        connecting = false;
        if (static_cast<Tcp&>(*stream).connected()) return true;
        stream.reset();
        connectNext();
        return false;
    }

    void lookup() {
        (void)pool->submit([weak = weak_from_this(), poster = loop.poster(), id = epoch,
                            name = host, service = port] {
            auto items = resolve(name, service);
            poster.post([weak, id, items = std::move(items)]() mutable {
                auto self = weak.lock();
                if (!self || self->epoch != id) return;
                self->addresses = std::move(items);
                self->candidate = 0;
                self->connectNext();
            });
        });
    }
#endif

    bool canStart(int timeout) const {
        return !done && !listener && timeout > 0 && (stream || pool);
    }

    bool start(const Request& request, Done callback, Listener events, int timeout) {
        if (!canStart(timeout)) return false;
        try {
            key = events ? detail::nonce() : std::string{};
            output = detail::requestBytes(request, authority, key, limits.maxQueued);
            http.emplace(limits.maxBody, request.method == "HEAD", bool(events));
            done = std::move(callback);
            if (events) listener = std::make_shared<Listener>(std::move(events));
            deadline(timeout);
            // Schedule DNS through the same gate as an existing transport.
            if (loop.post(resume())) return true;
            stop(true);
            return false;
        } catch (const std::exception&) {
            stop(true);
            return false;
        }
    }

    bool fits(unsigned opcode, View bytes) const {
        auto overhead = bytes.size() <= 125 ? 6u : bytes.size() <= 65535 ? 8u : 14u;
        auto room = limits.maxQueued - (output.size() - sent);
        if (room < overhead || bytes.size() > room - overhead) return false;
        return bytes.size() <= (opcode < 8 ? limits.maxMessage : 125u);
    }

    bool enqueue(unsigned opcode, View bytes) {
        if (!open || closing || !fits(opcode, bytes)) return false;
        output.erase(0, sent);
        sent = 0;
        output += detail::maskedFrame(opcode, bytes);
        if (watch) {
            unwatch();
            if (!loop.post(resume())) {
                stop();
                return false;
            }
        }
        return true;
    }

    void control(const detail::Message& message) {
        if (message.event == Event::Ping && !closing) {
            if (!enqueue(10, message.payload)) throw std::runtime_error("Pong queue full");
        }
        if (message.event != Event::Close) return;
        if (!closing && !enqueue(8, message.payload)) throw std::runtime_error("Close queue full");
        if (!closing) deadline(5000);
        closing = receivedClose = true;
        closePayload = message.payload;
    }

    void messages(View bytes) {
        ws.feed(bytes);
        while (open && !receivedClose) {
            auto message = ws.next();
            if (!message) break;
            control(*message);
            if (!receivedClose) {
                auto notify = listener;
                (*notify)(message->event, std::move(message->payload));
            }
        }
    }

    void completeHttp() {
        auto response = std::move(http->response);
        if (!listener) {
            // A final response can arrive before the request body has been sent.
            if (!output.empty()) response.keepAlive = false;
            auto callback = std::move(done);
            stop(response.keepAlive);
            callback(std::move(response), {});
            return;
        }
        if (!output.empty() || !detail::validUpgrade(response, key))
            throw std::runtime_error("WebSocket upgrade failed");
        auto extra = std::move(http->pending);
        http.reset();
        untimer();
        open = true;
        auto notify = listener;
        (*notify)(Event::Open, {});
        if (open) messages(extra);
    }

    Mask receive() {
        std::array<char, 8192> bytes;
        auto io = stream->read(bytes);
        auto count = checked(io, bytes.size());
        if (!count && hasAny(io.wait)) return io.wait;
        View input(bytes.data(), count);
        if (http) {
            if (http->feed(input, !count)) completeHttp();
        } else {
            if (!count) throw std::runtime_error("Unexpected WebSocket EOF");
            messages(input);
        }
        return Mask::None;
    }

    Mask flush() {
        auto remaining = View(output).substr(sent);
        auto io = stream->write(remaining);
        auto count = checked(io, remaining.size());
        if (!count && !hasAny(io.wait)) throw std::runtime_error("Write failed");
        sent += count;
        if (sent == output.size()) {
            output.clear();
            sent = 0;
        }
        return count ? Mask::None : io.wait;
    }

    void finishClose() {
        auto notify = std::move(listener);
        stop();
        (*notify)(Event::Close, std::move(closePayload));
    }

    Mask transferOnce() {
        Mask writeWait = output.empty() ? Mask::None : flush();
        if (receivedClose) return writeWait;
        Mask readWait = receive();
        // Keep pumping while either direction can make progress. TLS may
        // need either readiness event for each operation.
        if (!hasAny(readWait)) return Mask::None;
        if (!output.empty() && !hasAny(writeWait)) return Mask::None;
        return readWait | writeWait;
    }

    void drive(std::uint64_t id) {
        // Bound each turn even for an always-ready in-memory transport.
        for (int budget = 64; budget && epoch == id; --budget) {
            if (output.empty() && receivedClose) return finishClose();
            Mask blocked = transferOnce();
            if (hasAny(blocked)) return wait(blocked);
        }
        if (id == epoch && !loop.post(resume())) fail("Event loop stopped");
    }

    void pump() {
        unwatch();
        auto id = epoch;
        try {
#ifndef _WIN32
            if (!stream) return lookup();
            if (!connected()) return;
#endif
            drive(id);
        } catch (const std::exception& error) {
            if (id != epoch) throw;
            fail(error.what());
        }
    }
};

Client::Client(EventLoop& loop, ThreadPool& pool, std::string host, std::uint16_t port, Limits lim)
    : state_(std::make_shared<State>(loop, lim, host)) {
#ifdef _WIN32
    (void)pool;
    (void)port;
    throw std::runtime_error("Supply a Transport on Windows");
#else
    auto bareHost = stripBrackets(host);
    if (bareHost.empty() || !port) throw std::invalid_argument("Missing TCP endpoint");
    state_->authority =
        bareHost.find(':') != std::string::npos ? "[" + bareHost + "]" : bareHost;
    state_->authority += ":" + std::to_string(port);
    state_->host = std::move(bareHost);
    state_->port = port;
    state_->pool = &pool;
#endif
}

Client::Client(EventLoop& loop, std::unique_ptr<Transport> stream, std::string authority, Limits lim)
    : state_(std::make_shared<State>(loop, lim, std::move(authority))) {
    if (!stream || stream->fd() < 0) throw std::invalid_argument("Missing transport");
    state_->stream = std::move(stream);
}

Client::~Client() { state_->stop(); }

bool Client::request(Request req, Done done, int timeout) {
    return done && state_->start(req, std::move(done), {}, timeout);
}

bool Client::webSocket(std::string target, Listener events, int timeout) {
    return events && state_->start({"GET", std::move(target), {}, {}}, {}, std::move(events), timeout);
}

bool Client::sendText(View text) {
    return detail::validText(text) && state_->enqueue(1, text);
}

bool Client::sendBinary(View bytes) { return state_->enqueue(2, bytes); }
bool Client::ping(View payload) { return state_->enqueue(9, payload); }

bool Client::close(std::uint16_t code, View reason) {
    if (reason.size() > 123) return false;
    std::string bytes{static_cast<char>(code >> 8), static_cast<char>(code)};
    bytes += reason;
    if (!detail::validClose(bytes) || !state_->enqueue(8, bytes)) return false;
    state_->closing = true;
    state_->deadline(5000);
    return true;
}

void Client::cancel() {
    auto self = state_;
    if (self->done || self->listener) self->fail("Cancelled");
}

} // namespace nuski::net
