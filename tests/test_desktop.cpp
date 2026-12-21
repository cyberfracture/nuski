// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/desktop/notification.h>
#include <nuski/desktop/open_external.h>
#include <nuski/desktop/tray.h>
#include <cstdio>
#include <cstdlib>
#ifdef __linux__
#include <cerrno>
#include <utility>
#include <deque>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace {
using namespace nuski;
using namespace nuski::desktop;

void check(bool ok, int line) {
    if (!ok) {
        std::fprintf(stderr, "desktop check failed on line %d\n", line);
        std::abort();
    }
}
#define CHECK(condition) check(static_cast<bool>(condition), __LINE__)

void invalidTargets() {
    CHECK(!openExternal(""));
    CHECK(!openExternal("   "));
    CHECK(!openExternal("--help"));
    CHECK(!openExternal("https://example.org/\n"));
    CHECK(!openExternal(std::string_view("file\0name", 9)));
}

#ifdef __linux__
using namespace nuski::core::dbus;
using V = Value;
constexpr auto busName = "org.freedesktop.DBus";
constexpr auto notifications = "org.freedesktop.Notifications";
constexpr auto watcher = "org.kde.StatusNotifierWatcher";

struct Bus {
    EventLoop loop;
    int client{-1}, peer{-1};
    StreamParser parser;
    std::deque<Message> inbox;
    std::uint32_t serial{100};

    Bus() {
        int pair[2];
        CHECK(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair) == 0);
        client = pair[0];
        peer = pair[1];
    }
    int takeClient() { return std::exchange(client, -1); }
    ~Bus() {
        if (client >= 0)
            close(client);
        if (peer >= 0)
            close(peer);
    }

    void expectLine(std::string expected) {
        CHECK(loop.runOnce(100));
        std::string line(expected.size(), ' ');
        CHECK(recv(peer, line.data(), line.size(), MSG_DONTWAIT) == static_cast<ssize_t>(line.size()));
        CHECK(line == expected);
    }

    Message receive() {
        while (inbox.empty()) {
            loop.runOnce();
            std::uint8_t buf[8192];
            auto n = recv(peer, buf, sizeof buf, MSG_DONTWAIT);
            CHECK(n > 0);
            std::vector<Message> messages;
            CHECK(parser.feed({buf, static_cast<std::size_t>(n)}, messages));
            for (auto& m : messages)
                inbox.push_back(std::move(m));
        }
        auto m = std::move(inbox.front());
        inbox.pop_front();
        return m;
    }

    void quiet() {
        loop.runOnce();
        std::uint8_t c{};
        CHECK(inbox.empty());
        CHECK(recv(peer, &c, 1, MSG_DONTWAIT) == -1 && errno == EAGAIN);
    }

    void writeBytes(const void* data, std::size_t size) {
        CHECK(send(peer, data, size, MSG_NOSIGNAL) == static_cast<ssize_t>(size));
        CHECK(loop.runOnce(100));
    }

    void deliver(Message message, std::string sender = ":1.8") {
        message.serial = ++serial;
        message.sender = std::move(sender);
        auto data = encode(message);
        CHECK(data.size() > 10);
        writeBytes(data.data(), 10);
        writeBytes(data.data() + 10, data.size() - 10);
    }

    void hello() {
        expectLine(externalAuth(geteuid()));
        quiet();
        constexpr std::string_view ok = "OK 1234567890abcdef1234567890abcdef\r\n";
        writeBytes(ok.data(), 4);
        quiet();
        writeBytes(ok.data() + 4, ok.size() - 4);
        expectLine("BEGIN\r\n");
        auto hello = receive();
        CHECK(hello.member == "Hello" && hello.destination == busName);
        quiet();
        auto wrong = hello.reply({V::text(":1.3")});
        wrong.replySerial = 777;
        deliver(wrong, busName);
        quiet();
        deliver(hello.reply({V::text(":1.3")}), busName);
    }

    void change(std::string service, std::string old, std::string next) {
        auto m = Message::call("", "/org/freedesktop/DBus", busName, "NameOwnerChanged",
                               {V::text(service), V::text(old), V::text(next)});
        m.type = Type::Signal;
        deliver(m, busName);
    }

    void action(unsigned id, std::string sender = ":1.8", bool closed = false) {
        auto m = Message::call("", "/org/freedesktop/Notifications", notifications,
                               closed ? "NotificationClosed" : "ActionInvoked",
                               {V::number('u', id), closed ? V::number('u', 2) : V::text("default")});
        m.type = Type::Signal;
        deliver(m, sender);
    }
};

void correlation() {
    Bus bus;
    DbusSession session(bus.loop, bus.takeClient());
    std::vector<std::string> replies;
    auto call = Message::call("org.example.Service", "/item", "org.example.Service", "Test");
    CHECK(session.call(call, [&](const Message& m) { replies.push_back(m.body[0].string); }));
    CHECK(session.call(call, [&](const Message& m) { replies.push_back(m.error); }));
    CHECK(!session.ready());
    bus.hello();
    CHECK(session.ready());
    auto first = bus.receive();
    auto second = bus.receive();
    CHECK(first.serial != second.serial);
    auto failure = second.reply();
    failure.type = Type::Error;
    failure.error = "org.example.Failed";
    bus.deliver(failure);
    bus.deliver(failure);
    bus.deliver(first.reply({V::text("ok")}));
    CHECK(replies == std::vector<std::string>({"org.example.Failed", "ok"}));
    close(bus.peer);
    bus.peer = -1;
    CHECK(bus.loop.runOnce(100));
    CHECK(!session.ready());
    CHECK(bus.loop.activeFdWatchCount() == 0);
    CHECK(!session.call(call));
}

