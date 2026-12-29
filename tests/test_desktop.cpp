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
        CHECK(::write(peer, data, size) == static_cast<ssize_t>(size));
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
        expectLine("NEGOTIATE_UNIX_FD\r\n");
        constexpr std::string_view reject = "ERROR unsupported\r\n";
        writeBytes(reject.data(), reject.size());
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
    CHECK(!session.supportsUnixFds());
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

void disconnectLifetime() {
    Bus bus;
    auto session = std::make_shared<DbusSession>(bus.loop, bus.takeClient());
    bus.hello();
    bool disconnected{}, replied{};
    auto guard = session->disconnected.connect([&] { disconnected = true; });
    std::weak_ptr<DbusSession> weak = session;
    auto call = Message::call("org.example.Service", "/item", "org.example.Service", "Test");
    CHECK(session->call(std::move(call), [keep = session, &replied](const Message&) {
        CHECK(keep);
        replied = true;
    }));
    session.reset();
    close(std::exchange(bus.peer, -1));
    CHECK(bus.loop.runOnce(100));
    CHECK(disconnected && weak.expired() && !replied);
    CHECK(bus.loop.activeFdWatchCount() == 0);
}

void checkAllowedHints(const Message& m) {
    for (const auto& entry : m.body[6].items)
        CHECK(entry.items[0].string != "x-kde-urls");
}

