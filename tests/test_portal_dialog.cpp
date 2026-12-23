// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "../src/window/portal_dialog.h"
#include "../src/window/platform_logic.h"
#include <nuski/core/dbus_wire.h>
#include <nuski/window/window.h>

#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <thread>
#include <unistd.h>
#include <utility>

namespace {
using namespace nuski::core::dbus;
using namespace nuski::window;
using namespace nuski::window::detail;
using V = Value;

void check(bool ok, int line) {
    if (ok) return;
    std::fprintf(stderr, "portal dialog check failed on line %d\n", line);
    std::abort();
}
#define CHECK(condition) check(static_cast<bool>(condition), __LINE__)

struct XcbParent : Window {
    NativeSurfaceHandle surfaceHandle() const noexcept override {
        NativeSurfaceHandle handle;
        handle.kind = SurfaceKind::Xcb;
        handle.windowId = 0x1abc;
        return handle;
    }
    unsigned logicalWidth() const noexcept override { return 1; }
    unsigned logicalHeight() const noexcept override { return 1; }
    unsigned physicalWidth() const noexcept override { return 1; }
    unsigned physicalHeight() const noexcept override { return 1; }
    float scale() const noexcept override { return 1; }
    void setTitle(std::string_view) override {}
    void setCursor(CursorShape) override {}
    void setImeCursorRect(nuski::gfx::RectF) override {}
    void show() override {}
    void hide() override {}
    void close() override {}
    bool isClosed() const noexcept override { return false; }
    void requestFrame() override {}
    void activate(std::string_view) override {}
    void requestActivationToken(std::string_view, std::function<void(std::string)>) override {}
    void setClipboardText(std::string_view) override {}
    std::string clipboardText() const override { return {}; }
    void setEventCallback(EventCallback) override {}
    void injectEvent(const InputEvent&) override {}
    bool commitSoftwarePixels(std::span<const std::uint8_t>, unsigned, unsigned) override {
        return false;
    }
};

struct WaylandParent final : XcbParent {
    void exportPortalParentHandle(std::function<void(std::string)> cb) const override {
        cb("wayland:test-handle");
    }
};

enum class Scenario { Open, Save, Folder, Cancel, Failed, Error, Disconnect, InvalidUri };

const V& option(const V& dict, std::string_view key, std::string_view signature) {
    for (const auto& entry : dict.items) {
        if (entry.items[0].string != key) continue;
        const auto& value = entry.items[1].items.front();
        CHECK(value.signature == signature);
        return value;
    }
    CHECK(false);
    std::abort();
}

bool hasOption(const V& dict, std::string_view key) {
    for (const auto& entry : dict.items) {
        if (entry.items[0].string == key) return true;
    }
    return false;
}

void checkPattern(const V& pattern, std::string_view expected) {
    CHECK(pattern.items.size() == 2);
    CHECK(pattern.items[0].bits == 0);
    CHECK(pattern.items[1].string == expected);
}

void checkOpenFilters(const V& dict) {
    const auto& list = option(dict, "filters", "a(sa(us))").items;
    CHECK(list.size() == 3);
    CHECK(list[0].items[0].string == "Text");
    CHECK(list[0].items[1].items.size() == 2);
    checkPattern(list[0].items[1].items[0], "*.txt");
    checkPattern(list[0].items[1].items[1], "*.md");
    CHECK(list[1].items[0].string == "Makefile* *.json");
    CHECK(list[1].items[1].items.size() == 2);
    checkPattern(list[1].items[1].items[0], "Makefile*");
    checkPattern(list[1].items[1].items[1], "*.json");
    CHECK(list[2].items[0].string == "All");
    CHECK(list[2].items[1].items.size() == 1);
    checkPattern(list[2].items[1].items[0], "*");
}

void checkSaveFilters(const V& dict) {
    const auto& list = option(dict, "filters", "a(sa(us))").items;
    CHECK(list.size() == 1);
    CHECK(list[0].items[0].string == "Text");
    CHECK(list[0].items[1].items.size() == 2);
    checkPattern(list[0].items[1].items[0], "*.txt");
    checkPattern(list[0].items[1].items[1], "*.md");
}

void checkOptions(const V& dict, Scenario scenario) {
    if (scenario == Scenario::Save) {
        CHECK(dict.items.size() == 4);
        CHECK(option(dict, "current_name", "s").string == "notes.txt");
        std::string dir;
        for (auto& byte : option(dict, "current_folder", "ay").items)
            dir.push_back(static_cast<char>(byte.bits));
        CHECK(dir == std::string("/tmp/notes\0", 11));
        checkSaveFilters(dict);
        return;
    }
    if (scenario == Scenario::Folder) {
        CHECK(dict.items.size() == 3);
        CHECK(!hasOption(dict, "filters"));
        CHECK(option(dict, "directory", "b").bits == 1);
        CHECK(option(dict, "multiple", "b").bits == 0);
        return;
    }
    CHECK(option(dict, "multiple", "b").bits == 1);
    if (scenario == Scenario::Cancel) {
        CHECK(!hasOption(dict, "filters"));
        return;
    }
    checkOpenFilters(dict);
}

std::string checkChooser(const Message& m, Scenario scenario) {
    CHECK(m.destination == "org.freedesktop.portal.Desktop");
    CHECK(m.path == "/org/freedesktop/portal/desktop");
    CHECK(m.interface == "org.freedesktop.portal.FileChooser");
    CHECK(m.member == (scenario == Scenario::Save ? "SaveFile" : "OpenFile"));
    CHECK(m.signature() == "ssa{sv}");
    std::string parent;
    if (scenario == Scenario::Open) parent = "x11:1abc";
    if (scenario == Scenario::Save) parent = "wayland:test-handle";
    CHECK(m.body[0].string == parent);
    CHECK(m.body[1].string == "Choose");
    checkOptions(m.body[2], scenario);
    const auto& token = option(m.body[2], "handle_token", "s").string;
    CHECK(!token.empty());
    return "/org/freedesktop/portal/desktop/request/1_42/" + token;
}

Message signalFor(const std::string& path, Scenario scenario, std::string_view badUri) {
    auto uris = V::array("s", {V::text("file:///tmp/my%20file%20%C3%A9.txt"),
                               V::text("file://localhost/tmp/second.txt")});
    if (scenario == Scenario::InvalidUri) uris.items.back() = V::text(std::string(badUri));
    if (scenario == Scenario::Save) uris = V::array("s", {V::text("file:///tmp/notes.txt")});
    if (scenario == Scenario::Folder) uris = V::array("s", {V::text("file:///tmp")});
    unsigned code = scenario == Scenario::Cancel ? 1 : scenario == Scenario::Failed ? 2 : 0;
    auto results = V::array("{sv}");
    if (!code) results.items.push_back(V::entry("uris", std::move(uris)));
    auto signal = Message::call("", path, "org.freedesktop.portal.Request", "Response",
                                {V::number('u', code), std::move(results)});
    signal.type = Type::Signal;
    return signal;
}

struct Broker {
    int fd;
    unsigned serial{100};

