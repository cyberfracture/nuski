// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/desktop/dbus_session.h>

#include <utility>
#ifdef __linux__
#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <unordered_map>
#include <unordered_set>
#endif

namespace nuski::desktop {
using namespace core::dbus;
namespace {
constexpr auto bus = "org.freedesktop.DBus";
constexpr auto busPath = "/org/freedesktop/DBus";
#ifdef __linux__
Message busCall(std::string method, std::vector<Value> args = {}) {
    return Message::call(bus, busPath, bus, std::move(method), std::move(args));
}

std::vector<UnixAddress> addresses(std::string_view address) {
    if (!address.empty())
        return parseUnixAddresses(address);
    if (auto env = std::getenv("DBUS_SESSION_BUS_ADDRESS"); env && *env)
        return parseUnixAddresses(env);
    if (auto dir = std::getenv("XDG_RUNTIME_DIR"); dir && *dir)
        return {{std::string(dir) + "/bus", false}};
    return {};
}

int openSocket(const UnixAddress& address) {
    sockaddr_un dest{};
    if (address.name.size() >= sizeof dest.sun_path)
        return -1;
    dest.sun_family = AF_UNIX;
    std::memcpy(dest.sun_path + address.abstract, address.name.data(), address.name.size());
    auto len = static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + address.name.size() + 1);
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd < 0)
        return -1;
    if (connect(fd, reinterpret_cast<sockaddr*>(&dest), len) == 0 || errno == EINPROGRESS)
        return fd;
    close(fd);
    return -1;
}

bool transient() {
    return errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK;
}

struct ControlBuffer {
    alignas(cmsghdr) unsigned char data[CMSG_SPACE(maxUnixFds * sizeof(int))]{};

    void attach(msghdr& msg, const std::vector<OwnedFd>& fds) {
        msg.msg_control = data;
        msg.msg_controllen = CMSG_SPACE(fds.size() * sizeof(int));
        auto* c = CMSG_FIRSTHDR(&msg);
        c->cmsg_level = SOL_SOCKET;
        c->cmsg_type = SCM_RIGHTS;
        c->cmsg_len = CMSG_LEN(fds.size() * sizeof(int));
        for (std::size_t i = 0; i < fds.size(); ++i) {
            int fd = fds[i].get();
            std::memcpy(CMSG_DATA(c) + i * sizeof(int), &fd, sizeof fd);
        }
    }
};

// Adopt even the partial set delivered on MSG_CTRUNC before checking for errors.
bool collectRights(msghdr& msg, std::vector<OwnedFd>& incoming) {
    for (auto* c = CMSG_FIRSTHDR(&msg); c; c = CMSG_NXTHDR(&msg, c)) {
        if (c->cmsg_level != SOL_SOCKET || c->cmsg_type != SCM_RIGHTS)
            continue;
        for (std::size_t i = 0; CMSG_LEN(i + sizeof(int)) <= c->cmsg_len; i += sizeof(int)) {
            int fd;
            std::memcpy(&fd, CMSG_DATA(c) + i, sizeof fd);
            incoming.emplace_back(fd);
        }
    }
    return !(msg.msg_flags & MSG_CTRUNC) && incoming.size() <= maxUnixFds;
}

struct OutgoingQueue {
    struct Frame {
        Bytes bytes;
        std::vector<OwnedFd> fds;
        std::size_t offset{};
    };
    std::deque<Frame> frames;
    std::size_t bytes{};

    bool empty() const { return frames.empty(); }

    void clear() {
        frames.clear();
        bytes = 0;
    }

    bool push(Bytes data, std::vector<OwnedFd> fds = {}) {
        if (data.empty() || data.size() + bytes > 2 * maxMessageSize || frames.size() >= 4096)
            return false;
        frames.push_back({std::move(data), std::move(fds)});
        bytes += frames.back().bytes.size();
        return true;
    }

    bool write(int socket) {
        auto& frame = frames.front();
        iovec io{frame.bytes.data() + frame.offset, frame.bytes.size() - frame.offset};
        msghdr msg{};
        msg.msg_iov = &io;
        msg.msg_iovlen = 1;
        ControlBuffer control;
        if (frame.offset == 0 && !frame.fds.empty())
            control.attach(msg, frame.fds);
        auto n = sendmsg(socket, &msg, MSG_NOSIGNAL | MSG_DONTWAIT);
        if (n <= 0)
            return n < 0 && transient();
        frame.fds.clear();
        frame.offset += static_cast<std::size_t>(n);
        if (frame.offset == frame.bytes.size()) {
            bytes -= frame.bytes.size();
            frames.pop_front();
        }
        return true;
    }
};
#endif
} // namespace

