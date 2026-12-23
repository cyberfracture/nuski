// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/desktop/dbus_session.h>
#include <nuski/desktop/notification.h>
#include <nuski/desktop/open_external.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <type_traits>
#include <unistd.h>
#include <utility>

namespace {
using namespace nuski;
using namespace nuski::core::dbus;
using namespace nuski::desktop;
using V = Value;

void check(bool ok, int line) {
    if (!ok) {
        std::fprintf(stderr, "D-Bus FD check failed on line %d\n", line);
        std::abort();
    }
}
#define CHECK(condition) check(static_cast<bool>(condition), __LINE__)

static_assert(!std::is_copy_constructible_v<OwnedFd>);
static_assert(!std::is_copy_assignable_v<OwnedFd>);
static_assert(std::is_nothrow_move_constructible_v<OwnedFd>);

int countFds() {
    auto* dir = opendir("/proc/self/fd");
    CHECK(dir);
    int count{};
    while (readdir(dir))
        ++count;
    closedir(dir);
    return count;
}

void withoutLeaks(void (*test)()) {
    auto before = countFds();
    test();
    CHECK(before == countFds());
}

OwnedFd nullFile() {
    OwnedFd file(open("/dev/null", O_RDONLY | O_CLOEXEC));
    CHECK(file.valid());
    return file;
}

void checkCloexec(int fd) {
    auto flags = fcntl(fd, F_GETFD);
    CHECK(flags >= 0 && (flags & FD_CLOEXEC));
}

void checkClosed(int fd) {
    CHECK(fcntl(fd, F_GETFD) == -1 && errno == EBADF);
}

Message fileCall() {
    auto m = Message::call("org.example.Test", "/item", "org.example.Test", "File",
                           {V::array("{sv}", {V::entry("nested", V::unixFd(0))})});
    m.serial = 42;
    m.fds.push_back(nullFile());
    return m;
}

void ownership() {
    auto file = nullFile();
    auto fd = file.get();
    auto second = nullFile();
    auto old = second.get();
    second = std::move(file);
    CHECK(!file.valid() && second.get() == fd);
    checkClosed(old);
    CHECK(second.release() == fd && !second.valid());
    checkCloexec(fd);
    close(fd);

    auto call = fileCall();
    auto copy = call;
    CHECK(copy.fds[0].get() != call.fds[0].get());
    call.fds.clear();
    checkCloexec(copy.fds[0].get());
}

void codec() {
    auto m = fileCall();
    auto frame = encode(m);
    CHECK(!frame.empty());
    CHECK(!decode(frame));
    auto copy = m;
    auto decoded = decode(frame, std::move(copy.fds));
    CHECK(decoded && decoded->fds.size() == 1);
    CHECK(encode(*decoded) == frame);
    auto& index = m.body[0].items[0].items[1].items[0];
    CHECK(index.signature == "h");
    index = V::unixFd(1);
    CHECK(encode(m).empty());
    frame[frame.size() - 4] = 1;
    CHECK(!decode(frame, std::move(decoded->fds)));
    index = V::unixFd(0);
    auto simple = Message::call("org.example.Test", "/item", "org.example.Test", "File", {index});
    simple.serial = 42;
    CHECK(encode(simple).empty());
    simple.fds.emplace_back();
    CHECK(encode(simple).empty());
    simple.fds[0] = nullFile();
    frame = encode(simple);
    CHECK(frame.size() > 12);
    CHECK(frame[frame.size() - 12] == 9 && frame[frame.size() - 8] == 1);
    frame[frame.size() - 8] = 2;
    CHECK(!decode(frame, std::move(simple.fds)));
    for (std::size_t i = 0; i < maxUnixFds; ++i)
        m.fds.push_back(nullFile());
    CHECK(encode(m).empty());
}

struct Pair {
    OwnedFd client, peer;
    explicit Pair(int bufferSize = 0) {
        int sockets[2];
        CHECK(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sockets) == 0);
        client = OwnedFd(sockets[0]);
        peer = OwnedFd(sockets[1]);
        if (bufferSize) {
            // Some sandboxes deny socket tuning. Still require a partial write below.
            CHECK(setsockopt(client.get(), SOL_SOCKET, SO_SNDBUF, &bufferSize, sizeof bufferSize) == 0 ||
                  errno == EPERM);
            CHECK(setsockopt(peer.get(), SOL_SOCKET, SO_RCVBUF, &bufferSize, sizeof bufferSize) == 0 ||
                  errno == EPERM);
        }
    }
};