    void expectLine(std::string_view expected) {
        std::string line(expected.size(), ' ');
        CHECK(recv(fd, line.data(), line.size(), MSG_WAITALL) == static_cast<ssize_t>(line.size()));
        CHECK(line == expected);
    }

    template<class Buffer>
    void writeAll(const Buffer& bytes) {
        std::size_t offset = 0;
        while (offset < bytes.size()) {
            auto n = send(fd, bytes.data() + offset, bytes.size() - offset, MSG_NOSIGNAL);
            CHECK(n > 0);
            offset += n;
        }
    }

    Bytes frame(Message m, std::string sender = ":1.7") {
        m.serial = ++serial;
        m.sender = std::move(sender);
        auto bytes = encode(m);
        CHECK(!bytes.empty());
        return bytes;
    }

    Message readCall() {
        StreamParser parser;
        std::vector<Message> calls;
        while (calls.empty()) {
            std::uint8_t buf[4096];
            auto n = recv(fd, buf, sizeof buf, 0);
            CHECK(n > 0);
            CHECK(parser.feed({buf, static_cast<std::size_t>(n)}, calls));
        }
        CHECK(calls.size() == 1 && calls.front().type == Type::Call);
        return std::move(calls.front());
    }

    Message busCall(std::string_view method) {
        auto m = readCall();
        CHECK(m.destination == "org.freedesktop.DBus");
        CHECK(m.path == "/org/freedesktop/DBus");
        CHECK(m.interface == m.destination);
        CHECK(m.member == method);
        return m;
    }