void checkNotify(const Message& m) {
    CHECK(m.destination == notifications && m.member == "Notify");
    CHECK(m.signature() == "susssasa{sv}i");
    CHECK(m.body[0].string == "Demo");
    CHECK(m.body[2].string == "demo-icon");
    CHECK(m.body[3].string == "Title");
    CHECK(m.body[4].string == "&lt;b&gt;&amp;&quot;&apos;");
    auto& actions = m.body[5].items;
    CHECK(actions.size() == 2);
    CHECK(actions[0].string == "default" && actions[1].string == "Launch");
    auto& hints = m.body[6].items;
    CHECK(hints.size() == 2);
    CHECK(hints[0].items[0].string == "urgency");
    auto& urgency = hints[0].items[1].items[0];
    CHECK(urgency.signature == "y" && urgency.bits == 2);
    CHECK(hints[1].items[0].string == "desktop-entry");
    CHECK(hints[1].items[1].items[0].string == "demo");
    CHECK(m.body[7].asInt() == 10000);
}

void notificationClicks() {
    Bus bus;
    DbusSession session(bus.loop, bus.takeClient());
    DesktopNotification note(session, {"Demo", "demo-icon", "demo", NotificationUrgency::Critical, "Launch"});
    int clicks{};
    auto slot = note.clicked.connect([&] { ++clicks; });
    CHECK(note.show("Title", "<b>&\"'"));
    bus.hello();
    CHECK(bus.receive().body[0].string.find("NameOwnerChanged") != std::string::npos);
    CHECK(bus.receive().member == "AddMatch");
    auto request = bus.receive();
    checkNotify(request);
    bus.deliver(request.reply({V::number('u', 10)}));
    bus.action(11);
    bus.action(10, ":1.99");
    CHECK(clicks == 0);
    bus.action(10);
    CHECK(clicks == 1);
    bus.action(10, ":1.8", true);
    bus.action(10);
    CHECK(clicks == 1);
    CHECK(note.show("Before", ""));
    bus.deliver(bus.receive().reply({V::number('u', 20)}));
    CHECK(note.show("Pending", ""));
    auto stale = bus.receive();
    bus.change(notifications, ":1.8", ":1.9");
    bus.deliver(stale.reply({V::number('u', 30)}), ":1.9");
    bus.action(20, ":1.9");
    bus.action(30, ":1.9");
    CHECK(clicks == 1);
    CHECK(note.show("New", ""));
    bus.deliver(bus.receive().reply({V::number('u', 20)}), ":1.9");
    bus.action(20, ":1.9");
    CHECK(clicks == 2);
}

void trayMethods(Bus& bus, SystemTrayIcon& tray) {
    constexpr auto item = "org.kde.StatusNotifierItem";
    constexpr auto path = "/StatusNotifierItem";
    int activated{};
    std::string key;
    auto press = tray.activated.connect([&] { ++activated; });
    auto select = tray.menuActionTriggered.connect([&](std::string id) { key = id; });
    bus.deliver(Message::call("", path, "org.freedesktop.DBus.Properties", "Get",
                              {V::text(item), V::text("IconPixmap")}));
    auto response = bus.receive();
    CHECK(response.signature() == "v");
    auto& pixmap = response.body[0].items[0];
    CHECK(pixmap.signature == "a(iiay)");
    auto& bytes = pixmap.items[0].items[2].items;
    CHECK(bytes.size() == 4);
    CHECK(bytes[0].bits == 4 && bytes[1].bits == 1 && bytes[2].bits == 2 && bytes[3].bits == 3);
    bus.deliver(Message::call("", path, item, "Activate", {V::integer(1), V::integer(2)}));
    CHECK(bus.receive().type == Type::Return);
    CHECK(activated == 1);
    bus.deliver(Message::call("", "/Menu", "com.canonical.dbusmenu", "Event",
                              {V::integer(1), V::text("clicked"), V::variant(V::integer(0)),
                               V::number('u', 0)}));
    CHECK(bus.receive().type == Type::Return);
    CHECK(key == "open");
}

void trayAvailability() {
    Bus bus;
    TrayOptions options;
    options.icon = {1, 1, {1, 2, 3, 4}};
    options.menu.push_back({"open", "Open"});
    SystemTrayIcon tray(std::make_unique<DbusSession>(bus.loop, bus.takeClient()), options);
    CHECK(!tray.isAvailable());
    bus.hello();
    CHECK(bus.receive().member == "AddMatch");
    auto query = bus.receive();
    CHECK(query.member == "GetNameOwner");
    auto missing = query.reply();
    missing.type = Type::Error;
    missing.error = "org.freedesktop.DBus.Error.NameHasNoOwner";
    bus.deliver(missing, busName);
    CHECK(!tray.isAvailable());
    bus.change(watcher, "", ":1.8");
    auto registration = bus.receive();
    CHECK(registration.member == "RegisterStatusNotifierItem");
    CHECK(registration.body[0].string == "/StatusNotifierItem");
    CHECK(!tray.isAvailable());
    bus.deliver(registration.reply());
    CHECK(tray.isAvailable());
    trayMethods(bus, tray);
    bus.change(watcher, ":1.8", "");
    CHECK(!tray.isAvailable());
}
#else
void fallback() {
    EventLoop loop;
    DbusSession session(loop);
    DesktopNotification notification(session);
    bool invoked{};
    notification.fallback = [&](auto, auto body) { invoked = body == "Body"; };
    CHECK(notification.show("Title", "Body"));
    CHECK(invoked);
}
#endif
} // namespace

int main() {
    invalidTargets();
#ifdef __linux__
    correlation();
    notificationClicks();
    trayAvailability();
#else
    fallback();
#endif
}