#ifdef __linux__
struct DbusSession::Impl : std::enable_shared_from_this<Impl> {
    enum class Phase { Offline, Connecting, Auth, Negotiate, Hello, Ready };
    Phase phase{Phase::Offline};
    EventLoop& loop;
    DbusSession& owner;
    int fd{-1};
    EventLoop::FdWatchId readWatch{}, writeWatch{};
    EventLoop::TimerId handshakeTimer{};
    std::string auth;
    StreamParser parser;
    OutgoingQueue outgoing, deferred;
    std::vector<OwnedFd> incoming;
    bool unixFdCapable_{};
    static constexpr std::uint32_t helloSerial = 1;
    std::uint32_t serial{helloSerial};
    std::unordered_map<std::uint32_t, Reply> pending;
    std::unordered_set<std::string> matches;

    Impl(EventLoop& loop, DbusSession& owner) : loop(loop), owner(owner) {}
    ~Impl() { stop(false); }

    void start(std::string_view address) {
        for (const auto& candidate : addresses(address)) {
            int socket = openSocket(candidate);
            if (socket >= 0)
                return attach(socket);
        }
    }

    void attach(int socket, bool connected = false) {
        fd = socket;
        if (fd < 0)
            return;
        phase = Phase::Connecting;
        handshakeTimer = loop.addTimer(10000, false, [weak = weak_from_this()] {
            if (auto self = weak.lock())
                self->stop();
        });
        if (connected)
            startAuth();
        armWrite();
    }

    void stop(bool notify = true) {
        if (phase == Phase::Offline)
            return;
        unixFdCapable_ = false;
        phase = Phase::Offline;
        if (handshakeTimer)
            loop.cancelTimer(std::exchange(handshakeTimer, 0));
        if (readWatch)
            loop.removeFdWatch(std::exchange(readWatch, 0));
        if (writeWatch)
            loop.removeFdWatch(std::exchange(writeWatch, 0));
        if (fd >= 0)
            close(std::exchange(fd, -1));
        parser.reset();
        incoming.clear();
        deferred.clear();
        outgoing.clear();
        // A pending callback may hold the last reference to the session.
        // Release those captures only after the final access to owner.
        auto cancelled = std::move(pending);
        if (notify)
            owner.disconnected.emit();
    }

    void armWrite() {
        if (!writeWatch)
            writeWatch = loop.addReadinessWatch(fd, ReadinessMask::Writable, [weak = weak_from_this()] {
                if (auto self = weak.lock())
                    self->writeReady();
            });
    }