    std::string match() {
        auto m = busCall("AddMatch");
        CHECK(m.signature() == "s");
        char byte;
        CHECK(recv(fd, &byte, 1, MSG_DONTWAIT) == -1 && errno == EAGAIN);
        writeAll(frame(m.reply()));
        return m.body[0].string;
    }

    static constexpr std::string_view expectedRule =
        "type='signal',sender='org.freedesktop.portal.Desktop',"
        "interface='org.freedesktop.portal.Request',member='Response'";

    Bytes helloReply() {
        expectLine(externalAuth(geteuid()));
        writeAll(std::string_view("OK 0123456789abcdef0123456789abcdef\r\n"));
        expectLine(beginSession);
        auto hello = busCall("Hello");
        return frame(hello.reply({V::text(":1.42")}));
    }

    void hello() { writeAll(helloReply()); }

    void theme(unsigned scheme) {
        auto reply = helloReply();
        auto signal = Message::call("", "/org/freedesktop/DBus", "org.freedesktop.DBus",
                                    "NameAcquired", {V::text(":1.42")});
        signal.type = Type::Signal;
        auto bytes = frame(std::move(signal), "org.freedesktop.DBus");
        auto split = bytes.begin() + bytes.size() / 2;
        reply.insert(reply.end(), bytes.begin(), split);
        writeAll(reply);
        auto read = readCall();
        CHECK(read.serial == 2 && read.destination == "org.freedesktop.portal.Desktop");
        CHECK(read.interface == "org.freedesktop.portal.Settings" && read.member == "Read");
        CHECK(read.signature() == "ss" && read.body[0].string == "org.freedesktop.appearance");
        CHECK(read.body[1].string == "color-scheme");
        writeAll(Bytes(split, bytes.end()));
        auto value = V::variant(V::number('u', scheme));
        if (scheme == 1) value = V::variant(std::move(value));
        writeAll(frame(read.reply({std::move(value)})));
    }

    Message handshake() {
        hello();
        CHECK(match() == expectedRule);
        return readCall();
    }

    void sendUnrelatedError() {
        Message err;
        err.type = Type::Error;
        err.replySerial = 99999;
        err.error = "org.freedesktop.DBus.Error.Failed";
        writeAll(frame(std::move(err)));
    }

    void finish(const Message& chooser, std::string path, Scenario scenario,
                std::string_view badUri) {
        if (scenario == Scenario::Save) path += "_other";
        auto reply = frame(chooser.reply({V::text(path, 'o')}));
        if (scenario == Scenario::Open) {
            // Spoofed/unrelated early signals before or after must not clobber a legitimate early Response.
            writeAll(frame(signalFor(path, Scenario::Cancel, {}), ":1.99"));
            writeAll(frame(signalFor(path + "_unrelated", Scenario::Cancel, {})));
            writeAll(frame(signalFor(path, scenario, badUri)));
            writeAll(frame(signalFor(path, Scenario::Cancel, {}), ":1.99"));
            writeAll(reply);
            return;
        }
        if (scenario == Scenario::Save) {
            // Early Response on an unpredicted v1 request path before method reply.
            writeAll(frame(signalFor(path, scenario, badUri)));
            writeAll(reply);
            return;
        }
        if (scenario == Scenario::Folder) {
            auto response = frame(signalFor(path, scenario, badUri));
            reply.insert(reply.end(), response.begin(), response.end());
            writeAll(reply);
            return;
        }
        writeAll(reply);
        if (scenario == Scenario::Disconnect) return;
        sendUnrelatedError();
        writeAll(frame(signalFor(path, Scenario::Open, {}), ":1.99"));
        writeAll(frame(signalFor(path + "_unrelated", Scenario::Cancel, {})));
        writeAll(frame(signalFor(path, scenario, badUri)));
    }