void readRights(msghdr& msg, std::size_t offset, std::vector<OwnedFd>& fds) {
    CHECK(!(msg.msg_flags & MSG_CTRUNC));
    for (auto* c = CMSG_FIRSTHDR(&msg); c; c = CMSG_NXTHDR(&msg, c)) {
        CHECK(offset == 0);
        CHECK(c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS);
        for (std::size_t i = 0; CMSG_LEN(i + sizeof(int)) <= c->cmsg_len; i += sizeof(int)) {
            int fd;
            std::memcpy(&fd, CMSG_DATA(c) + i, sizeof fd);
            fds.emplace_back(fd);
            checkCloexec(fd);
        }
    }
}

void sendRights(int peer, std::uint8_t byte, std::span<const int> fds) {
    alignas(cmsghdr) unsigned char control[CMSG_SPACE(32 * sizeof(int))]{};
    CHECK(!fds.empty() && fds.size() <= 32);
    iovec io{&byte, 1};
    msghdr msg{};
    msg.msg_iov = &io;
    msg.msg_iovlen = 1;
    msg.msg_control = control;
    msg.msg_controllen = CMSG_SPACE(fds.size_bytes());
    auto* c = CMSG_FIRSTHDR(&msg);
    c->cmsg_level = SOL_SOCKET;
    c->cmsg_type = SCM_RIGHTS;
    c->cmsg_len = CMSG_LEN(fds.size_bytes());
    std::memcpy(CMSG_DATA(c), fds.data(), fds.size_bytes());
    CHECK(sendmsg(peer, &msg, MSG_NOSIGNAL) == 1);
}

struct Bus : Pair {
    using Pair::Pair;
    EventLoop loop;
    DbusSession session{loop, client.release()};
    std::uint32_t serial{100};

    void expect(std::string_view text) {
        CHECK(loop.runOnce(100));
        std::string received(text.size(), ' ');
        auto n = recv(peer.get(), received.data(), received.size(), MSG_DONTWAIT);
        CHECK(n == static_cast<ssize_t>(text.size()) && received == text);
    }

    void write(const void* bytes, std::size_t size) {
        CHECK(::write(peer.get(), bytes, size) == static_cast<ssize_t>(size));
        CHECK(loop.runOnce(100));
    }

    void line(std::string_view text) {
        for (char c : text)
            write(&c, 1);
    }

    void deliver(Message m, std::string sender = ":1.21") {
        m.sender = std::move(sender);
        m.serial = ++serial;
        auto frame = encode(m);
        CHECK(!frame.empty() && m.fds.empty());
        write(frame.data(), frame.size());
    }

    void change(std::string name, std::string oldOwner, std::string newOwner) {
        auto m = Message::call("", "/org/freedesktop/DBus", "org.freedesktop.DBus", "NameOwnerChanged",
                               {V::text(name), V::text(oldOwner), V::text(newOwner)});
        m.type = Type::Signal;
        deliver(m, "org.freedesktop.DBus");
    }

    std::size_t readChunk(std::size_t offset, std::vector<OwnedFd>& fds, std::span<std::uint8_t> data) {
        iovec io{data.data(), data.size()};
        alignas(cmsghdr) unsigned char control[CMSG_SPACE(maxUnixFds * sizeof(int))]{};
        msghdr msg{};
        msg.msg_iov = &io;
        msg.msg_iovlen = 1;
        msg.msg_control = control;
        msg.msg_controllen = sizeof control;
        constexpr int flags = MSG_CMSG_CLOEXEC | MSG_DONTWAIT;
        auto n = recvmsg(peer.get(), &msg, flags);
        if (n < 0 && errno == EAGAIN) {
            CHECK(loop.runOnce(100));
            n = recvmsg(peer.get(), &msg, flags);
        }
        CHECK(n > 0);
        readRights(msg, offset, fds);
        return static_cast<std::size_t>(n);
    }

    Message receive() {
        StreamParser parser;
        std::vector<Message> out;
        std::vector<OwnedFd> fds;
        std::uint8_t buf[8192];
        std::size_t offset = 0;
        while (out.empty()) {
            // Read ordinary calls and the first 1 KiB of a large call one byte at a time.
            auto size = offset < 1024 ? 1 : std::min(sizeof buf, parser.bytesNeeded());
            auto count = readChunk(offset, fds, {buf, size});
            CHECK(parser.feed({buf, count}, out, fds));
            offset += count;
        }
        return std::move(out.front());
    }

