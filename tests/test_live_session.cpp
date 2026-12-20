// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/agent/live_session.h>
#include <nuski/core/event_loop.h>
#include <nuski/core/fs.h>
#include <nuski/core/ipc.h>
#include <nuski/gfx/image.h>
#include <nuski/ui/controls.h>
#include <nuski/ui/text_controls.h>
#include <nuski/ui/ui_context.h>
#include <nuski/window/window.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <future>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <utility>
#include <variant>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#endif

namespace {
using namespace nuski;
using namespace std::chrono_literals;
namespace fs = std::filesystem;
using Json = core::JsonValue;
using Object = Json::Object;
using Socket = core::LocalSocket;
using Time = std::chrono::steady_clock;

void check(bool passed, const char* expression, int line) {
    if (!passed) throw std::runtime_error(std::string(expression) + " at " + std::to_string(line));
}
#define CHECK(expr) check((expr), #expr, __LINE__)

const Json& get(const Json& value, const char* key) {
    auto obj = value.getIf<Object>();
    if (!obj || !obj->contains(key)) throw std::runtime_error(value.serialize());
    return obj->at(key);
}

Json rpc(std::string_view method, Object params = {}) {
    return Object{{"jsonrpc", "2.0"}, {"id", 42}, {"method", method}, {"params", std::move(params)}};
}

void rejected(const Json& reply, int code) {
    CHECK(get(get(reply, "error"), "code") == Json(code));
}

bool advertises(const Json& hello, std::string_view method) {
    auto caps = get(hello, "capabilities").getIf<Json::Array>();
    CHECK(caps != nullptr);
    return std::ranges::find(*caps, Json(method)) != caps->end();
}

fs::path endpoint() {
    auto dir = "nk-" + core::sha256(core::uuidV4()).substr(0, 12);
    auto path = fs::temp_directory_path() / dir / "s";
#ifndef _WIN32
    if (path.native().size() >= 104) return fs::path("/tmp") / dir / "s";
#endif
    return path;
}

struct Fixture {
    EventLoop loop;
    ui::UiContext ctx{gfx::FontFace::loadFile(NUSKI_TEST_FONT).value(), themeTokens(), &loop};
    ui::FlexBox root{ui::Direction::Column};
    ui::ToggleSwitch& toggle = root.emplace<ui::ToggleSwitch>("Sync");
    std::unique_ptr<window::Window> window = window::Window::createHeadless({});
    agent::LiveSessionOptions options;
    std::unique_ptr<agent::LiveAgentSession> session;
    int paints{};

    Fixture() {
        options.socketPath = endpoint();
        options.artifactRoot = options.socketPath.parent_path();
        toggle.semanticId = "sync";
        window->setEventCallback([this](const window::InputEvent& event) {
            if (std::holds_alternative<window::PaintEvent>(event)) ++paints;
        });
    }

    ~Fixture() {
        session.reset();
        std::error_code ec;
        fs::remove(options.socketPath.parent_path() / "shot.png", ec);
        fs::remove(options.socketPath.parent_path(), ec);
    }

    void start() {
#ifdef _WIN32
        fs::create_directory(options.socketPath.parent_path());
#endif
        auto snapshot = ctx.semanticSnapshot();
        auto revision = ctx.layoutRevision;
        session = std::make_unique<agent::LiveAgentSession>(loop, root, ctx, window.get(), options);
        CHECK(ctx.semanticSnapshot() == snapshot);
        CHECK(ctx.layoutRevision == revision);
        std::string error;
        if (!session->start(&error)) throw std::runtime_error(error);
        CHECK(session->running());
        CHECK(session->socketPath() == options.socketPath);
    }

    Socket connect() {
        Socket socket;
        CHECK(socket.connect(options.socketPath, core::Framing::Newline, 2000));
        return socket;
    }

    template<class Predicate>
    void until(Predicate ready) {
        auto deadline = Time::now() + 5s;
        while (!ready()) {
            CHECK(Time::now() < deadline);
            loop.runOnce(4);
        }
    }

