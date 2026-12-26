// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <nuski/a11y/atspi_bridge.h>
#include <nuski/a11y/ns_bridge.h>
#include <nuski/a11y/platform_a11y.h>
#include <thread>
#ifdef __linux__
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace {
using namespace nuski;
using namespace nuski::a11y;
using namespace nuski::a11y::dbus;
using V = Value;
using Args = std::vector<V>;
using Action = ui::SemanticAction;
using Request = ui::SemanticActionRequest;
void check(bool ok, int line) {
    if (ok)
        return;
    std::fprintf(stderr, "a11y check failed on line %d\n", line);
    std::abort();
}
#define CHECK(condition) check(static_cast<bool>(condition), __LINE__)
V s(std::string v) {
    return V::text(std::move(v));
}
V u(unsigned v) {
    return V::number('u', v);
}
V i(int n) {
    return V::integer(n);
}
Message example() {
    Message m;
    m.type = Type::Return;
    m.serial = 1;
    m.replySerial = 9;
    m.body = {V::number('y', 3),
              V::boolean(true),
              V::number('n', 65535),
              V::number('q', 4),
              i(-9),
              u(400),
              V::number('x', 87654321),
              V::number('t', 1ULL << 60),
              V::real(0.25),
              s("π"),
              V::text("/a", 'o'),
              V::text("a(ss)", 'g'),
              V::array("{sv}", {V::entry("nested", V::structure({i(-1), s("ok")}))})};
    return m;
}
void fragmentation() {
    auto m = example();
    auto data = encode(m);
    CHECK(data.size() > 16);
    StreamParser p;
    std::vector<Message> out;
    for (auto b : data)
        CHECK(p.feed({&b, 1}, out));
    CHECK(out.size() == 1);
    CHECK(encode(out[0]) == data);
    CHECK(out[0].body[4].asInt() == -9);
    CHECK(out[0].body[8].asDouble() == 0.25);
    auto two = data;
    two.insert(two.end(), data.begin(), data.end());
    CHECK(p.feed(two, out));
    CHECK(out.size() == 3);
}
void bigEndian() {
    Bytes frame = {'B', 2, 0, 1, 0,   0, 0, 12,  0,   0, 0, 7, 0, 0, 0, 16, 5, 1, 'u', 0,   0,   0,
                   0,   1, 8, 1, 'g', 0, 2, 't', 'i', 0, 1, 2, 3, 4, 5, 6,  7, 8, 255, 255, 255, 254};
    auto m = decode(frame);
    CHECK(m);
    CHECK(m->serial == 7);
    CHECK(m->replySerial == 1);
    CHECK(m->body[0].bits == 0x0102030405060708ULL);
    CHECK(m->body[1].asInt() == -2);
    frame[25] = 2;
    CHECK(!decode(frame));
}
void malformed() {
    for (auto invalid : {"a", "(", "()", "{sv}", "a{vv}", "a{sss}", "!", "i)", "(au", "a{}"})
        CHECK(!validSignature(invalid));
    CHECK(!validSignature(std::string(256, 'u')));
    auto m = example();
    m.body = {V::number('y', 3), V::boolean(true)};
    auto frame = encode(m);
    CHECK(frame.size() == 40);
    for (std::size_t j = 0; j < frame.size(); ++j)
        CHECK(!decode({frame.data(), j}));
    auto bad = frame;
    bad[33] = 1;
    CHECK(!decode(bad));
    bad = frame;
    bad[36] = 2;
    CHECK(!decode(bad));
    bad = frame;
    bad[29] = 'a';
    bad[30] = 'a';
    CHECK(!decode(bad));
    bad = frame;
    bad[16] = 8;
    CHECK(!decode(bad));
    bad = frame;
    bad[7] = 1;
    StreamParser parser;
    std::vector<Message> out;
    CHECK(!parser.feed({bad.data(), 16}, out));
    CHECK(!parser.feed(frame, out));
    parser.reset();
    CHECK(parser.feed(frame, out));
    bad = frame;
    bad[15] = 255;
    CHECK(!decode(bad));
    m.body = {V::array("u", {i(1)})};
    CHECK(encode(m).empty());
    m.body = {V::text("/bad//path", 'o')};
    CHECK(encode(m).empty());
    m.body = {s(std::string("\xc0\x80", 2))};
    CHECK(encode(m).empty());
}
void addresses() {
    auto a = parseUnixAddress("tcp:port=1;unix:path=%2Frun%2Fbus,guid=abc");
    CHECK(a);
    CHECK(!a->abstract);
    CHECK(a->name == "/run/bus");
    a = parseUnixAddress("unix:abstract=abc%2Ctest");
    CHECK(a);
    CHECK(a->abstract);
    CHECK(a->name == "abc,test");
    CHECK(!parseUnixAddress("unix:path=%00"));
    CHECK(!parseUnixAddress("unix:path=%fZ"));
    CHECK(externalAuth(1000) == std::string(1, '\0') + "AUTH EXTERNAL 31303030\r\n");
    CHECK(authAccepted("OK 0123456789abcdef0123456789abcdef\r\n"));
    CHECK(!authAccepted("REJECTED EXTERNAL\r\n"));
}

std::shared_ptr<ui::SemanticSnapshot> sample() {
    auto snap = std::make_shared<ui::SemanticSnapshot>();
    snap->rootId = 1;
    snap->revision = 22;
    ui::A11yNode root;
    root.id = 1;
    root.name = "Demo";
    root.bounds = {0, 0, 320, 240};
    root.clippedBounds = root.bounds;
    root.children = {2, 3, 4, 5};
    ui::A11yNode button;
    button.id = 2;
    button.parentId = 1;
    button.name = "Run";
    button.role = ui::SemanticRole::Button;
    button.actions = actionBit(Action::Click) | actionBit(Action::Focus);
    button.states.focusable = true;
    button.bounds = {12, 13, 140, 28};
    button.clippedBounds = button.bounds;
    ui::A11yNode text;
    text.id = 3;
    text.parentId = 1;
    text.value = "A😀éz";
    text.role = ui::SemanticRole::TextInput;
    text.text = ui::A11yTextInfo{5, 1, 8};
    text.actions = actionBit(Action::SetTextSelection);
    auto secret = text;
    secret.id = 4;
    secret.text->password = true;
    secret.value = "never-export";
    ui::A11yNode range;
    range.id = 5;
    range.parentId = 1;
    range.role = ui::SemanticRole::Slider;
    range.actions = actionBit(Action::SetValue);
    range.range = ui::A11yRangeValue{3, 0, 10, 1};
    range.states.selected = true;
    snap->nodes = {root, button, text, secret, range};
    return snap;
}
void providers() {
    HeadlessEventLoop loop;
    std::vector<Request> calls;
    auto snap = sample();
    UiaBridge bridge(loop, [&](auto& r) {
        calls.push_back(r);
        return true;
    });
    bridge.onSnapshot(snap, nullptr);
    auto button = bridge.provider(2);
    CHECK(button);
    CHECK(button->controlType == 50000);
    CHECK(button->node.states.focusable);
    CHECK(button->supports(Action::Click));
    auto editor = bridge.provider(3);
    CHECK(editor->text == u"A😀éz");
    CHECK(editor->selection.start == 1);
    CHECK(editor->selection.length == 2);
    CHECK(editor->selection.caret == 3);
    CHECK(codepointOffset("A😀éz", 7) == 3);
    CHECK(byteOffset("A😀éz", 3) == 7);
    auto secret = bridge.provider(4);
    CHECK(secret->text.empty());
    CHECK(secret->node.value.empty());
    CHECK(secret->selection.length == 0);
    CHECK(!bridge.provider(99));
    CHECK(bridge.provider(5)->node.range->value == 3);
    Request r;
    r.targetId = 5;
    r.action = Action::SetValue;
    r.numberArg = 11;
    CHECK(!bridge.perform(r));
    r.numberArg = 6;
    CHECK(bridge.perform(r));
    CHECK(calls.empty());
    loop.run();
    CHECK(calls.size() == 1);
    CHECK(calls[0].expectedRevision == 22);
    CHECK(calls[0].windowGeneration == 1);
    NsAdapter ns(loop, {});
    ns.onSnapshot(snap, nullptr);
    CHECK(ns.role(2) == "AXButton");
    CHECK(!ns.role(123));
    {
        UiaBridge temporary(loop, [&](auto&) {
            CHECK(false);
            return false;
        });
        temporary.onSnapshot(snap, nullptr);
        CHECK(temporary.perform(r));
    }
    loop.run();
    bridge.onSnapshot({}, nullptr);
    CHECK(!bridge.provider(2));
}
void checkPrivateText(const UiaProvider& p) {
    CHECK(p.node.text->ranges.empty() && p.node.text->lengthBytes == 0);
    CHECK(p.node.text->caretByte == 0 && p.node.text->anchorByte == 0);
    CHECK(p.text.empty() && p.node.value.empty());
    CHECK(p.selection.caret == 0 && p.selection.length == 0);
    CHECK(!p.supports(Action::SetTextSelection) && p.supports(Action::Focus));
}
void verifyPrivateProvider(UiaBridge& bridge) {
    auto snap = sample();
    auto& node = snap->nodes[2];
    node.sensitive = true;
    node.name = node.description = node.rowKey = node.semanticId = "private";
    node.tableCell.emplace().headerText = "private";
    node.text->ranges.push_back({1, 5, true});
    node.actions |= actionBit(Action::Focus);
    snap->nodes[4].sensitive = true;
    bridge.onSnapshot(snap, nullptr);
    auto p = bridge.provider(node.id);
    CHECK(p && p->node.sensitive && p->node.role == node.role);
    CHECK(p->node.name.empty() && p->node.description.empty() && p->node.semanticId.empty());
    CHECK(p->node.tableCell->headerText.empty() && p->node.rowKey.empty());
    checkPrivateText(*p);
    CHECK(visibleValue(node).empty());
    CHECK(!bridge.provider(5)->node.range);
    CHECK(bridge.provider(2)->node.name == "Run");
    CHECK(bridge.snapshot()->find(4)->value.empty());
    CHECK(!node.value.empty() && node.rowKey == "private" && node.text->caretByte == 5);
    CHECK(!snap->nodes[3].value.empty());
}
void privateProviders() {
    HeadlessEventLoop loop;
    UiaBridge uia(loop, {});
    NsAdapter ns(loop, {});
    verifyPrivateProvider(uia);
    verifyPrivateProvider(ns);
}
void spinBox() {
    HeadlessEventLoop loop;
    std::vector<Request> calls;
    UiaBridge bridge(loop, [&](const Request& r) {
        calls.push_back(r);
        return true;
    });
    auto snap = sample();
    auto& spin = snap->nodes.back();
    spin.role = ui::SemanticRole::SpinBox;
    spin.text.emplace();
    spin.range->min = 1;
    bridge.onSnapshot(snap, nullptr);
    Request r;
    r.targetId = spin.id;
    r.action = Action::SetValue;
    CHECK(!bridge.perform(r));
    r.stringArg = "7";
    CHECK(bridge.perform(r));
    loop.run();
    CHECK(calls.size() == 1);
    CHECK(calls.front().stringArg == "7");
}
void platformFacade() {
    HeadlessEventLoop loop;
    {
        PlatformA11y platform(loop, {});
        auto snap = sample();
        platform.onSnapshot(snap, nullptr);
        ui::SemanticDelta delta;
        delta.announcements.push_back({1, "Demo", "Ready", true});
        platform.onSnapshot(snap, &delta);
        platform.onSnapshot({}, nullptr);
    }
    CHECK(loop.activeFdWatchCount() == 0);
}
#ifdef __linux__
constexpr auto root = "/org/a11y/atspi/accessible/root";
constexpr auto prop = "org.freedesktop.DBus.Properties";
constexpr auto intro = "org.freedesktop.DBus.Introspectable";
constexpr auto busPath = "/org/a11y/bus";
std::string path(unsigned id) {
    return id == 1 ? root : "/org/a11y/atspi/accessible/" + std::to_string(id);
}
struct Pair {
    int client, server;
    std::uint32_t serial = 100;
    StreamParser parser;
    std::deque<Message> received;
    Pair() {
        int fd[2];
        CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, fd) == 0);
        client = fd[0];
        server = fd[1];
    }
    ~Pair() {
        if (server >= 0)
            close(server);
    }
    void sendBytes(std::span<const std::uint8_t> data) {
        while (!data.empty()) {
            auto n = send(server, data.data(), data.size(), MSG_NOSIGNAL);
            CHECK(n > 0);
            data = data.subspan(n);
        }
    }
    void receiveLine(std::string expected) {
        std::string got(expected.size(), ' ');
        auto n = recv(server, got.data(), got.size(), MSG_WAITALL);
        CHECK(n == static_cast<ssize_t>(got.size()));
        CHECK(got == expected);
    }
    Message receive() {
        while (received.empty()) {
            std::uint8_t data[8192];
            pollfd p{server, POLLIN, 0};
            CHECK(poll(&p, 1, 2000) == 1);
            auto n = recv(server, data, sizeof data, 0);
            CHECK(n > 0);
            std::vector<Message> out;
            CHECK(parser.feed({data, static_cast<std::size_t>(n)}, out));
            for (auto& m : out)
                received.push_back(std::move(m));
        }
        auto m = std::move(received.front());
        received.pop_front();
        return m;
    }
    void ready(HeadlessEventLoop& loop) {
        CHECK(loop.triggerFdReady(client));
        CHECK(loop.runOnce());
    }
    void sendMessage(HeadlessEventLoop& loop, Message m) {
        m.serial = ++serial;
        m.sender = ":1.500";
        auto data = encode(m);
        CHECK(!data.empty());
        sendBytes(data);
        ready(loop);
    }
    void auth(HeadlessEventLoop& loop) {
        receiveLine(externalAuth(geteuid()));
        std::string ok = "OK 0123456789abcdef0123456789abcdef\r\n";
        for (std::uint8_t byte : ok) {
            sendBytes({&byte, 1});
            ready(loop);
        }
        receiveLine("BEGIN\r\n");
        auto hello = receive();
        CHECK(hello.member == "Hello");
        auto reply = hello.reply({s(":1.42")});
        auto wrong = reply;
        wrong.replySerial = 12345;
        sendMessage(loop, wrong);
        sendMessage(loop, reply);
    }
};
struct Fixture {
    HeadlessEventLoop loop;
    std::vector<Request> calls;
    AtspiBridge bridge{loop, [this](auto& r) {
                           calls.push_back(r);
                           return true;
                       }};
    Pair session, access;
    std::shared_ptr<ui::SemanticSnapshot> snap = sample();
    Fixture() { bridge.onSnapshot(snap, nullptr); }
    void connect(Pair& a, Pair& b) {
        CHECK(bridge.start(a.client, b.client));
        a.auth(loop);
        CHECK(a.receive().member == "AddMatch");
        auto get = a.receive();
        CHECK(get.member == "Get");
        CHECK(get.body[1].string == "IsEnabled");
        a.sendMessage(loop, get.reply({V::variant(V::boolean(false))}));
        CHECK(!bridge.active());
        CHECK(loop.activeFdWatchCount() == 1);
        auto enabled =
            Message::call("", busPath, prop, "PropertiesChanged",
                          {s("org.a11y.Status"),
                           V::array("{sv}", {V::entry("IsEnabled", V::boolean(true))}), V::array("s")});
        enabled.type = Type::Signal;
        a.sendMessage(loop, enabled);
        auto address = a.receive();
        CHECK(address.member == "GetAddress");
        a.sendMessage(loop, address.reply({s("unix:abstract=mock")}));
        b.auth(loop);
        auto embed = b.receive();
        CHECK(embed.member == "Embed");
        CHECK(embed.signature() == "(so)");
        CHECK(embed.body[0].items[0].string == ":1.42");
        CHECK(embed.body[0].items[1].string == root);
        b.sendMessage(loop, embed.reply({V::structure({s(":1.1"), V::text(root, 'o')})}));
        CHECK(bridge.active());
    }
    Message call(unsigned id, std::string iface, std::string method, Args args = {}) {
        if (!iface.starts_with("org."))
            iface = "org.a11y.atspi." + iface;
        std::string object = id ? path(id) : "/org/a11y/atspi/cache";
        access.sendMessage(loop, Message::call(":1.42", object, iface, method, std::move(args)));
        auto reply = access.receive();
        CHECK(reply.replySerial == access.serial);
        CHECK(reply.destination == ":1.500");
        return reply;
    }
    V get(unsigned id, std::string iface, std::string name) {
        auto r = call(id, prop, "Get", {s("org.a11y.atspi." + iface), s(name)});
        CHECK(r.signature() == "v");
        return r.body[0].items[0];
    }
};
void queries(Fixture& f) {
    auto children = f.call(1, "Accessible", "GetChildren");
    CHECK(children.signature() == "a(so)");
    CHECK(children.body[0].items.size() == 4);
    CHECK(children.body[0].items[2].items[1].string == path(4));
    auto bounds = f.call(2, "Component", "GetExtents", {u(0)});
    CHECK(bounds.signature() == "(iiii)");
    CHECK(bounds.body[0].items[2].asInt() == 140);
    CHECK(f.get(2, "Accessible", "Name").string == "Run");
    CHECK(f.get(1, "Selection", "NSelectedChildren").asInt() == 1);
    CHECK(f.get(5, "Value", "CurrentValue").asDouble() == 3);
    CHECK(f.call(1, prop, "GetAll", {s("org.a11y.atspi.Application")}).signature() == "a{sv}");
    auto xml = f.call(2, intro, "Introspect");
    CHECK(xml.body[0].string.find("DoAction") != std::string::npos);
    CHECK(f.call(2, "Action", "DoAction", {u(0)}).type == Type::Error);
    CHECK(f.call(999, "Accessible", "GetChildren").type == Type::Error);
    auto rows = f.call(0, "Cache", "GetItems");
    CHECK(rows.signature() == "a((so)(so)(so)iiassusau)");
    CHECK(rows.body[0].items.size() == 5);
    auto bytes = encode(rows);
    CHECK(std::string(bytes.begin(), bytes.end()).find("never-export") == std::string::npos);
}
void hitTesting(Fixture& f) {
    Args point{i(20), i(20), u(0)};
    auto child = f.call(1, "Component", "GetAccessibleAtPoint", point);
    CHECK(child.signature() == "(so)");
    CHECK(child.body[0].items[0].string == ":1.42");
    CHECK(child.body[0].items[1].string == path(2));
    CHECK(f.call(2, "Component", "Contains", point).body[0].bits);
    auto leaf = f.call(2, "Component", "GetAccessibleAtPoint", point);
    CHECK(leaf.signature() == "(so)");
    CHECK(leaf.body[0].items[0].string.empty());
    CHECK(leaf.body[0].items[1].string == "/org/a11y/atspi/null");
    auto gap = f.call(1, "Component", "GetAccessibleAtPoint", {i(1), i(1), u(0)});
    CHECK(gap.body[0].items[1].string == "/org/a11y/atspi/null");
}
void malformedStrings(Fixture& f) {
    auto snap = sample();
    auto& editor = snap->nodes[2];
    const std::string bad = std::string("a\0\xff\x80", 4) + "é";
    const std::string clean = "a\ufffd\ufffd\ufffdé";
    editor.name = editor.description = editor.semanticId = editor.value = bad;
    editor.text->caretByte = editor.text->lengthBytes = bad.size();
    ui::SemanticDelta delta;
    delta.upserts.push_back(editor);
    delta.announcements.push_back({1, bad, bad, true});
    f.bridge.onSnapshot(snap, &delta);
    CHECK(f.bridge.active());
    for (auto detail : {"accessible-name", "accessible-description", "accessible-value"}) {
        auto event = f.access.receive();
        CHECK(event.member == "PropertyChange");
        CHECK(event.body[0].string == detail);
        CHECK(event.body[3].items[0].string == clean);
    }
    CHECK(f.access.receive().member == "TextCaretMoved");
    auto announcement = f.access.receive();
    CHECK(announcement.member == "Announcement");
    CHECK(announcement.body[3].items[0].string == clean + " " + clean);
    for (auto property : {"Name", "Description", "AccessibleId"})
        CHECK(f.get(3, "Accessible", property).string == clean);
    CHECK(f.get(3, "Text", "CharacterCount").asInt() == 5);
    CHECK(f.call(3, "Text", "GetText", {i(0), i(-1)}).body[0].string == clean);
    CHECK(f.call(3, "Text", "GetText", {i(4), i(5)}).body[0].string == "é");
    auto cache = f.call(0, "Cache", "GetItems");
    CHECK(cache.body[0].items[2].items[6].string == clean);
    CHECK(f.bridge.active());
    f.bridge.onSnapshot(f.snap, nullptr);
}
void oversizedMessages(Fixture& f) {
    auto snap = sample();
    snap->nodes[1].name.assign(maxMessageSize, 'x');
    ui::SemanticDelta delta;
    delta.upserts.push_back(snap->nodes[1]);
    f.bridge.onSnapshot(snap, &delta);
    CHECK(f.bridge.active());
    auto reply = f.call(2, prop, "Get", {s("org.a11y.atspi.Accessible"), s("Name")});
    CHECK(reply.type == Type::Error);
    CHECK(reply.error == "org.freedesktop.DBus.Error.Failed");
    CHECK(f.get(1, "Accessible", "Name").string == "Demo");
    f.bridge.onSnapshot(f.snap, nullptr);
}
void twoWindows() {
    Fixture first, second;
    first.connect(first.session, first.access);
    second.connect(second.session, second.access);
    CHECK(first.get(1, "Accessible", "Name").string == "Demo");
    CHECK(second.get(1, "Accessible", "Name").string == "Demo");
    CHECK(second.call(2, "Component", "GrabFocus").body[0].bits);
    second.loop.run();
    CHECK(second.calls.size() == 1 && second.calls.front().action == Action::Focus);
    CHECK(first.calls.empty());
    second.bridge.stop();
    CHECK(first.call(2, "Action", "DoAction", {i(0)}).body[0].bits);
    first.loop.run();
    CHECK(first.calls.size() == 1 && first.calls.front().action == Action::Click);
}