    void negotiate() {
        CHECK(!session.supportsUnixFds());
        expect(externalAuth(geteuid()));
        line("OK 1234567890abcdef1234567890abcdef\r\n");
        expect("NEGOTIATE_UNIX_FD\r\n");
    }

    void hello(bool agree = true) {
        negotiate();
        line(agree ? "AGREE_UNIX_FD\r\n" : "REJECTED\r\n");
        expect(beginSession);
        auto call = receive();
        CHECK(call.member == "Hello" && call.fds.empty());
        deliver(call.reply({V::text(":1.5")}), "org.freedesktop.DBus");
        CHECK(session.ready() && session.supportsUnixFds() == agree);
        CHECK(loop.activeTimerCount() == 0);
    }

    void offline() {
        CHECK(!session.ready() && !session.supportsUnixFds());
        CHECK(loop.activeTimerCount() == 0 && loop.activeFdWatchCount() == 0);
    }

    void disconnect() {
        peer = {};
        CHECK(loop.runOnce(100));
        offline();
    }
};

void fragmentedTransfer() {
    Bus bus(4096);
    bus.hello();
    auto call = fileCall();
    constexpr std::size_t large = 2 * 1024 * 1024;
    call.body.push_back(V::text(std::string(large, 'a')));
    int sent = call.fds[0].get();
    int received = -1;
    auto serial = bus.session.call(std::move(call), [&](const Message& m) {
        CHECK(m.type == Type::Return && m.signature() == "hh");
        CHECK(m.fds.size() == 2);
        received = m.fds[0].get();
        checkCloexec(received);
        checkCloexec(m.fds[1].get());
        char byte{};
        CHECK(read(m.fds[1].get(), &byte, 1) == 1 && byte == 0);
        CHECK(read(received, &byte, 1) == 0);
    });
    CHECK(serial);
    CHECK(bus.loop.runOnce(100));
    checkClosed(sent);
    CHECK(bus.loop.activeFdWatchCount() == 2);
    CHECK(bus.session.send(fileCall()));
    auto first = bus.receive();
    CHECK(first.serial == serial && first.fds.size() == 1);
    CHECK(first.body[1].string.size() == large);
    auto second = bus.receive();
    CHECK(second.serial != serial && second.fds.size() == 1);

    auto reply = first.reply({V::unixFd(0), V::unixFd(1)});
    reply.serial = 123;
    reply.fds.push_back(nullFile());
    reply.fds.emplace_back(open("/dev/zero", O_RDONLY | O_CLOEXEC));
    auto frame = encode(reply);
    CHECK(!frame.empty());
    sendRights(bus.peer.get(), frame[0], std::array{reply.fds[0].get(), reply.fds[1].get()});
    CHECK(bus.loop.runOnce(100));
    for (std::size_t i = 1; i < frame.size(); ++i)
        bus.write(&frame[i], 1);
    CHECK(received >= 0);
    checkClosed(received);
    CHECK(bus.session.ready());
}

void rejected() {
    Bus bus;
    CHECK(!bus.session.send(fileCall()));
    bus.hello(false);
    CHECK(!bus.session.call(fileCall()));
    bool failed{};
    auto file = nullFile();
    CHECK(!openFileViaPortal(bus.session, file.get(), "", [&](bool ok) { failed = !ok; }));
    CHECK(failed);
    CHECK(bus.session.send(Message::call("", "/item", "org.example.Test", "Plain")));
    CHECK(bus.receive().member == "Plain");
    sendRights(bus.peer.get(), 'l', std::array{file.get()});
    CHECK(bus.loop.runOnce(100));
    bus.offline();
}

void malformedHandshake() {
    Bus bus;
    bus.negotiate();
    bus.line("AGREE_UNIX_FDS\r\n");
    bus.offline();
}

void truncated() {
    Bus bus;
    bus.hello();
    auto file = nullFile();
    std::array<int, 24> fds;
    fds.fill(file.get());
    sendRights(bus.peer.get(), 'l', fds);
    CHECK(bus.loop.runOnce(100));
    bus.offline();
}