    Json receive(Socket& client) {
        core::ReceiveResult reply;
        until([&] {
            reply = client.receiveResult(1);
            return reply.status != core::ReceiveStatus::Timeout;
        });
        CHECK(reply.status == core::ReceiveStatus::Ok);
        return Json::parse(reply.payload).value();
    }

    Json call(Socket& client, std::string_view method, Object params = {}, int code = 0) {
        CHECK(client.sendJson(rpc(method, std::move(params)), 1000));
        auto reply = receive(client);
        CHECK(get(reply, "id") == Json(42));
        if (!code) return get(reply, "result");
        rejected(reply, code);
        return get(reply, "error");
    }
};

// LocalSocket always terminates a line and refuses oversized sends. Use the
// underlying byte stream for incomplete and deliberately overlong test frames.
struct Stream {
#ifdef _WIN32
    HANDLE handle{INVALID_HANDLE_VALUE};

    explicit Stream(const fs::path& path) {
        const auto& wide = path.native();
        auto hash = core::sha256({reinterpret_cast<const char*>(wide.data()), wide.size() * sizeof(wchar_t)});
        auto name = L"\\\\.\\pipe\\nuski-" + std::wstring(hash.begin(), hash.end());
        handle = CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                             OPEN_EXISTING, 0, nullptr);
        CHECK(handle != INVALID_HANDLE_VALUE);
    }
    ~Stream() { CloseHandle(handle); }
    void send(std::string_view bytes) {
        DWORD written{};
        CHECK(WriteFile(handle, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr));
        CHECK(written == bytes.size());
    }
    std::string read() {
        char data[4096];
        DWORD count{};
        if (!ReadFile(handle, data, sizeof(data), &count, nullptr)) return {};
        return {data, count};
    }
#else
    int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);

    explicit Stream(const fs::path& path) {
        CHECK(fd >= 0);
        sockaddr_un address{};
        address.sun_family = AF_UNIX;
        CHECK(path.native().size() < sizeof(address.sun_path));
        std::memcpy(address.sun_path, path.c_str(), path.native().size() + 1);
#ifdef __APPLE__
        address.sun_len = sizeof(address);
        int enabled = 1;
        CHECK(!setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &enabled, sizeof(enabled)));
#endif
        CHECK(::connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0);
    }
    ~Stream() { ::close(fd); }
    void send(std::string_view bytes) {
#ifdef MSG_NOSIGNAL
        constexpr int flags = MSG_NOSIGNAL;
#else
        constexpr int flags = 0;
#endif
        while (!bytes.empty()) {
            auto n = ::send(fd, bytes.data(), bytes.size(), flags);
            CHECK(n > 0);
            bytes.remove_prefix(static_cast<std::size_t>(n));
        }
    }
    std::string read() {
        pollfd p{fd, POLLIN, 0};
        CHECK(::poll(&p, 1, 3000) > 0);
        char data[4096];
        auto n = ::recv(fd, data, sizeof(data), 0);
        CHECK(n >= 0);
        return {data, static_cast<std::size_t>(n)};
    }
#endif

    std::string readLine() {
        std::string line;
        while (line.find('\n') == std::string::npos) {
            auto chunk = read();
            CHECK(!chunk.empty());
            line += chunk;
        }
        return line;
    }
};

void trickle() {
    Fixture f;
    f.options.partialLineTimeoutMs = 3000;
    f.start();
    Stream stream(f.options.socketPath);
    int ticks{};
    auto timer = f.loop.addTimer(16, true, [&] { ++ticks; });
    auto line = rpc("session.hello").serialize() + "\n";
    for (char c : line) {
        stream.send({&c, 1});
        auto until = Time::now() + 4ms;
        f.until([&] { return Time::now() >= until; });
    }
    CHECK(ticks >= 10);
    f.loop.cancelTimer(timer);
    auto reply = std::async(std::launch::async, [&] { return stream.readLine(); });
    f.until([&] { return reply.wait_for(0ms) == std::future_status::ready; });
    CHECK(get(Json::parse(reply.get()).value(), "id") == Json(42));
}

