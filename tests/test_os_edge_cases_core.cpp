// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/core/event_loop.h>
#include <nuski/core/file_watcher.h>
#include <nuski/core/fs.h>
#include <nuski/core/ipc.h>
#include <nuski/core/process.h>
#include <nuski/core/reactive.h>
#include <nuski/core/thread_pool.h>
#include <nuski/core/url.h>
#include <nuski/net/net.h>
#include <nuski/store/store.h>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <memory>
#include <source_location>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#ifndef _WIN32
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#endif

namespace {

using namespace nuski;
using namespace nuski::store;
using namespace nuski::net;
using namespace std::chrono_literals;
using View = std::string_view;
namespace fs = std::filesystem;

void check(bool condition, std::source_location where = std::source_location::current()) {
    if (!condition) {
        throw std::runtime_error("Check failed at line " + std::to_string(where.line()));
    }
}

struct TempDir {
    fs::path dir = fs::temp_directory_path() / ("nuski-os-" + core::uuidV4().substr(0, 16));

    TempDir() { check(fs::create_directory(dir)); }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;

    ~TempDir() {
        std::error_code ignored;
        fs::remove_all(dir, ignored);
    }
};

std::string readFileBytes(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    check(bool(in));
    return {std::istreambuf_iterator<char>(in), {}};
}

void writeFileBytes(const fs::path& path, View data) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    check(bool(out.write(data.data(), static_cast<std::streamsize>(data.size()))));
}

void appendFileBytes(const fs::path& path, View data) {
    std::ofstream out(path, std::ios::binary | std::ios::app);
    check(bool(out.write(data.data(), static_cast<std::streamsize>(data.size()))));
}

void appendLe(std::string& out, std::uint64_t value, unsigned bytes) {
    for (unsigned i = 0; i < bytes; ++i) {
        out.push_back(static_cast<char>(value & 0xFFu));
        value >>= 8;
    }
}

// --- C1a: Store WAL torn-tail & zero-fill crash recovery ---

std::uintmax_t createCommittedStore(const fs::path& wal) {
    {
        Store db(wal);
        db.commit(Transaction().put("k1", "v1"));
    }
    return fs::file_size(wal);
}

void verifyStoreRecoveryAndFollowup(const fs::path& wal, std::uintmax_t committedSize) {
    {
        Store db(wal);
        check(db.snapshot().get("k1") == "v1");
        check(fs::file_size(wal) == committedSize);
        db.commit(Transaction().put("k2", "v2"));
    }
    Store reopened(wal);
    check(reopened.snapshot().get("k1") == "v1");
    check(reopened.snapshot().get("k2") == "v2");
}

std::string makeTornCrcFrame() {
    std::string frame;
    frame.reserve(48);
    constexpr std::uint32_t size = 16;
    appendLe(frame, size, 4);
    appendLe(frame, 1, 2);           // Put
    appendLe(frame, 1, 2);           // version 1
    appendLe(frame, 1, 8);           // generation 1
    appendLe(frame, 2, 8);           // tx id 2
    appendLe(frame, 0, 4);           // sequence 0
    appendLe(frame, 0xDEADBEEFu, 4); // corrupt CRC
    appendLe(frame, ~size, 4);       // matching ~length
    frame.append(12, '\x33');
    return frame;
}

void storeWalZeroFillTail() {
    TempDir tmp;
    const auto wal = tmp.dir / "zero.wal";
    const auto committed = createCommittedStore(wal);
    appendFileBytes(wal, std::string(64, '\0'));
    verifyStoreRecoveryAndFollowup(wal, committed);
}

void storeWalTornTailBadSize() {
    TempDir tmp;
    const auto wal = tmp.dir / "torn_size.wal";
    const auto committed = createCommittedStore(wal);
    appendFileBytes(wal, std::string(48, '\x5A'));
    verifyStoreRecoveryAndFollowup(wal, committed);
}

