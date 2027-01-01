// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "nuski/core/single_instance.h"
#include "nuski/core/file_lock.h"
#include "nuski/core/fs.h"
#include "nuski/core/process.h"

#include <chrono>
#include <cstdlib>
#include <iostream>
#include <thread>
#include <utility>

#ifndef _WIN32
#include <cstring>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#endif

namespace {

namespace fs = std::filesystem;
using namespace nuski::core;
using namespace std::chrono_literals;
using Role = InstanceRole;
using Mode = InstanceMode;

void check(bool ok, const char* condition, int line) {
    if (ok) return;
    std::cerr << "Single instance check failed at line " << line << ": " << condition << '\n';
    std::abort();
}

#define CHECK(expression) check(static_cast<bool>(expression), #expression, __LINE__)

struct Workspace {
    fs::path path = fs::temp_directory_path() / ("nuski-test-" + uuidV4());
    Workspace() { CHECK(fs::create_directory(path)); }
    ~Workspace() {
        std::error_code ignored;
        fs::remove_all(path, ignored);
    }
};

InstanceRequest receive(SingleInstance& primary) {
    const auto deadline = std::chrono::steady_clock::now() + 3s;
    for (;;) {
        if (auto request = primary.poll()) return std::move(*request);
        CHECK(std::chrono::steady_clock::now() < deadline);
        std::this_thread::sleep_for(1ms);
    }
}

void testClaims(const fs::path& root) {
    const auto file = root / "session" / "instance.lock";
    SingleInstance owner, second;
    CHECK(!owner.isPrimary());
    CHECK(!owner.poll());
    CHECK(owner.claim(file) == Role::Primary);
    CHECK(owner.isPrimary());
    CHECK(owner.claim(file) == Role::Unavailable);
    CHECK(owner.isPrimary());
    std::string reply;
    CHECK(!owner.forward("unexpected", reply));
    const auto endpoint = owner.endpoint();
    CHECK(second.claim(file) == Role::Secondary);
    CHECK(second.endpoint() == endpoint);
    CHECK(!second.isPrimary());
    CHECK(!second.poll());
    second.close();
    owner.close();
    owner.close();
    CHECK(!owner.isPrimary());
    CHECK(fs::is_regular_file(file));
#ifndef _WIN32
    CHECK(!fs::exists(endpoint));
    CHECK(!fs::exists(endpoint.parent_path()));
#endif
    CHECK(second.claim(file) == Role::Primary);
    CHECK(owner.claim(root / "other" / "instance.lock") == Role::Primary);
}

void testExclusive(const fs::path& root) {
    SingleInstance desktop, driver;
    const auto file = root / "stdio.lock";
    std::string error, reply;
    CHECK(desktop.claim(file) == Role::Primary);
    CHECK(driver.claim(file, Mode::Exclusive, 0, &error) == Role::Unavailable);
    CHECK(!error.empty());
    CHECK(!driver.forward("no activation", reply));
    CHECK(!desktop.poll());
    desktop.close();
    CHECK(driver.claim(file, Mode::Exclusive) == Role::Primary);
    CHECK(driver.endpoint().empty());
    CHECK(!driver.poll());
    CHECK(desktop.claim(file, Mode::Activate, 0, &error) == Role::Unavailable);
    CHECK(!error.empty());
    CHECK(!desktop.forward("no listener", reply));
    CHECK(!driver.poll());
}

int secondaryProcess(const fs::path& file) {
    SingleInstance instance;
    if (instance.claim(file, Mode::Exclusive) != Role::Unavailable) return 1;
    if (instance.claim(file) != Role::Secondary) return 2;
    std::string reply;
    if (!instance.forward("show", reply, 4000)) return 3;
    return reply == "accepted" ? 0 : 4;
}

void testOtherProcess(const fs::path& root, const fs::path& executable) {
    SingleInstance owner;
    const auto file = root / "profile with spaces" / "session.lock";
    CHECK(owner.claim(file) == Role::Primary);
    std::jthread child([&] {
        CHECK(Process::run(executable, {"--activate", file.string()}) == 0);
    });
    auto request = receive(owner);
    CHECK(request.payload == "show");
    CHECK(request.peer.send("accepted", 0));
    child.join();
    CHECK(!owner.poll());
}

void testAcknowledgements(const fs::path& root) {
    const auto file = root / "ack.lock";
    SingleInstance owner, sender;
    CHECK(owner.claim(file) == Role::Primary);
    CHECK(sender.claim(file) == Role::Secondary);
    const std::string data("doc\0\npath", 9);
    for (const auto* ack : {"ok", "Cannot replace the active document"}) {
        std::string reply;
        std::jthread client([&] { CHECK(sender.forward(data, reply, 4000)); });
        auto request = receive(owner);
        CHECK(request.payload == data);
        CHECK(request.peer.send(ack, 0));
        client.join();
        CHECK(reply == ack);
    }
    CHECK(!owner.poll());
}

void activated(SingleInstance& owner, SingleInstance& sender, std::string_view message) {
    std::string reply;
    std::jthread client([&] { CHECK(sender.forward(message, reply, 4000)); });
    auto request = receive(owner);
    CHECK(request.payload == message);
    CHECK(request.peer.send("ok", 0));
    client.join();
    CHECK(reply == "ok");
}

void testShutdown(const fs::path& root) {
    SingleInstance owner, sender, next;
    auto file = root / "stop.lock";
    CHECK(owner.claim(file) == Role::Primary);
    CHECK(sender.claim(file) == Role::Secondary);
    owner.stopAccepting();
    CHECK(owner.isPrimary());
    CHECK(!owner.poll());
    std::string reply;
    CHECK(!sender.forward("stale", reply, 100));
    CHECK(next.claim(file, Mode::Activate, 0) == Role::Unavailable);
    std::jthread shutdown([&] {
        std::this_thread::sleep_for(50ms);
        owner.close();
    });
    CHECK(next.claim(file, Mode::Activate, 3000) == Role::Primary);
    CHECK(!next.poll());
}

void testReady(const fs::path& root) {
    SingleInstance owner, sender;
    auto file = root / "ready.lock";
    CHECK(owner.claim(file) == Role::Primary);
    CHECK(sender.claim(file) == Role::Secondary);
    CHECK(!owner.poll()); // A connected client has not yet sent a frame.
    activated(owner, sender, "open");
    std::string reply;
    CHECK(!owner.poll());
    CHECK(!sender.forward(std::string(LocalSocket::maxMessageBytes + 1, 'x'), reply));
    CHECK(!owner.poll());
}

void testRetry(const fs::path& root) {
    // Hold the file before opening a listener, as during a slow primary startup.
    const auto file = root / "startup.lock";
    SingleInstance owner;
    CHECK(owner.claim(file) == Role::Primary);
    const auto endpoint = owner.endpoint();
    owner.close();

    FileLock starting(file);
    CHECK(starting.tryLock());
    LocalServer server;
    SingleInstance sender;
    CHECK(sender.claim(file, Mode::Activate, 0) == Role::Unavailable);
    std::jthread startup([&] {
        std::this_thread::sleep_for(60ms);
        CHECK(server.listen(endpoint, Framing::LengthPrefixed));
    });
    std::string error;
    CHECK(sender.claim(file, Mode::Activate, 2000, &error) == Role::Secondary);
    CHECK(error.empty());
    startup.join();
    auto request = server.accept(1000);
    CHECK(request);
    std::string reply;
    std::jthread send([&] { CHECK(!sender.forward("once", reply, 100, &error)); });
    CHECK(request->receive(1000) == "once");
    send.join();
    CHECK(!error.empty());
    CHECK(!server.accept(0)); // Timing out on the reply must not resend the request.
    request->close();
    server.close();
    starting.unlock();
    CHECK(owner.claim(file) == Role::Primary);
}

void testLongPath(const fs::path& root) {
    const auto profile = root / std::string(106, 'x');
    const auto file = profile / "editor.lock";
    SingleInstance owner, sender;
    CHECK(owner.claim(file) == Role::Primary);
    CHECK(sender.claim(profile / "." / file.filename()) == Role::Secondary);
    CHECK(owner.endpoint() == sender.endpoint());
    CHECK(!owner.poll());
    activated(owner, sender, "long path");
#ifndef _WIN32
    sender.close();
    fs::create_directory_symlink(profile, root / "link");
    CHECK(sender.claim(root / "link" / file.filename()) == Role::Secondary);
    CHECK(sender.endpoint() == owner.endpoint());
    sender.close();
    fs::create_hard_link(file, root / "alias.lock");
    CHECK(sender.claim(root / "alias.lock") == Role::Secondary);
    CHECK(sender.endpoint() == owner.endpoint());
#endif
}

void testInvalid(const fs::path& root) {
    SingleInstance instance;
    std::string error;
    CHECK(instance.claim({}, Mode::Activate, 1000, &error) == Role::Unavailable);
    CHECK(!error.empty());
    CHECK(instance.claim(root) == Role::Unavailable);
    CHECK(instance.claim(root / std::string("name\0part", 9)) == Role::Unavailable);
    CHECK(!fs::exists(root / "name"));
    CHECK(instance.claim(root / "invalid", Mode::Activate, -1) == Role::Unavailable);
    CHECK(instance.claim(root / "valid.lock", Mode::Activate, 0, &error) == Role::Primary);
    CHECK(error.empty());
}

#ifndef _WIN32
void testPrivateChannel(const fs::path& root) {
    const auto file = root / "private.lock";
    SingleInstance instance, second;
    CHECK(instance.claim(file) == Role::Primary);
    const auto endpoint = instance.endpoint();
    struct stat status{};
    CHECK(::lstat(endpoint.parent_path().c_str(), &status) == 0);
    CHECK(status.st_uid == ::geteuid());
    CHECK((status.st_mode & 0777) == 0700);
    CHECK(::lstat(endpoint.c_str(), &status) == 0);
    CHECK((status.st_mode & 0777) == 0600);
    fs::permissions(endpoint.parent_path(), fs::perms::group_read, fs::perm_options::add);
    CHECK(second.claim(file, Mode::Activate, 0) == Role::Unavailable);
    instance.close();
    fs::create_symlink(file, root / "symlink.lock");
    CHECK(second.claim(root / "symlink.lock") == Role::Unavailable);
}

void testPartialFrame(const fs::path& root) {
    SingleInstance receiver, next;
    const auto file = root / "pending.lock";
    CHECK(receiver.claim(file) == Role::Primary);
    const auto endpoint = receiver.endpoint();
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    CHECK(endpoint.native().size() < sizeof(address.sun_path));
    std::memcpy(address.sun_path, endpoint.c_str(), endpoint.native().size() + 1);
    const int slow = ::socket(AF_UNIX, SOCK_STREAM, 0);
    CHECK(slow >= 0);
    CHECK(::connect(slow, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) == 0);
    CHECK(::send(slow, "\x05\0\0\0he", 6, 0) == 6);
    CHECK(!receiver.poll());
    CHECK(next.claim(file) == Role::Secondary);
    activated(receiver, next, "ready");
    CHECK(::send(slow, "llo", 3, 0) == 3);
    CHECK(receive(receiver).payload == "hello");
    ::close(slow);
    CHECK(!receiver.poll());
}
#endif

} // namespace

int main(int argc, char** argv) {
    if (argc == 3 && std::string_view(argv[1]) == "--activate") return secondaryProcess(argv[2]);
    Workspace root;
    testOtherProcess(root.path, fs::absolute(argv[0]));
    testClaims(root.path);
    testExclusive(root.path);
    testAcknowledgements(root.path);
    testReady(root.path);
    testShutdown(root.path);
    testRetry(root.path);
    testLongPath(root.path);
    testInvalid(root.path);
#ifndef _WIN32
    testPrivateChannel(root.path);
    testPartialFrame(root.path);
#endif
}