void stalledAndIdle() {
    Fixture f;
    f.options.partialLineTimeoutMs = 120;
    f.start();
    Stream stalled(f.options.socketPath);
    f.until([&] { return f.session->activePeerCount() == 1; });
    auto idle = f.connect();
    f.until([&] { return f.session->activePeerCount() == 2; });
    f.call(idle, "session.hello");
    auto start = Time::now();
    stalled.send("{");
    f.until([&] { return f.session->activePeerCount() == 1; });
    CHECK(Time::now() - start >= std::chrono::milliseconds(f.options.partialLineTimeoutMs));
    CHECK(stalled.read().empty());
    auto writer = f.connect();
    f.call(writer, "view.configure", {{"theme", "Nord"}});
    f.call(idle, "tree.snapshot");
    f.call(idle, "view.configure", {}, -32012);
}

void observer() {
    Fixture f;
    f.options.maxReadOnlyPeers = 1;
    f.start();
    auto writer = f.connect();
    auto writerHello = f.call(writer, "session.hello");
    for (auto method : {"clock.advance", "audit.run", "audit.sweep"})
        CHECK(!advertises(writerHello, method));
    auto reader = f.connect();
    auto readerHello = f.call(reader, "session.hello");
    CHECK(advertises(readerHello, "tree.snapshot"));
    f.call(writer, "a11y.pollUpdates");
    CHECK(f.paints == 0);
    f.toggle.setChecked(true);
    f.call(reader, "tree.snapshot");
    for (auto method : {"agent.act", "input.click", "view.configure", "node.invoke", "wait.for",
                        "frame.settle", "frame.screenshot", "a11y.pollUpdates"}) {
        CHECK(advertises(writerHello, method));
        CHECK(!advertises(readerHello, method));
        auto err = f.call(reader, method, {}, -32012);
        CHECK(get(err, "message") == Json("READ_ONLY_PEER"));
    }
    auto poll = f.call(writer, "a11y.pollUpdates");
    auto updates = get(poll, "updates").getIf<Json::Array>();
    CHECK(updates != nullptr);
    CHECK(std::ranges::any_of(*updates, [](const Json& update) {
        return get(update, "kind") == Json("StateChanged") && get(update, "semanticId") == Json("sync") &&
               get(get(update, "states"), "checked") == Json(true);
    }));
    auto excess = f.connect();
    CHECK(excess.receiveResult(1000).status == core::ReceiveStatus::Closed);
    CHECK(f.session->activePeerCount() == 2);
}

void viewport() {
    Fixture f;
    f.window->injectEvent(window::ResizeEvent{320, 180, 640, 360, 2.f});
    auto initialLayout = f.ctx.layoutRevision;
    f.start();
    auto client = f.connect();
    auto hello = f.call(client, "session.hello");
    auto paints = f.paints;
    f.call(client, "no.suchMethod", {}, -32601);
    CHECK(f.paints == paints);
    CHECK(f.ctx.layoutRevision == initialLayout);
    CHECK(get(f.call(client, "session.hello"), "layoutRevision") == get(hello, "layoutRevision"));
    f.call(client, "audit.passive");
    CHECK(!f.ctx.semanticSnapshot());
    CHECK(f.ctx.layoutRevision == initialLayout);
    auto first = f.call(client, "tree.snapshot");
    CHECK(f.root.bounds.width == 320);
    CHECK(f.ctx.scale == 2.f);
    auto revision = get(first, "layoutRevision");
    for (auto size : {window::ResizeEvent{}, window::ResizeEvent{3840, 2160, 7680, 4320, 2.f}}) {
        f.window->injectEvent(size);
        auto layout = f.ctx.layoutRevision;
        CHECK(get(f.call(client, "session.hello"), "layoutRevision") == revision);
        f.call(client, "audit.passive");
        CHECK(f.ctx.layoutRevision == layout);
        f.call(client, "tree.snapshot");
        f.call(client, "node.inspect", {{"semanticId", "sync"}});
        auto action = f.call(client, "agent.act", {{"action", "toggle"}, {"mode", "semantic"},
                                                   {"target", Object{{"semanticId", "sync"}}}});
        CHECK(get(action, "applied") == Json(true));
        revision = get(action, "layoutRevision");
        CHECK(f.root.bounds.width == 320);
        f.call(client, "frame.screenshot", {{"path", "shot.png"}}, -32007);
    }
}