void storeWalTornTailBadCrc() {
    TempDir tmp;
    const auto wal = tmp.dir / "torn_crc.wal";
    const auto committed = createCommittedStore(wal);
    appendFileBytes(wal, makeTornCrcFrame());
    verifyStoreRecoveryAndFollowup(wal, committed);
}

#ifndef _WIN32

class ScopedFd {
public:
    explicit ScopedFd(int fd = -1) : fd_(fd) {}
    ~ScopedFd() { close(); }
    ScopedFd(const ScopedFd&) = delete;
    ScopedFd& operator=(const ScopedFd&) = delete;

    void close() noexcept {
        if (fd_ >= 0) {
            ::close(fd_);
            fd_ = -1;
        }
    }

    [[nodiscard]] int get() const noexcept { return fd_; }

private:
    int fd_;
};

// --- C2: AtomicFile preserves existing POSIX file mode ---

void verifyAtomicFilePreservesMode(const fs::path& file, mode_t expectedMode, View updated) {
    writeFileBytes(file, "initial");
    check(::chmod(file.c_str(), expectedMode) == 0);
    struct stat before{};
    check(::stat(file.c_str(), &before) == 0);
    check((before.st_mode & 0777) == expectedMode);

    std::string error;
    check(core::AtomicFile::write(file, updated, &error));
    struct stat after{};
    check(::stat(file.c_str(), &after) == 0);
    check((after.st_mode & 0777) == expectedMode);
    check(readFileBytes(file) == updated);
}

void atomicFilePreservesPosixMode() {
    TempDir tmp;
    verifyAtomicFilePreservesMode(tmp.dir / "config.txt", 0644, "updated-config");
    verifyAtomicFilePreservesMode(tmp.dir / "script.sh", 0755, "#!/bin/sh\necho ok\n");
}

// --- C3: FileWatcher detects in-place live writes without close ---

void fileWatcherDetectsLiveWriteWithoutClose() {
    TempDir tmp;
    const auto file = tmp.dir / "live.log";
    ScopedFd fd(::open(file.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600));
    check(fd.get() >= 0);

    core::FileWatcher watcher;
    std::string error;
    check(watcher.watch(file, &error));
    (void)watcher.poll();

    constexpr View payload = "live-update\n";
    const auto written = ::write(fd.get(), payload.data(), payload.size());
    check(written == static_cast<ssize_t>(payload.size()));
    check(::fsync(fd.get()) == 0);

    const bool detected = watcher.poll();
    check(fd.get() >= 0);
    check(detected);
}

// --- C4: Process::exec timeout with grandchild holding stdio ---

void processExecTimeoutWithGrandchildStdio() {
    core::ProcessSpec spec;
    spec.executable = "/bin/sh";
    spec.arguments = {"-c", "(sleep 2) & exit 0"};
    spec.timeoutMs = 150;

    std::string error;
    const auto start = std::chrono::steady_clock::now();
    const auto output = core::Process::exec(spec, &error);
    const auto elapsedMs =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start)
            .count();

    check(output.has_value());
    check(elapsedMs < 1000);
}

// --- C5a: LocalServer stale socket recovery & live server safety ---

void createPrivateSocketDir(const fs::path& dir) {
    check(fs::create_directory(dir));
    check(::chmod(dir.c_str(), 0700) == 0);
}

void createStaleUnixSocket(const fs::path& sockPath) {
    ScopedFd fd(::socket(AF_UNIX, SOCK_STREAM, 0));
    check(fd.get() >= 0);
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    const auto& native = sockPath.native();
    check(native.size() < sizeof(addr.sun_path));
    std::memcpy(addr.sun_path, native.c_str(), native.size() + 1);
#ifdef __APPLE__
    addr.sun_len = sizeof(addr);
#endif
    check(::bind(fd.get(), reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) == 0);
}

void verifyServerAcceptsClient(core::LocalServer& server, const fs::path& sockPath) {
    core::LocalSocket client;
    std::string error;
    check(client.connect(sockPath, core::Framing::Newline, 500, &error));
    auto peer = server.accept(500, &error);
    check(peer.has_value());
    check(client.send("ping", 500, &error));
    check(peer->receive(500, &error) == "ping");
}