void underflow() {
    Bus bus;
    bus.hello();
    auto frame = encode(fileCall());
    auto file = nullFile();
    // A later frame with rights is already readable when the short frame arrives.
    CHECK(::write(bus.peer.get(), frame.data(), frame.size()) == static_cast<ssize_t>(frame.size()));
    sendRights(bus.peer.get(), 'l', std::array{file.get()});
    CHECK(bus.loop.runOnce(100));
    bus.offline();
}

void surplus() {
    Bus bus;
    bus.hello();
    auto frame = encode(fileCall());
    auto file = nullFile();
    sendRights(bus.peer.get(), frame.front(), std::array{file.get(), file.get()});
    bus.write(frame.data() + 1, frame.size() - 1);
    bus.offline();
}

void interrupted() {
    Bus bus;
    bus.hello();
    auto file = nullFile();
    sendRights(bus.peer.get(), 'l', std::array{file.get()});
    CHECK(bus.loop.runOnce(100));
    CHECK(bus.session.send(fileCall()));
    bus.disconnect();
}

void teardown() {
    Bus bus;
    bus.hello();
    auto file = nullFile();
    sendRights(bus.peer.get(), 'l', std::array{file.get()});
    CHECK(bus.loop.runOnce(100));
    CHECK(bus.session.send(fileCall()));
}

constexpr auto portal = "org.freedesktop.portal.Desktop";
constexpr auto portalPath = "/org/freedesktop/portal/desktop";
constexpr auto firstHandle = "/org/freedesktop/portal/desktop/request/1_5/first";
constexpr auto secondHandle = "/org/freedesktop/portal/desktop/request/1_5/second";

Message response(std::string path, unsigned code, std::vector<V> results = {}) {
    auto m = Message::call("", std::move(path), "org.freedesktop.portal.Request", "Response",
                           {V::number('u', code), V::array("{sv}", std::move(results))});
    m.type = Type::Signal;
    return m;
}

void checkMatches(Bus& bus) {
    auto response = bus.receive();
    CHECK(response.member == "AddMatch");
    CHECK(response.body[0].string.find("org.freedesktop.portal.Request") != std::string::npos);
    auto owner = bus.receive();
    CHECK(owner.member == "AddMatch");
    CHECK(owner.body[0].string.find("NameOwnerChanged") != std::string::npos);
}

void checkPortal(const Message& m, std::string_view member, std::string_view signature) {
    CHECK(m.destination == portal && m.path == portalPath);
    CHECK(m.member == member && m.signature() == signature);
    CHECK(m.body[0].string == "x11:abc");
    if (member == "OpenFile") {
        CHECK(m.interface == "org.freedesktop.portal.OpenURI");
    } else {
        CHECK(m.interface == "org.freedesktop.portal.Print");
        CHECK(m.body[1].string == "Document");
    }
}

void openFile() {
    Bus bus;
    bus.hello();
    std::vector<bool> results;
    auto done = [&](bool ok) { results.push_back(ok); };
    auto file = nullFile();
    CHECK(openFileViaPortal(bus.session, file.get(), "x11:abc", done));
    checkCloexec(file.get());
    file = {};
    checkMatches(bus);
    auto open = bus.receive();
    checkPortal(open, "OpenFile", "sha{sv}");
    CHECK(open.fds.size() == 1 && open.body[1].bits == 0);
    bus.deliver(response(firstHandle, 1), ":1.99");
    bus.deliver(response(secondHandle, 1));
    bus.deliver(response(firstHandle, 0));
    CHECK(results.empty());
    bus.deliver(open.reply({V::text(firstHandle, 'o')}));
    CHECK(results == std::vector<bool>{true});
    bus.deliver(response(firstHandle, 1));
    CHECK(results.size() == 1);

    CHECK(openFileViaPortal(bus.session, open.fds[0].get(), "", done));
    auto error = bus.receive().reply();
    error.type = Type::Error;
    error.error = "org.freedesktop.portal.Error.Failed";
    bus.deliver(error);
    CHECK(results == std::vector<bool>({true, false}));
    CHECK(!openFileViaPortal(bus.session, -1, "", done));
    CHECK(results == std::vector<bool>({true, false, false}));
}

void preparePrint(Bus& bus, std::vector<bool>& results) {
    auto file = nullFile();
    CHECK(printPdfViaPortal(bus.session, file.get(), "Document", "x11:abc",
                            [&](bool ok) { results.push_back(ok); }));
    checkCloexec(file.get());
    file = {};
    checkMatches(bus);
    auto prepare = bus.receive();
    checkPortal(prepare, "PreparePrint", "ssa{sv}a{sv}a{sv}");
    CHECK(prepare.fds.empty());
    bus.deliver(prepare.reply({V::text(firstHandle, 'o')}));
    CHECK(results.empty());
}