    bool finishConnect() {
        int error{};
        socklen_t len = sizeof error;
        if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &len) < 0 || error)
            return false;
        startAuth();
        return true;
    }

    void startAuth() {
        phase = Phase::Auth;
        auto request = externalAuth(geteuid());
        outgoing.push(Bytes(request.begin(), request.end()));
        readWatch = loop.addReadinessWatch(fd, ReadinessMask::Readable, [weak = weak_from_this()] {
            if (auto self = weak.lock())
                self->readReady();
        });
    }

    void writeReady() {
        if (phase == Phase::Connecting && !finishConnect())
            return stop();
        if (!outgoing.empty() && !outgoing.write(fd))
            return stop();
        if (writeWatch && outgoing.empty())
            loop.removeFdWatch(std::exchange(writeWatch, 0));
    }

    std::uint32_t nextSerial() {
        do {
            ++serial;
        } while (serial <= helloSerial || pending.contains(serial));
        return serial;
    }

    std::uint32_t enqueue(Message& message, Reply cb) {
        if (fd < 0 || pending.size() >= 4096)
            return 0;
        if (!message.fds.empty() && !unixFdCapable_)
            return 0;
        message.serial = nextSerial();
        auto frame = encode(message);
        auto& buffer = phase == Phase::Ready ? outgoing : deferred;
        if (!buffer.push(std::move(frame), std::move(message.fds)))
            return 0;
        if (cb)
            pending.emplace(serial, std::move(cb));
        if (phase == Phase::Ready)
            armWrite();
        return serial;
    }

    bool authLine() {
        if (!outgoing.empty())
            return false;
        if (phase == Phase::Auth) {
            if (!authAccepted(auth))
                return false;
            phase = Phase::Negotiate;
            constexpr std::string_view request = "NEGOTIATE_UNIX_FD\r\n";
            return outgoing.push(Bytes(request.begin(), request.end()));
        }
        unixFdCapable_ = auth == "AGREE_UNIX_FD\r\n";
        auto command = auth.substr(0, auth.find_first_of(" \r"));
        if (!unixFdCapable_ && command != "ERROR" && command != "REJECTED")
            return false;
        phase = Phase::Hello;
        auto hello = busCall("Hello");
        hello.serial = helloSerial;
        return outgoing.push(Bytes(beginSession.begin(), beginSession.end())) && outgoing.push(encode(hello));
    }

    bool authenticate(std::span<const std::uint8_t> data) {
        while (!data.empty()) {
            auth += static_cast<char>(data.front());
            data = data.subspan(1);
            if (auth.size() > 256)
                return false;
            if (!auth.ends_with("\r\n"))
                continue;
            if (!data.empty() || !authLine())
                return false;
            auth.clear();
            armWrite();
        }
        return true;
    }

    void acceptHello(const Message& m) {
        if (m.replySerial != helloSerial)
            return;
        if (!outgoing.empty() || m.type != Type::Return || m.signature() != "s" ||
            !m.body[0].string.starts_with(':'))
            return stop();
        loop.cancelTimer(std::exchange(handshakeTimer, 0));
        phase = Phase::Ready;
        std::swap(outgoing, deferred);
        if (!outgoing.empty())
            armWrite();
    }

    void dispatch(const Message& m) {
        if (phase == Phase::Hello)
            return acceptHello(m);
        if (m.type == Type::Signal)
            return owner.signalReceived.emit(m);
        if (m.type == Type::Call)
            return owner.methodReceived.emit(m);
        auto node = pending.extract(m.replySerial);
        if (!node.empty())
            node.mapped()(m);
    }

    bool consume(std::span<const std::uint8_t> data) {
        if (!incoming.empty() && (!unixFdCapable_ || phase != Phase::Ready))
            return false;
        if (phase == Phase::Auth || phase == Phase::Negotiate)
            return authenticate(data);
        std::vector<Message> messages;
        if (!parser.feed(data, messages, incoming))
            return false;
        for (const auto& m : messages) {
            dispatch(m);
            if (fd < 0)
                break;
        }
        return true;
    }

    bool readChunk() {
        std::uint8_t buf[16384];
        // Stop at the fixed header and frame end, even when several frames
        // are readable. A later frame's rights must never satisfy an earlier one.
        auto limit = phase == Phase::Auth || phase == Phase::Negotiate ? sizeof buf : parser.bytesNeeded();
        iovec io{buf, std::min(sizeof buf, limit)};
        ControlBuffer control;
        msghdr msg{};
        msg.msg_iov = &io;
        msg.msg_iovlen = 1;
        msg.msg_control = control.data;
        msg.msg_controllen = sizeof control.data;
        incoming.reserve(incoming.size() + maxUnixFds);
        auto n = recvmsg(fd, &msg, MSG_DONTWAIT | MSG_CMSG_CLOEXEC);
        if (n < 0 && transient())
            return false;
        if (n < 0 || !collectRights(msg, incoming) || !n || !consume({buf, static_cast<std::size_t>(n)})) {
            stop();
            return false;
        }
        return fd >= 0;
    }

    void readReady() {
        for (int i = 0; i < 16 && fd >= 0; ++i)
            if (!readChunk())
                break;
    }
};

DbusSession::DbusSession(EventLoop& loop, std::string_view address)
    : impl_(std::make_shared<Impl>(loop, *this)) {
    impl_->start(address);
}
DbusSession::DbusSession(EventLoop& loop, int connectedFd)
    : impl_(std::make_shared<Impl>(loop, *this)) {
    impl_->attach(connectedFd, true);
}
DbusSession::~DbusSession() { impl_->stop(false); }
bool DbusSession::supportsUnixFds() const noexcept { return impl_->unixFdCapable_; }
bool DbusSession::ready() const noexcept { return impl_->phase == Impl::Phase::Ready; }

std::uint32_t DbusSession::call(Message m, Reply cb) {
    if (m.type != Type::Call || (cb && (m.flags & 1)))
        return 0;
    return impl_->enqueue(m, std::move(cb));
}
bool DbusSession::send(Message m) { return impl_->enqueue(m, {}) != 0; }

bool DbusSession::addMatch(std::string rule) {
    if (impl_->matches.contains(rule))
        return impl_->fd >= 0;
    if (!call(busCall("AddMatch", {Value::text(rule)})))
        return false;
    impl_->matches.insert(std::move(rule));
    return true;
}
#else
DbusSession::DbusSession(EventLoop&, std::string_view) {}
DbusSession::~DbusSession() = default;
bool DbusSession::supportsUnixFds() const noexcept { return false; }
bool DbusSession::ready() const noexcept { return false; }
std::uint32_t DbusSession::call(Message, Reply) { return 0; }
bool DbusSession::send(Message) { return false; }
bool DbusSession::addMatch(std::string) { return false; }
#endif

bool DbusSession::watchName(std::string name) {
    if (name.find_first_of("'\\") != std::string::npos)
        return false;
    return addMatch("type='signal',sender='org.freedesktop.DBus',interface='org.freedesktop.DBus',"
                    "member='NameOwnerChanged',arg0='" + name + "'");
}

bool DbusSession::isNameOwnerChanged(const Message& m, std::string_view name) {
    return m.type == Type::Signal && m.sender == bus && m.interface == bus && m.path == busPath &&
           m.member == "NameOwnerChanged" && m.signature() == "sss" && m.body[0].string == name;
}
} // namespace nuski::desktop