void localServerRecoversStaleSocket() {
    TempDir tmp;
    const auto sockDir = tmp.dir / "ipc";
    createPrivateSocketDir(sockDir);
    const auto sockPath = sockDir / "s.sock";
    createStaleUnixSocket(sockPath);
    check(fs::exists(sockPath));

    core::LocalServer server;
    std::string error;
    check(server.listen(sockPath, core::Framing::Newline, &error));
    check(server.isListening());
    verifyServerAcceptsClient(server, sockPath);
}

void localServerRejectsLiveSocket() {
    TempDir tmp;
    const auto sockDir = tmp.dir / "ipc";
    createPrivateSocketDir(sockDir);
    const auto sockPath = sockDir / "live.sock";

    core::LocalServer first;
    std::string error;
    check(first.listen(sockPath, core::Framing::Newline, &error));

    core::LocalServer second;
    std::string conflictError;
    check(!second.listen(sockPath, core::Framing::Newline, &conflictError));
    check(!second.isListening());
    verifyServerAcceptsClient(first, sockPath);
}

// --- C5b: EventLoop::runOnce retries poll() after EINTR ---

volatile std::sig_atomic_t gSigUsr1Received = 0;

extern "C" void nuskiTestOsEdgeSigUsr1(int) noexcept {
    gSigUsr1Received = 1;
}

class SigActionGuard {
public:
    SigActionGuard(int sig, void (*handler)(int)) : sig_(sig) {
        struct sigaction next{};
        next.sa_handler = handler;
        sigemptyset(&next.sa_mask);
        next.sa_flags = 0;
        check(::sigaction(sig_, &next, &previous_) == 0);
    }
    SigActionGuard(const SigActionGuard&) = delete;
    SigActionGuard& operator=(const SigActionGuard&) = delete;
    ~SigActionGuard() { ::sigaction(sig_, &previous_, nullptr); }

private:
    int sig_;
    struct sigaction previous_{};
};

class ThreadJoiner {
public:
    template<class Fn>
    explicit ThreadJoiner(Fn&& fn) : thread_(std::forward<Fn>(fn)) {}
    ThreadJoiner(const ThreadJoiner&) = delete;
    ThreadJoiner& operator=(const ThreadJoiner&) = delete;
    ~ThreadJoiner() { join(); }

    void join() noexcept {
        if (thread_.joinable()) {
            thread_.join();
        }
    }

private:
    std::thread thread_;
};

void eventLoopRunOnceRetriesAfterEintr() {
    gSigUsr1Received = 0;
    SigActionGuard sigGuard(SIGUSR1, nuskiTestOsEdgeSigUsr1);
    EventLoop loop;
    bool fired = false;
    loop.addTimer(100, false, [&] { fired = true; });

    const pthread_t mainThread = ::pthread_self();
    ThreadJoiner signaler([mainThread] {
        std::this_thread::sleep_for(30ms);
        ::pthread_kill(mainThread, SIGUSR1);
    });

    const bool ran = loop.runOnce(250);
    signaler.join();

    check(gSigUsr1Received != 0);
    check(ran);
    check(fired);
}

// --- C6a (part 1): Url::parse IPv6 literal interop with net::Client ---

std::uint16_t parsePort(View text) {
    std::uint16_t port = 0;
    const auto* end = text.data() + text.size();
    const auto result = std::from_chars(text.data(), end, port);
    check(result.ec == std::errc{} && result.ptr == end);
    return port;
}

struct Ipv6LoopbackServer {
    EventLoop& loop;
    int fd = ::socket(AF_INET6, SOCK_STREAM, 0);
    int peer = -1;
    EventLoop::FdWatchId watch = 0;
    std::string input;