    void run(Scenario scenario, std::string_view badUri) {
        auto chooser = handshake();
        auto path = checkChooser(chooser, scenario);
        if (scenario == Scenario::Error) {
            auto error = chooser.reply();
            error.type = Type::Error;
            error.error = "org.freedesktop.DBus.Error.ServiceUnknown";
            writeAll(frame(std::move(error)));
            return;
        }
        finish(chooser, std::move(path), scenario, badUri);
    }
};

PortalResult invoke(Scenario scenario, const std::string& address) {
    FileDialogOptions opts;
    opts.title = "Choose";
    opts.multiple = true;
    if (scenario == Scenario::Folder) {
        opts.filters = {{"Text", {".txt"}}};
        return portalSelectFolderDialog(nullptr, opts, address);
    }
    if (scenario == Scenario::Save) {
        opts.filters = {{"Text", {"txt", "*.md"}}};
        opts.initialDir = "/tmp/notes";
        opts.defaultName = "notes.txt";
        WaylandParent parent;
        return portalSaveFileDialog(&parent, opts, address);
    }
    if (scenario == Scenario::Cancel) {
        opts.filters = {{"Empty", {}}, {"Blank", {""}}};
    } else {
        opts.filters = {
            {"Text", {".txt", "", "*.md"}},
            {"", {"Makefile*", ".json"}},
            {"Empty", {}},
            {"OnlyBlank", {"", ""}},
            {"All", {"*"}},
        };
    }
    XcbParent parent;
    return portalOpenFileDialog(scenario == Scenario::Open ? &parent : nullptr, opts, address);
}

int bindTestSocket(const std::string& name, bool abstract) {
    int listener = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    CHECK(listener >= 0);
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    CHECK(name.size() < sizeof addr.sun_path);
    std::memcpy(addr.sun_path + abstract, name.data(), name.size());
    auto len = static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + name.size() + 1);
    if (bind(listener, reinterpret_cast<sockaddr*>(&addr), len) != 0) {
        std::perror(abstract ? "bind abstract portal socket" : "bind portal socket path");
        close(listener);
        std::abort();
    }
    CHECK(listen(listener, 4) == 0);
    return listener;
}

PortalResult run(Scenario scenario, std::string_view badUri = {}) {
    char dir[] = "/tmp/nuski-portal-XXXXXX";
    CHECK(mkdtemp(dir));
    const bool abstract = scenario == Scenario::Folder;
    std::string name = std::string(dir) + "/test bus";
    int listener = bindTestSocket(name, abstract);
    std::string address = "unix:path=/bad%00;unix:path=/bad%ZZ;unix:guid=abc,";
    address += abstract ? "abstract=" : "path=";
    address += std::string(dir) + "/test%20bus";
    if (scenario == Scenario::Folder) {
        CHECK(setenv("DBUS_SESSION_BUS_ADDRESS", address.c_str(), 1) == 0);
        address.clear();
    }
    std::thread server([&] {
        int peer = accept(listener, nullptr, nullptr);
        CHECK(peer >= 0);
        Broker{peer}.run(scenario, badUri);
        close(peer);
    });
    auto result = invoke(scenario, address);
    server.join();
    close(listener);
    if (!abstract) CHECK(unlink(name.c_str()) == 0);
    CHECK(rmdir(dir) == 0);
    return result;
}

struct EnvGuard {
    std::string key;
    std::optional<std::string> previous;

    EnvGuard(std::string k, const std::string& value) : key(std::move(k)) {
        if (const char* cur = std::getenv(key.c_str())) previous = cur;
        CHECK(setenv(key.c_str(), value.c_str(), 1) == 0);
    }
    ~EnvGuard() {
        if (previous) CHECK(setenv(key.c_str(), previous->c_str(), 1) == 0);
        else CHECK(unsetenv(key.c_str()) == 0);
    }
};

void writeFakeZenity(const std::string& scriptPath, const std::string& markerPath) {
    FILE* f = std::fopen(scriptPath.c_str(), "wb");
    CHECK(f != nullptr);
    std::string body = "#!/bin/sh\n: > \"" + markerPath + "\"\necho /tmp/from-zenity\n";
    CHECK(std::fwrite(body.data(), 1, body.size(), f) == body.size());
    CHECK(std::fclose(f) == 0);
    CHECK(chmod(scriptPath.c_str(), 0755) == 0);
}

void serveCancelOnly(int listener, int count) {
    for (int i = 0; i < count; ++i) {
        int peer = accept(listener, nullptr, nullptr);
        CHECK(peer >= 0);
        Broker broker{peer};
        auto chooser = broker.handshake();
        const auto& token = option(chooser.body[2], "handle_token", "s").string;
        auto path = "/org/freedesktop/portal/desktop/request/1_42/" + token;
        broker.writeAll(broker.frame(chooser.reply({V::text(path, 'o')})));
        broker.writeAll(broker.frame(signalFor(path, Scenario::Cancel, {})));
        close(peer);
    }
}