void configuration() {
    Fixture f;
    f.window->injectEvent(window::ResizeEvent{});
    f.start();
    auto client = f.connect();
    for (auto method : {"clock.advance", "audit.run", "audit.sweep"})
        f.call(client, method, {}, -32009);
    for (auto field : {"width", "height", "scale"})
        f.call(client, "view.configure", {{field, 1}}, -32009);
    auto paints = f.paints;
    f.call(client, "view.configure", {{"direction", "invalid"}}, -32602);
    CHECK(f.paints == paints);
    auto result = f.call(client, "view.configure", {{"theme", "Nord"}, {"direction", "rtl"},
                                                    {"reducedMotion", true}});
    CHECK(f.paints > paints);
    CHECK(f.ctx.reducedMotion);
    CHECK(get(result, "direction") == Json("rtl"));
    CHECK(get(result, "width") == Json(640));
    CHECK(get(result, "height") == Json(480));
    f.window->injectEvent(window::ResizeEvent{500, 300, 500, 300, 1.f});
    auto layout = f.ctx.layoutRevision;
    f.call(client, "session.hello");
    f.call(client, "audit.passive");
    CHECK(f.ctx.layoutRevision == layout);
    f.call(client, "tree.snapshot");
    CHECK(f.root.bounds.width == 500);
}

void waitLimits() {
    constexpr std::pair<int, int> cases[]{{10000, 60000}, {90000, 90000}, {700000, 600000}};
    for (const auto& [requestTimeout, limit] : cases) {
        Fixture f;
        f.options.requestTimeoutMs = requestTimeout;
        f.start();
        auto client = f.connect();
        f.window->injectEvent(window::ResizeEvent{320, 180, 640, 360, 2.f});
        const auto initialLayout = f.ctx.layoutRevision;
        for (auto ms : {-1, limit + 1}) {
            auto err = f.call(client, "wait.for", {{"id", "sync"}, {"timeoutMs", ms}}, -32602);
            CHECK(get(err, "message") == Json("Invalid params"));
        }
        f.call(client, "wait.for", {{"id", "sync"}, {"state", "bogus"}}, -32602);
        f.call(client, "wait.for", {{"selector", 123}}, -32602);
        f.call(client, "wait.for", {{"state", 123}}, -32602);
        f.call(client, "wait.for", {{"state", ""}}, -32602);
        f.call(client, "wait.for", {{"state", "focusable"}}, -32602);
        CHECK(f.ctx.layoutRevision == initialLayout);
        CHECK(!f.ctx.semanticSnapshot());
        CHECK(f.paints == 0);
        for (auto ms : {0, limit}) {
            auto result = f.call(client, "wait.for", {{"id", "sync"}, {"timeoutMs", ms}});
            CHECK(get(result, "matched") == Json(true));
        }
        f.toggle.states.enabled = false;
        auto disabled = f.call(client, "wait.for", {{"id", "sync"}, {"state", "disabled"}, {"timeoutMs", 0}});
        CHECK(get(disabled, "matched") == Json(true));
        CHECK(f.paints == 0);
    }
}

void asynchronous() {
    Fixture f;
    f.options.requestTimeoutMs = 100;
    f.start();
    auto client = f.connect();
    int ticks{};
    auto timer = f.loop.addTimer(16, true, [&] { ++ticks; });
    f.loop.addTimer(220, false, [&] { f.toggle.setChecked(true); });
    auto matched = f.call(client, "wait.for", {{"selector", Object{{"id", "sync"}}},
                                              {"state", "checked"}, {"timeoutMs", 1000}});
    CHECK(get(matched, "matched") == Json(true));
    CHECK(ticks >= 6);
    f.call(client, "wait.for", {{"id", "absent"}, {"timeoutMs", 35}}, -32008);
    f.loop.cancelTimer(timer);
    CHECK(f.loop.activeTimerCount() == 0);
}