    explicit Ipv6LoopbackServer(EventLoop& eventLoop) : loop(eventLoop) {}
    ~Ipv6LoopbackServer() {
        if (watch) loop.removeFdWatch(watch);
        if (peer >= 0) ::close(peer);
        if (fd >= 0) ::close(fd);
    }

    std::uint16_t start() {
        sockaddr_in6 address{};
        address.sin6_family = AF_INET6;
        address.sin6_addr = in6addr_loopback;
        socklen_t size = sizeof(address);
        auto* addr = reinterpret_cast<sockaddr*>(&address);
        check(fd >= 0);
        check(::bind(fd, addr, size) == 0);
        check(::getsockname(fd, addr, &size) == 0);
        check(::listen(fd, 1) == 0);
        check(::fcntl(fd, F_SETFL, O_NONBLOCK) == 0);
        watch = loop.addFdWatch(fd, true, [this] { acceptPeer(); });
        return ntohs(address.sin6_port);
    }

    void acceptPeer() {
        peer = ::accept(fd, nullptr, nullptr);
        check(peer >= 0);
        check(::fcntl(peer, F_SETFL, O_NONBLOCK) == 0);
        loop.removeFdWatch(watch);
        watch = loop.addFdWatch(peer, true, [this] { reply(); });
    }

    void reply() {
        char bytes[1024];
        const auto n = ::recv(peer, bytes, sizeof(bytes), 0);
        check(n > 0);
        input.append(bytes, static_cast<std::size_t>(n));
        if (input.find("\r\n\r\n") == std::string::npos) return;
        constexpr View response = "HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok";
        const auto sent = ::send(peer, response.data(), response.size(), 0);
        check(sent == static_cast<ssize_t>(response.size()));
        loop.removeFdWatch(std::exchange(watch, 0));
    }
};

void urlIpv6ClientInterop() {
    EventLoop loop;
    ThreadPool dns(1);
    Ipv6LoopbackServer server(loop);
    const auto port = server.start();
    const auto portText = std::to_string(port);

    const auto url = core::Url::parse("http://[::1]:" + portText + "/hello");
    check(url.has_value());
    check(url->host == "[::1]");
    check(url->port.has_value());
    check(url->path == "/hello");

    Client client(loop, dns, url->host, parsePort(*url->port));
    bool finished = false;
    Response response;
    std::string clientError;
    check(client.request({"GET", url->path, {}, {}}, [&](Response r, std::string err) {
        response = std::move(r);
        clientError = std::move(err);
        finished = true;
    }, 3000));
    for (int step = 0; !finished && step < 60; ++step) {
        loop.runOnce(50);
    }

    check(finished);
    check(clientError.empty());
    check(response.status == 200);
    check(response.body == "ok");
    check(server.input.find("GET /hello HTTP/1.1\r\n") == 0);
    check(server.input.find("Host: [::1]:" + portText + "\r\n") != std::string::npos);
    check(server.input.find("[[::1]]") == std::string::npos);
}

#endif // !_WIN32

// --- C6a (parts 2-4): HTTP 204 Content-Length: 0, chunk-extension DoS, WS close in-flight ---

struct MockWire {
    std::string input;
    std::string output;
    std::size_t pos = 0;
    bool eof = false;
    bool blocked = true;
    std::size_t stride = 8192;
};

struct MockTransport final : Transport {
    MockWire& wire;
    explicit MockTransport(MockWire& w) : wire(w) {}
    int fd() const noexcept override { return 41; }

    Io read(std::span<char> destination) override {
        if (wire.pos == wire.input.size()) {
            return {0, wire.eof ? ReadinessMask::None : ReadinessMask::Readable};
        }
        const auto count = std::min(destination.size(), wire.stride);
        const auto copied = wire.input.copy(destination.data(), count, wire.pos);
        wire.pos += copied;
        return {static_cast<std::ptrdiff_t>(copied)};
    }

    Io write(View bytes) override {
        if (wire.blocked) {
            return {0, ReadinessMask::Writable};
        }
        const auto count = std::min(bytes.size(), wire.stride);
        wire.output.append(bytes.data(), count);
        return {static_cast<std::ptrdiff_t>(count)};
    }
};