void printFile() {
    Bus bus;
    bus.hello();
    std::vector<bool> results;
    preparePrint(bus, results);
    bus.deliver(response(firstHandle, 1), ":1.22");
    bus.deliver(response(secondHandle, 1));
    CHECK(results.empty());
    bus.deliver(response(firstHandle, 0, {V::entry("token", V::number('u', 313))}));
    auto print = bus.receive();
    checkPortal(print, "Print", "ssha{sv}");
    CHECK(print.fds.size() == 1 && print.body[2].bits == 0);
    auto& token = print.body[3].items[0];
    CHECK(token.items[0].string == "token");
    CHECK(token.items[1].items[0].signature == "u" && token.items[1].items[0].bits == 313);
    bus.deliver(print.reply({V::text(secondHandle, 'o')}));
    bus.deliver(response(firstHandle, 1));
    CHECK(results.empty());
    bus.deliver(response(secondHandle, 0));
    bus.disconnect();
    CHECK(results == std::vector<bool>{true});
}

void failedPrint() {
    for (int mode = 0; mode < 4; ++mode) {
        Bus bus;
        bus.hello();
        std::vector<bool> results;
        preparePrint(bus, results);
        if (mode == 0)
            bus.deliver(response(firstHandle, 1));
        else if (mode == 1)
            bus.deliver(response(firstHandle, 0, {V::entry("token", V::text("invalid"))}));
        else if (mode == 2)
            bus.disconnect();
        else
            bus.change(portal, ":1.21", "");
        CHECK(results == std::vector<bool>{false});
    }
}

void portalLostBeforeReply() {
    for (auto next : {"", ":1.22"}) {
        Bus bus;
        bus.hello();
        auto file = nullFile();
        std::vector<bool> results;
        auto before = countFds();
        CHECK(printPdfViaPortal(bus.session, file.get(), "Document", "x11:abc",
                                [&](bool ok) { results.push_back(ok); }));
        checkMatches(bus);
        auto prepare = bus.receive();
        checkPortal(prepare, "PreparePrint", "ssa{sv}a{sv}a{sv}");
        bus.change(portal, "", ":1.21");
        CHECK(results.empty());
        bus.change(portal, ":1.21", next);
        CHECK(results == std::vector<bool>{false});
        CHECK(countFds() == before);
        bus.deliver(prepare.reply({V::text(firstHandle, 'o')}));
        bus.deliver(response(firstHandle, 0, {V::entry("token", V::number('u', 313))}));
        CHECK(bus.loop.activeFdWatchCount() == 1);
        bus.disconnect();
        CHECK(results.size() == 1);
    }
}

void notificationReplyBeforeAcquisition() {
    Bus bus;
    bus.hello();
    DesktopNotification note(bus.session);
    CHECK(bus.receive().member == "AddMatch");
    CHECK(bus.receive().member == "AddMatch");
    std::vector<std::uint32_t> ids;
    auto record = [&](std::uint32_t id) { ids.push_back(id); };
    CHECK(note.send({}, record));
    CHECK(note.send({}, record));
    auto first = bus.receive();
    auto pending = bus.receive();
    bus.deliver(first.reply({V::number('u', 17)}), ":1.8");
    bus.change("org.freedesktop.Notifications", "", ":1.8");
    bus.deliver(pending.reply({V::number('u', 18)}), ":1.8");
    CHECK(ids == std::vector<std::uint32_t>({17, 18}));
    CHECK(note.close(17));
    CHECK(bus.receive().member == "CloseNotification");
    bus.change("org.freedesktop.Notifications", ":1.8", "");
    CHECK(!note.close(18));
}

void cancelOnDestruction() {
    std::vector<bool> results;
    {
        Bus bus;
        bus.hello();
        preparePrint(bus, results);
    }
    CHECK(results.empty());
}
} // namespace

int main() {
    for (auto test : {ownership, codec, fragmentedTransfer, rejected, malformedHandshake, truncated,
                      underflow, surplus, interrupted, teardown, openFile, printFile, failedPrint,
                      portalLostBeforeReply, notificationReplyBeforeAcquisition, cancelOnDestruction})
        withoutLeaks(test);
}