void actions(Fixture& f) {
    CHECK(f.call(2, "Action", "DoAction", {i(0)}).body[0].bits);
    CHECK(f.calls.empty());
    f.loop.run();
    CHECK(f.calls.back().action == Action::Click);
    CHECK(f.calls.back().targetId == 2);
    CHECK(f.call(2, "Component", "GrabFocus").body[0].bits);
    f.loop.run();
    CHECK(f.calls.back().action == Action::Focus);
    CHECK(f.call(5, "Value", "SetCurrentValue", {V::real(5.5)}).body[0].bits);
    f.loop.run();
    CHECK(f.calls.back().numberArg == 5.5);
    CHECK(f.call(3, "Text", "GetText", {i(1), i(3)}).body[0].string == "😀é");
    CHECK(f.get(3, "Text", "CaretOffset").asInt() == 2);
    CHECK(f.get(3, "Text", "CharacterCount").asInt() == 4);
    CHECK(f.call(3, "Text", "SetSelection", {i(0), i(1), i(3)}).body[0].bits);
    f.loop.run();
    CHECK(f.calls.back().selAnchor == 1);
    CHECK(f.calls.back().selCaret == 7);
    CHECK(f.call(4, "Text", "GetText", {i(0), i(-1)}).body[0].string.empty());
    CHECK(f.get(4, "Text", "CharacterCount").asInt() == 0);
}
void privateAnnouncements(Fixture& f) {
    auto next = sample();
    next->nodes[2].sensitive = true;
    f.bridge.onSnapshot(next, nullptr);
    ui::SemanticDelta delta;
    delta.upserts.push_back(next->nodes[2]);
    for (auto id : {3, 4, 99})
        delta.announcements.push_back({static_cast<ui::NodeId>(id), "private", "details", false});
    delta.announcements.push_back({0, "Public", "announcement", true});
    f.bridge.onSnapshot(next, &delta);
    auto event = f.access.receive();
    CHECK(event.member == "Announcement");
    CHECK(event.body[3].items[0].string == "Public announcement");
    CHECK(f.get(3, "Text", "CaretOffset").asInt() == 0);
    f.bridge.onSnapshot(f.snap, nullptr);
}
void events(Fixture& f) {
    auto next = std::make_shared<ui::SemanticSnapshot>(*f.snap);
    auto& n = next->nodes[2];
    n.name = "Editor";
    n.states.focused = true;
    n.text->caretByte = 7;
    ui::SemanticDelta d;
    d.upserts.push_back(n);
    d.removed = {5};
    d.announcements.push_back({1, "Title", "Detail", true});
    next->nodes.pop_back();
    next->nodes[0].children.pop_back();
    f.bridge.onSnapshot(next, &d);
    for (auto name :
         {"ChildrenChanged", "StateChanged", "PropertyChange", "TextCaretMoved", "Announcement"}) {
        auto m = f.access.receive();
        CHECK(m.type == Type::Signal);
        CHECK(m.member == name);
        CHECK(m.signature() == "siiva{sv}");
    }
}
void resync(Fixture& f) {
    close(f.access.server);
    f.access.server = -1;
    f.access.ready(f.loop);
    CHECK(!f.bridge.active());
    CHECK(f.loop.activeFdWatchCount() == 0);
    Pair a, b;
    f.connect(a, b);
    b.sendMessage(f.loop, Message::call(":1.42", root, "org.a11y.atspi.Accessible", "GetChildren"));
    CHECK(b.receive().body[0].items.size() == 3);
    f.bridge.stop();
    CHECK(f.loop.activeFdWatchCount() == 0);
}
void performance() {
    Fixture f;
    f.connect(f.session, f.access);
    auto snap = sample();
    snap->nodes.resize(1);
    snap->nodes.front().children.clear();
    for (unsigned j = 2; j < 1002; ++j) {
        ui::A11yNode n;
        n.id = j;
        n.parentId = 1;
        snap->nodes.front().children.push_back(j);
        snap->nodes.push_back(n);
    }
    f.bridge.onSnapshot(snap, nullptr);
    auto start = std::chrono::steady_clock::now();
    auto r = f.call(1, "Accessible", "GetChildren");
    auto elapsed = std::chrono::steady_clock::now() - start;
    CHECK(r.body[0].items.size() == 1000);
    CHECK(r.body[0].items.back().items[1].string == path(1001));
    std::printf("GetChildren 1000 nodes %.3f ms\n",
                std::chrono::duration<double, std::milli>(elapsed).count());
    CHECK(elapsed < std::chrono::seconds(2));
}
void portal() {
    Pair pair;
    std::thread service([&] {
        auto m = pair.receive();
        CHECK(m.interface == "org.freedesktop.portal.Settings");
        CHECK(m.member == "Read");
        CHECK(m.body[0].string == "org.freedesktop.appearance");
        CHECK(m.body[1].string == "color-scheme");
        auto reply = m.reply({V::variant(V::variant(u(1)))});
        reply.serial = 12;
        auto wrong = reply;
        wrong.replySerial = 42;
        pair.sendBytes(encode(wrong));
        auto signal = Message::call("", "/test", "org.example.Test", "Changed");
        signal.type = Type::Signal;
        signal.serial = 13;
        signal.replySerial = m.serial;
        pair.sendBytes(encode(signal));
        for (auto b : encode(reply))
            pair.sendBytes({&b, 1});
    });
    CHECK(queryPortalColorScheme(pair.client) == 1);
    service.join();
    close(pair.client);
}
void checkAttrMap(const V& dict, std::string_view key, std::string_view expected) {
    bool found = false;
    for (const auto& entry : dict.items) {
        if (entry.items.size() == 2 && entry.items[0].string == key) {
            CHECK(entry.items[1].string == expected);
            found = true;
        }
    }
    CHECK(found);
}
bool hasAttrKey(const V& dict, std::string_view key) {
    for (const auto& entry : dict.items) {
        if (entry.items.size() == 2 && entry.items[0].string == key) return true;
    }
    return false;
}
void tableAndRichTextAtspi(Fixture& f) {
    auto snap = sample();
    ui::A11yNode table;
    table.id = 10;
    table.parentId = 1;
    table.role = ui::SemanticRole::Table;
    table.children = {11};
    ui::A11yNode row;
    row.id = 11;
    row.parentId = 10;
    row.role = ui::SemanticRole::TableRow;
    row.states.selected = true;
    row.children = {12};
    ui::A11yNode cell;
    cell.id = 12;
    cell.parentId = 11;
    cell.role = ui::SemanticRole::TableCell;
    cell.name = "Subject";
    cell.value = "Résumé";
    cell.rowKey = "msg-42";
    cell.tableCell = ui::A11yTableCellInfo{2, 1, 1, 1, "Subject", true};
    ui::A11yNode doc;
    doc.id = 13;
    doc.parentId = 1;
    doc.role = ui::SemanticRole::RichText;
    doc.value = "Hi 😀!\nLine two";
    doc.text = ui::A11yTextInfo{0, 0, doc.value.size(), false, true, true};
    doc.actions = actionBit(Action::SetTextSelection);
    snap->nodes[0].children.push_back(10);
    snap->nodes[0].children.push_back(13);
    snap->nodes.push_back(table);
    snap->nodes.push_back(row);
    snap->nodes.push_back(cell);
    snap->nodes.push_back(doc);
    f.bridge.onSnapshot(snap, nullptr);

    CHECK(f.get(10, "Table", "NRows").asInt() == 1);
    CHECK(f.get(10, "Table", "NColumns").asInt() == 2);
    CHECK(f.get(10, "Table", "NSelectedRows").asInt() == 1);
    auto span = f.call(12, "TableCell", "GetRowColumnSpan");
    CHECK(span.signature() == "biiii");
    CHECK(span.body[0].bits && span.body[1].asInt() == 2 && span.body[2].asInt() == 1);
    CHECK(f.get(12, "TableCell", "Table").items[1].string == path(10));
    CHECK(f.get(12, "Accessible", "Name").string == "Résumé");
    CHECK(f.call(12, "Text", "GetText", {i(1), i(2)}).body[0].string == "é");
    CHECK(f.call(12, "Text", "GetNSelections").body[0].asInt() == 0);
    auto attributes = f.call(12, "Accessible", "GetAttributes");
    CHECK(attributes.signature() == "a{ss}");
    const auto& cellAttrs = attributes.body[0];
    checkAttrMap(cellAttrs, "row-index", "2");
    checkAttrMap(cellAttrs, "column-index", "1");
    checkAttrMap(cellAttrs, "column-header", "Subject");
    checkAttrMap(cellAttrs, "multi-selected", "true");
    checkAttrMap(cellAttrs, "row-key", "msg-42");

    auto docChar = f.call(13, "Text", "GetTextAtOffset", {i(3), u(0)});
    CHECK(docChar.signature() == "sii");
    CHECK(docChar.body[0].string == "😀");
    CHECK(docChar.body[1].asInt() == 3);
    CHECK(docChar.body[2].asInt() == 4);
    auto docLine = f.call(13, "Text", "GetTextAtOffset", {i(6), i(5)});
    CHECK(docLine.body[0].string == "Line two");
    CHECK(docLine.body[1].asInt() == 6);
    CHECK(docLine.body[2].asInt() == 14);
    CHECK(f.call(13, "Text", "SetSelection", {i(0), i(3), i(4)}).body[0].bits);
    f.loop.run();
    CHECK(f.calls.back().selAnchor == 3);
    CHECK(f.calls.back().selCaret == 7);
    auto sel = f.call(3, "Text", "GetSelection", {i(0)});
    CHECK(sel.signature() == "ii");
    CHECK(sel.body[0].asInt() == 1);
    CHECK(sel.body[1].asInt() == 2);

    CHECK(f.call(13, "Text", "GetText", {i(3), i(5)}).body[0].string == "😀!");
    CHECK(f.call(13, "Text", "GetTextAtOffset", {i(14), u(0)}).body[0].string.empty());
    CHECK(f.call(13, "Text", "GetTextAtOffset", {i(1), u(7)}).type == Type::Error);
    CHECK(!f.call(13, "Text", "SetSelection", {i(0), i(-1), i(2)}).body[0].bits);
    CHECK(!f.call(13, "Text", "SetSelection", {i(0), i(0), i(15)}).body[0].bits);
    CHECK(f.call(13, "Text", "GetSelection", {i(1)}).type == Type::Error);

    snap = std::make_shared<ui::SemanticSnapshot>(*snap);
    snap->nodes[7].sensitive = true;
    snap->nodes.back().sensitive = true;
    f.bridge.onSnapshot(snap, nullptr);
    auto redactedAttrs = f.call(12, "Accessible", "GetAttributes").body[0];
    CHECK(!hasAttrKey(redactedAttrs, "row-key"));
    CHECK(!hasAttrKey(redactedAttrs, "column-header"));
    CHECK(f.get(12, "Accessible", "Name").string.empty());
    CHECK(f.call(12, "Text", "GetText", {i(0), i(-1)}).body[0].string.empty());
    CHECK(f.get(13, "Text", "CharacterCount").asInt() == 0);
    CHECK(!f.call(13, "Text", "SetSelection", {i(0), i(0), i(0)}).body[0].bits);
    snap = std::make_shared<ui::SemanticSnapshot>(*snap);
    snap->nodes.back().sensitive = false;
    snap->nodes.back().text.reset();
    f.bridge.onSnapshot(snap, nullptr);
    CHECK(f.call(13, "Text", "GetNSelections").body[0].asInt() == 0);
    f.bridge.onSnapshot(f.snap, nullptr);
}
#endif
} // namespace
int main(int argc, char** argv) {
    fragmentation();
    bigEndian();
    malformed();
    addresses();
    providers();
    privateProviders();
    spinBox();
    platformFacade();
    if (argc == 2 && std::string_view(argv[1]) == "--portable")
        return 0;
#ifdef __linux__
    Fixture f;
    f.connect(f.session, f.access);
    twoWindows();
    queries(f);
    hitTesting(f);
    malformedStrings(f);
    oversizedMessages(f);
    actions(f);
    tableAndRichTextAtspi(f);
    privateAnnouncements(f);
    events(f);
    resync(f);
    performance();
    portal();
#endif
}