struct MockSession {
    HeadlessEventLoop loop;
    MockWire wire;
    Client client;
    Response response;
    std::string error;
    int completions = 0;
    std::vector<std::pair<Event, std::string>> events;

    explicit MockSession(std::string authority = "test", Limits limits = {})
        : client(loop, std::make_unique<MockTransport>(wire), std::move(authority), limits) {}

    void writable() {
        if (!wire.blocked) return;
        wire.blocked = false;
        check(loop.triggerFdReady(41, false));
        loop.run();
    }

    void start(Request req = {}) {
        check(client.request(std::move(req), [&](Response r, std::string err) {
            response = std::move(r);
            error = std::move(err);
            ++completions;
        }, 1000));
        loop.run();
        writable();
    }

    void feed(View bytes) {
        wire.input += bytes;
        check(loop.triggerFdReady(41));
        loop.run();
    }

    void upgrade() {
        check(client.webSocket("/ws", [&](Event type, std::string payload) {
            events.emplace_back(type, std::move(payload));
        }));
        loop.run();
        writable();
        constexpr View keyField = "Sec-WebSocket-Key: ";
        const auto pos = wire.output.find(keyField);
        check(pos != std::string::npos);
        const auto key = wire.output.substr(pos + keyField.size(), 24);
        const auto accept = net::detail::acceptKey(key);
        feed("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\n"
             "Connection: Upgrade\r\nSec-WebSocket-Accept: " +
             accept + "\r\n\r\n");
    }
};

void http204WithZeroContentLength() {
    MockSession session;
    session.start({"GET", "/empty", {}, {}});
    session.feed("HTTP/1.1 204 No Content\r\nContent-Length: 0\r\n\r\n");
    check(session.completions == 1);
    check(session.error.empty());
    check(session.response.status == 204);
    check(session.response.body.empty());
}

void httpChunkExtensionDosCap() {
    {
        MockSession singleLine;
        singleLine.start();
        const std::string body =
            "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n1;" +
            std::string(100 * 1024, 'a') + "\r\nx\r\n0\r\n\r\n";
        singleLine.feed(body);
        check(singleLine.completions == 1);
        check(!singleLine.error.empty());
    }
    {
        MockSession multiChunk;
        multiChunk.start();
        std::string body = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n";
        const std::string extChunk = "1;" + std::string(32 * 1024, 'a') + "\r\nx\r\n";
        for (int i = 0; i < 6; ++i) {
            body += extChunk;
        }
        body += "0\r\n\r\n";
        multiChunk.feed(body);
        check(multiChunk.completions == 1);
        check(!multiChunk.error.empty());
    }
}

void webSocketInFlightMessageDuringClientClose() {
    MockSession session;
    session.upgrade();
    check(session.events.size() == 1);
    check(session.events[0].first == Event::Open);

    check(session.client.close(1000, "bye"));
    session.loop.run();

    // Server sends a valid Text frame that was in flight before its Close frame.
    session.feed("\x81\x09" "in-flight");
    session.feed("\x88\x02\x03\xe8");

    check(session.events.size() == 3);
    check(session.events[1].first == Event::Text);
    check(session.events[1].second == "in-flight");
    check(session.events[2].first == Event::Close);
}

// --- C6b: Computed dirty subscribe, Reactive flush cycle guard, ThreadPool self-join ---

void computedSubscribeDirtyNotifiesOnRevert() {
    Observable<int> x(1);
    auto computed = makeComputed([&] { return x.get() * 10; }, x);
    check(computed.get() == 10);

    // Mutate while computed has no subscribers: cached value stays 10, logical value is 20.
    x.set(2);

    std::vector<int> seen;
    const auto conn = computed.subscribe([&](int value) { seen.push_back(value); });
    check(seen.empty());

    // Reverting x back to 1 changes logical value from 20 -> 10 and must notify.
    x.set(1);
    check(seen.size() == 1);
    check(seen[0] == 10);
}