void masked(const gfx::Image& image, gfx::RectF rect) {
    CHECK(!rect.empty());
    unsigned x = static_cast<unsigned>(rect.x + rect.width / 2);
    unsigned y = static_cast<unsigned>(rect.y + rect.height / 2);
    auto offset = (y * image.width + x) * 4;
    for (unsigned i = 0; i < 3; ++i) CHECK(image.pixels.at(offset + i) == 0);
    CHECK(image.pixels.at(offset + 3) == 255);
}

gfx::Image readScreenshot(const Fixture& f) {
    std::ifstream file(*f.options.artifactRoot / "shot.png", std::ios::binary);
    CHECK(file.is_open());
    std::vector<std::uint8_t> bytes(std::istreambuf_iterator<char>{file}, {});
    return gfx::decodePng(bytes).value();
}

void screenshot() {
    Fixture f;
    auto& password = f.root.emplace<ui::LineEdit>("secret");
    password.passwordMode = true;
    auto& sensitive = f.root.emplace<ui::Label>("sensitive");
    sensitive.sensitiveData = true;
    f.options.redactValues = false;
    f.start();
    auto client = f.connect();
    CHECK(!f.ctx.semanticSnapshot());
    f.call(client, "frame.screenshot", {{"path", "../outside.png"}}, -32602);
    f.call(client, "frame.screenshot", {{"path", f.options.socketPath.string()}}, -32602);
    CHECK(!f.ctx.semanticSnapshot());
    auto settled = f.call(client, "frame.settle");
    auto result = f.call(client, "frame.screenshot", {{"path", "shot.png"}, {"mask", false}});
    CHECK(get(result, "frameDigest") == get(settled, "frameDigest"));
    auto image = readScreenshot(f);
    masked(image, password.clippedBounds);
    masked(image, sensitive.clippedBounds);
}

void protocol() {
    Fixture f;
    f.options.artifactRoot.reset();
    f.start();
    auto client = f.connect();
    f.call(client, "frame.screenshot", {{"path", "shot.png"}}, -32602);
    CHECK(!f.ctx.semanticSnapshot());
    CHECK(client.send("{"));
    rejected(f.receive(client), -32700);
    CHECK(client.sendJson(Object{{"jsonrpc", "2.0"}, {"method", "view.configure"},
                                 {"params", Object{{"reducedMotion", true}}}}));
    f.until([&] { return f.ctx.reducedMotion; });
    CHECK(client.receiveResult(60).status == core::ReceiveStatus::Timeout);
    f.call(client, "session.hello");
    Stream oversized(f.options.socketPath);
    oversized.send(std::string(Socket::maxMessageBytes + 1, 'x'));
    rejected(Json::parse(oversized.readLine()).value(), -32600);
}

void shutdown() {
    Fixture f;
    f.start();
    auto client = f.connect();
    CHECK(client.sendJson(rpc("wait.for", {{"id", "never"}, {"timeoutMs", 60000}})));
    f.until([&] { return f.loop.activeTimerCount() > 0; });
    auto before = Time::now();
    f.session.reset();
    CHECK(Time::now() - before < 200ms);
    CHECK(f.loop.activeTimerCount() == 0);
    CHECK(client.receiveResult(500).status == core::ReceiveStatus::Closed);
    f.loop.runOnce();

    f.start();
    client = f.connect();
    auto frames = f.ctx.layoutEpoch() + f.ctx.retainedHits;
    CHECK(client.sendJson(rpc("frame.screenshot", {{"path", "shot.png"}})));
    f.until([&] { return f.ctx.layoutEpoch() + f.ctx.retainedHits > frames; });
    before = Time::now();
    f.session.reset();
    CHECK(Time::now() - before < 200ms);
    auto reply = client.receiveResult(100);
    if (reply.status == core::ReceiveStatus::Ok) {
        CHECK(get(Json::parse(reply.payload).value(), "result").getIf<Object>() != nullptr);
        readScreenshot(f);
    }
    f.loop.runOnce();
    auto path = agent::defaultAgentSocketPath(std::string(4096, 'x') + "/../");
    CHECK(!path.filename().empty());
    CHECK(path.native().size() < 104);
}
} // namespace

int main() {
    try {
        trickle();
        stalledAndIdle();
        observer();
        viewport();
        configuration();
        waitLimits();
        asynchronous();
        screenshot();
        protocol();
        shutdown();
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