void checkNotify(const Message& m) {
    CHECK(m.destination == notifications && m.member == "Notify");
    CHECK(m.signature() == "susssasa{sv}i");
    checkAllowedHints(m);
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

void checkRichNotify(const Message& m) {
    CHECK(m.destination == notifications && m.member == "Notify");
    CHECK(m.signature() == "susssasa{sv}i");
    CHECK(m.body[1].bits == 17);
    CHECK(m.body[3].string == "New mail");
    CHECK(m.body[4].string == "A &amp; B");
    CHECK(m.body[7].asInt() == 2450);
    const auto& actions = m.body[5].items;
    CHECK(actions.size() == 4);
    CHECK(actions[0].string == "archive" && actions[1].string == "Archive");
    CHECK(actions[2].string == "reply" && actions[3].string == "Reply");
    checkAllowedHints(m);
    const auto& hints = m.body[6].items;
    CHECK(hints.size() == 4);
    CHECK(hints[1].items[0].string == "category");
    CHECK(hints[1].items[1].items[0].string == "email.arrived");
    CHECK(hints[2].items[0].string == "sound-name");
    CHECK(hints[2].items[1].items[0].string == "message");
    CHECK(hints[3].items[0].string == "suppress-sound");
    CHECK(hints[3].items[1].items[0].signature == "b");
    CHECK(hints[3].items[1].items[0].bits == 1);
}

Message noteSignal(std::string member, std::string value) {
    auto signal = Message::call("", "/org/freedesktop/Notifications", notifications, std::move(member),
                                {V::number('u', 17), V::text(std::move(value))});
    signal.type = Type::Signal;
    return signal;
}

void checkNoteEvents(Bus& bus, DesktopNotification& note) {
    std::string action, token;
    unsigned reason{};
    auto a = note.actionInvoked.connect([&](unsigned id, std::string key) {
        CHECK(id == 17);
        action = key;
    });
    auto t = note.activationTokenReceived.connect([&](unsigned id, std::string value) {
        CHECK(id == 17);
        token = value;
    });
    auto c = note.closed.connect([&](unsigned id, unsigned value) {
        CHECK(id == 17);
        reason = value;
    });
    bus.deliver(noteSignal("ActivationToken", "spoofed"), ":1.77");
    CHECK(token.empty());
    bus.deliver(noteSignal("ActivationToken", "activate"));
    bus.deliver(noteSignal("ActionInvoked", "reply"));
    CHECK(token == "activate" && action == "reply");
    CHECK(note.close(17));
    auto close = bus.receive();
    CHECK(close.member == "CloseNotification" && close.destination == notifications);
    CHECK(close.signature() == "u" && close.body[0].bits == 17);
    bus.deliver(close.reply());
    CHECK(!reason);
    bus.action(17, ":1.8", true);
    CHECK(reason == 2 && !note.close(17));
    bus.deliver(noteSignal("ActionInvoked", "archive"));
    CHECK(action == "reply");
}

void richNotifications() {
    Bus bus;
    DbusSession session(bus.loop, bus.takeClient());
    DesktopNotification note(session);
    bus.hello();
    CHECK(bus.receive().member == "AddMatch");
    CHECK(bus.receive().member == "AddMatch");
    unsigned id{};
    auto record = [&](unsigned value) { id = value; };
    CHECK(note.send({}, record));
    auto first = bus.receive();
    bus.change(notifications, "", ":1.8");
    bus.deliver(first.reply({V::number('u', 17)}));
    CHECK(id == 17);
    unsigned clicks{}, actions{};
    auto clicked = note.clicked.connect([&] { ++clicks; });
    auto action = note.actionInvoked.connect([&](auto, auto) { ++actions; });
    bus.action(id);
    bus.action(id);
    CHECK(clicks == 1 && actions == 2);
    NotificationRequest request{"New mail", "A & B", id, "email.arrived", "message", true,
                                {{"archive", "Archive"}, {"reply", "Reply"}}, 2450};
    id = 0;
    CHECK(note.send(request, record));
    auto replace = bus.receive();
    checkRichNotify(replace);
    bus.deliver(replace.reply({V::number('u', 17)}));
    CHECK(id == 17);
    bus.action(id);
    CHECK(clicks == 2 && actions == 3);
    checkNoteEvents(bus, note);
    CHECK(clicks == 2 && actions == 4);
    CHECK(note.send(request, record));
    bus.deliver(bus.receive().reply({V::text("wrong type")}));
    CHECK(!id);
}

void notificationLifetime() {
    Bus bus;
    DbusSession session(bus.loop, bus.takeClient());
    auto note = std::make_unique<DesktopNotification>(session);
    bus.hello();
    CHECK(bus.receive().member == "AddMatch");
    CHECK(bus.receive().member == "AddMatch");
    CHECK(note->show("First", ""));
    bus.deliver(bus.receive().reply({V::number('u', 17)}));
    bool invoked{};
    CHECK(note->send({}, [&](auto) { invoked = true; }));
    auto pending = bus.receive();
    auto action = note->actionInvoked.connect([&](auto, auto) { note.reset(); });
    bus.action(17);
    CHECK(!note);
    bus.deliver(pending.reply({V::number('u', 18)}));
    CHECK(!invoked);
}

V trayProperty(Bus& bus, std::string name) {
    bus.deliver(Message::call("", "/StatusNotifierItem", "org.freedesktop.DBus.Properties", "Get",
                              {V::text("org.kde.StatusNotifierItem"), V::text(std::move(name))}));
    auto response = bus.receive();
    CHECK(response.signature() == "v");
    return std::move(response.body[0].items[0]);
}

void checkItemSignal(Bus& bus, std::string_view name) {
    auto m = bus.receive();
    CHECK(m.type == Type::Signal);
    CHECK(m.member == name && m.interface == "org.kde.StatusNotifierItem");
    CHECK(m.path == "/StatusNotifierItem" && m.body.empty());
}

void trayUpdates(Bus& bus, SystemTrayIcon& tray) {
    tray.setIcon({2, 1, {1, 2}});
    tray.setTitle(std::string("bad\0title", 9));
    tray.setTooltip("bad", "\xff");
    tray.setMenu({{"bad", "\xff"}});
    bus.quiet();
    CHECK(trayProperty(bus, "Title").string == "Nuski");
    tray.setIcon({1, 1, {5, 6, 7, 8}});
    checkItemSignal(bus, "NewIcon");
    auto pixmap = trayProperty(bus, "IconPixmap");
    auto& bytes = pixmap.items[0].items[2].items;
    CHECK(bytes.size() == 4);
    CHECK(bytes[0].bits == 8 && bytes[1].bits == 5);
    tray.setTitle("Mail");
    checkItemSignal(bus, "NewTitle");
    checkItemSignal(bus, "NewToolTip");
    CHECK(trayProperty(bus, "ToolTip").items[2].string == "Mail");
    tray.setTooltip("Inbox", "99+ unread");
    checkItemSignal(bus, "NewToolTip");
    tray.setTitle("Updated");
    checkItemSignal(bus, "NewTitle");
    bus.quiet();
    CHECK(trayProperty(bus, "Title").string == "Updated");
    CHECK(trayProperty(bus, "Id").string == "Nuski");
    auto tooltip = trayProperty(bus, "ToolTip");
    CHECK(tooltip.signature == "(sa(iiay)ss)");
    CHECK(tooltip.items[2].string == "Inbox" && tooltip.items[3].string == "99+ unread");

    std::vector<std::uint8_t> largePixels(16);
    for (std::size_t i = 0; i < largePixels.size(); ++i)
        largePixels[i] = static_cast<std::uint8_t>(i + 20);
    tray.setIcons({{1, 1, {9, 8, 7, 6}}, {2, 2, largePixels}, {2, 2, {}}});
    checkItemSignal(bus, "NewIcon");
    auto multi = trayProperty(bus, "IconPixmap");
    CHECK(multi.items.size() == 2);
    CHECK(multi.items[0].items[0].asInt() == 1 && multi.items[1].items[0].asInt() == 2);
    auto& firstBytes = multi.items[0].items[2].items;
    CHECK(firstBytes[0].bits == 6 && firstBytes[1].bits == 9);
    CHECK(trayProperty(bus, "IconName").string.empty());
    auto syncedTooltip = trayProperty(bus, "ToolTip");
    CHECK(syncedTooltip.items[0].string.empty());
    auto& tipPixmaps = syncedTooltip.items[1].items;
    CHECK(tipPixmaps.size() == 2);
    CHECK(tipPixmaps[0].items[0].asInt() == 1 && tipPixmaps[1].items[0].asInt() == 2);

    tray.setIcon({});
    checkItemSignal(bus, "NewIcon");
    CHECK(trayProperty(bus, "IconName").string == "application-x-executable");
}

void menuPlasma6(Bus& bus, int itemId, std::string& key) {
    constexpr auto iface = "com.canonical.dbusmenu";
    bus.deliver(Message::call("", "/Menu", iface, "GetGroupProperties",
                              {V::array("i"), V::array("s")}));
    auto group = bus.receive();
    CHECK(group.signature() == "a(ia{sv})");
    const auto& rows = group.body[0].items;
    CHECK(rows.size() == 2);
    CHECK(rows[0].items[0].asInt() == 0 && rows[1].items[0].asInt() == itemId);
    const auto& props = rows[1].items[1].items;
    CHECK(props.size() == 4);
    CHECK(props[0].items[0].string == "label");
    CHECK(props[0].items[1].items[0].string == "Reply");
    CHECK(props[1].items[0].string == "type" && props[1].items[1].items[0].string == "standard");
    CHECK(props[2].items[0].string == "enabled" && props[2].items[1].items[0].bits == 1);
    CHECK(props[3].items[0].string == "visible" && props[3].items[1].items[0].bits == 1);
    CHECK(rows[0].items[1].items[0].items[0].string == "children-display");

    bus.deliver(Message::call("", "/Menu", iface, "GetGroupProperties",
                              {V::array("i", {V::integer(itemId)}), V::array("s", {V::text("enabled")})}));
    auto filtered = bus.receive();
    CHECK(filtered.body[0].items.size() == 1);
    const auto& only = filtered.body[0].items[0].items[1].items;
    CHECK(only.size() == 1 && only[0].items[0].string == "enabled");

    bus.deliver(Message::call("", "/Menu", iface, "GetProperty",
                              {V::integer(itemId), V::text("label")}));
    auto property = bus.receive();
    CHECK(property.signature() == "v" && property.body[0].items[0].string == "Reply");

    key.clear();
    auto event = V::structure({V::integer(itemId), V::text("clicked"), V::variant(V::integer(0)),
                               V::number('u', 0)});
    bus.deliver(Message::call("", "/Menu", iface, "EventGroup", {V::array("(isvu)", {event})}));
    auto result = bus.receive();
    CHECK(result.signature() == "ai" && result.body[0].items.empty());
    CHECK(key == "reply");

    bus.deliver(Message::call("", "/Menu", "org.freedesktop.DBus.Introspectable", "Introspect"));
    auto xml = bus.receive();
    CHECK(xml.signature() == "s");
    CHECK(xml.body[0].string.find("GetGroupProperties") != std::string::npos);
    CHECK(xml.body[0].string.find("GetProperty") != std::string::npos);
    CHECK(xml.body[0].string.find("EventGroup") != std::string::npos);
}

void menuUpdates(Bus& bus, SystemTrayIcon& tray) {
    tray.setMenu({{"reply", "Reply"}});
    auto signal = bus.receive();
    CHECK(signal.type == Type::Signal && signal.member == "LayoutUpdated");
    CHECK(signal.path == "/Menu" && signal.interface == "com.canonical.dbusmenu");
    CHECK(signal.signature() == "ui" && signal.body[0].bits == 2 && !signal.body[1].bits);
    bus.deliver(Message::call("", "/Menu", signal.interface, "GetLayout",
                              {V::integer(0), V::integer(-1), V::array("s")}));
    auto layout = bus.receive();
    CHECK(layout.signature() == "u(ia{sv}av)" && layout.body[0].bits == 2);
    auto& child = layout.body[1].items[2].items[0].items[0];
    CHECK(child.items[1].items[0].items[1].items[0].string == "Reply");
    std::string key;
    auto select = tray.menuActionTriggered.connect([&](std::string id) { key = id; });
    auto click = [&](int id) {
        bus.deliver(Message::call("", "/Menu", signal.interface, "Event",
                                  {V::integer(id), V::text("clicked"), V::variant(V::integer(0)),
                                   V::number('u', 0)}));
        CHECK(bus.receive().type == Type::Return);
    };
    click(1);
    CHECK(key.empty());
    click(child.items[0].asInt());
    CHECK(key == "reply");
    menuPlasma6(bus, child.items[0].asInt(), key);
    tray.setMenu({});
    CHECK(bus.receive().body[0].bits == 3);
    CHECK(bus.receive().member == "PropertiesChanged");
    CHECK(trayProperty(bus, "Menu").string == "/NO_DBUSMENU");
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
    bus.deliver(Message::call("", path, item, "ContextMenu", {V::integer(1), V::integer(2)}));
    CHECK(bus.receive().type == Type::Return);
    bus.deliver(Message::call("", path, item, "Scroll", {V::integer(1), V::text("vertical")}));
    CHECK(bus.receive().type == Type::Return);
    CHECK(activated == 1);
    bus.deliver(Message::call("", path, "org.freedesktop.DBus.Introspectable", "Introspect"));
    auto xml = bus.receive();
    CHECK(xml.signature() == "s");
    CHECK(xml.body[0].string.find("IconThemePath") != std::string::npos);
    CHECK(xml.body[0].string.find("ContextMenu") != std::string::npos);
    CHECK(xml.body[0].string.find("Scroll") != std::string::npos);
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
    trayUpdates(bus, tray);
    menuUpdates(bus, tray);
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
    disconnectLifetime();
    notificationClicks();
    richNotifications();
    notificationLifetime();
    trayAvailability();
#else
    fallback();
#endif
}