void reactiveFlushLoopCycleGuard() {
    Observable<int> obsA(0);
    Observable<int> obsB(0);
    int hops = 0;
    constexpr int kRunawayLimit = 100000;

    const auto connA = obsA.subscribe([&](int value) {
        if (++hops < kRunawayLimit) {
            obsB.set(value + 1);
        }
    });
    const auto connB = obsB.subscribe([&](int value) {
        if (++hops < kRunawayLimit) {
            obsA.set(value + 1);
        }
    });

    bool threwLogicError = false;
    try {
        obsA.set(1);
    } catch (const std::logic_error&) {
        threwLogicError = true;
    }
    check(threwLogicError);

    // Scheduler remains usable after breaking the flush cycle.
    Observable<int> after(0);
    int seenAfter = 0;
    const auto connAfter = after.subscribe([&](int value) { seenAfter = value; });
    after.set(42);
    check(seenAfter == 42);
}

void threadPoolSelfJoinSafety() {
    auto pool = std::make_shared<ThreadPool>(1);
    auto mainReleased = std::make_shared<std::promise<void>>();
    auto waitMain = mainReleased->get_future().share();
    auto workerDone = std::make_shared<std::promise<void>>();
    auto doneFuture = workerDone->get_future();

    (void)pool->submit([pool, waitMain, workerDone]() mutable {
        waitMain.wait();
        pool.reset();
        workerDone->set_value();
    });

    pool.reset();
    std::this_thread::sleep_for(10ms);
    mainReleased->set_value();

    check(doneFuture.wait_for(3s) == std::future_status::ready);
    doneFuture.get();
    std::this_thread::sleep_for(20ms);
}

void runTest(const char* name, void (*fn)(), int& failures) {
    try {
        fn();
        std::cout << "[PASS] " << name << '\n';
    } catch (const std::exception& error) {
        ++failures;
        std::cerr << "[FAIL] " << name << ": " << error.what() << '\n';
    }
}

} // namespace

int main() {
    int failures = 0;
    runTest("storeWalZeroFillTail", storeWalZeroFillTail, failures);
    runTest("storeWalTornTailBadSize", storeWalTornTailBadSize, failures);
    runTest("storeWalTornTailBadCrc", storeWalTornTailBadCrc, failures);
#ifndef _WIN32
    runTest("atomicFilePreservesPosixMode", atomicFilePreservesPosixMode, failures);
    runTest("fileWatcherDetectsLiveWriteWithoutClose", fileWatcherDetectsLiveWriteWithoutClose, failures);
    runTest("processExecTimeoutWithGrandchildStdio", processExecTimeoutWithGrandchildStdio, failures);
    runTest("localServerRecoversStaleSocket", localServerRecoversStaleSocket, failures);
    runTest("localServerRejectsLiveSocket", localServerRejectsLiveSocket, failures);
    runTest("eventLoopRunOnceRetriesAfterEintr", eventLoopRunOnceRetriesAfterEintr, failures);
    runTest("urlIpv6ClientInterop", urlIpv6ClientInterop, failures);
#endif
    runTest("http204WithZeroContentLength", http204WithZeroContentLength, failures);
    runTest("httpChunkExtensionDosCap", httpChunkExtensionDosCap, failures);
    runTest("webSocketInFlightMessageDuringClientClose", webSocketInFlightMessageDuringClientClose, failures);
    runTest("computedSubscribeDirtyNotifiesOnRevert", computedSubscribeDirtyNotifiesOnRevert, failures);
    runTest("reactiveFlushLoopCycleGuard", reactiveFlushLoopCycleGuard, failures);
    runTest("threadPoolSelfJoinSafety", threadPoolSelfJoinSafety, failures);

    if (failures != 0) {
        std::cerr << failures << " core OS edge-case test(s) failed\n";
        return 1;
    }
    std::cout << "All core OS edge-case tests passed\n";
    return 0;
}