void noZenityFallbackOnCancel() {
    char dir[] = "/tmp/nuski-portal-zenity-XXXXXX";
    CHECK(mkdtemp(dir));
    std::string sockPath = std::string(dir) + "/bus";
    std::string zenityPath = std::string(dir) + "/zenity";
    std::string markerPath = std::string(dir) + "/zenity-ran";
    writeFakeZenity(zenityPath, markerPath);
    int listener = bindTestSocket(sockPath, false);

    const char* curPath = std::getenv("PATH");
    EnvGuard pathGuard("PATH", std::string(dir) + ":" + (curPath ? curPath : ""));
    EnvGuard busGuard("DBUS_SESSION_BUS_ADDRESS", "unix:path=" + sockPath);

    std::thread server(serveCancelOnly, listener, 3);
    FileDialogOptions opts;
    opts.title = "Cancel Test";
    CHECK(openFileDialog(nullptr, opts).empty());
    CHECK(!saveFileDialog(nullptr, opts).has_value());
    CHECK(!selectFolderDialog(nullptr, opts).has_value());
    server.join();

    CHECK(access(markerPath.c_str(), F_OK) != 0);
    close(listener);
    CHECK(unlink(sockPath.c_str()) == 0);
    CHECK(unlink(zenityPath.c_str()) == 0);
    CHECK(rmdir(dir) == 0);
}

void portalTheme() {
    char dir[] = "/tmp/nuski-theme-XXXXXX";
    CHECK(mkdtemp(dir));
    const auto name = std::string(dir) + "/bus";
    int listener = bindTestSocket(name, false);
    EnvGuard bus("DBUS_SESSION_BUS_ADDRESS", "unix:path=" + name);
    std::thread server([&] {
        for (unsigned scheme : {1u, 2u, 1u, 0u, 3u}) {
            int peer = accept(listener, nullptr, nullptr);
            CHECK(peer >= 0);
            Broker broker{peer};
            broker.theme(scheme);
            close(peer);
        }
    });
    CHECK(querySystemTheme().dark);
    CHECK(!querySystemTheme().dark);
    CHECK(portalDarkPreference() == true);
    CHECK(!portalDarkPreference().has_value());
    CHECK(!portalDarkPreference().has_value());
    server.join();
    // Keep listening without answering authentication.
    const auto start = std::chrono::steady_clock::now();
    CHECK(!portalDarkPreference().has_value());
    CHECK(std::chrono::steady_clock::now() - start < std::chrono::milliseconds(400));
    close(listener);
    CHECK(unlink(name.c_str()) == 0);
    CHECK(rmdir(dir) == 0);
}

void selections() {
    auto open = run(Scenario::Open);
    CHECK(open.status == PortalStatus::Selected);
    CHECK(open.paths == std::vector<std::string>({"/tmp/my file \xc3\xa9.txt", "/tmp/second.txt"}));
    auto save = run(Scenario::Save);
    CHECK(save.status == PortalStatus::Selected);
    CHECK(save.paths == std::vector<std::string>{"/tmp/notes.txt"});
    auto folder = run(Scenario::Folder);
    CHECK(folder.status == PortalStatus::Selected);
    CHECK(folder.paths == std::vector<std::string>{"/tmp"});
}

void failures() {
    auto cancel = run(Scenario::Cancel);
    CHECK(cancel.status == PortalStatus::Cancelled && cancel.paths.empty());
    for (auto scenario : {Scenario::Failed, Scenario::Error, Scenario::Disconnect})
        CHECK(run(scenario).status == PortalStatus::Unavailable);
    for (auto uri : {"https://example.org/", "file://remote/tmp", "file:/tmp/bad",
                     "file:///tmp/%00hidden", "file:///tmp/%xx", "file:///tmp/%"}) {
        auto result = run(Scenario::InvalidUri, uri);
        CHECK(result.status == PortalStatus::Unavailable && result.paths.empty());
    }
    CHECK(unsetenv("DBUS_SESSION_BUS_ADDRESS") == 0);
    CHECK(portalOpenFileDialog(nullptr, {}).status == PortalStatus::Unavailable);
}
} // namespace

int main() {
    portalTheme();
    selections();
    failures();
    noZenityFallbackOnCancel();
}
