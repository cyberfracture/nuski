// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/core/fs.h>
#include <nuski/net/net.h>
#include <nuski/store/store.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <source_location>
#include <stdexcept>
#include <string_view>

#ifndef _WIN32
#include <arpa/inet.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace {
using namespace nuski;
using namespace nuski::store;
using namespace nuski::net;
using namespace std::chrono_literals;
using namespace std::string_literals;
using View = std::string_view;
namespace fs = std::filesystem;

void check(bool result, std::source_location line = std::source_location::current()) {
    if (!result) throw std::runtime_error("Check failed at line " + std::to_string(line.line()));
}

template<class Fn>
void rejects(Fn fn) {
    try {
        fn();
    } catch (const std::runtime_error&) {
        return;
    }
    throw std::runtime_error("Expected rejection");
}

struct Temp {
    fs::path dir = fs::temp_directory_path() / core::uuidV4();
    fs::path wal = dir / "data.wal";
    Temp() { check(fs::create_directory(dir)); }
    ~Temp() {
        std::error_code error;
        fs::remove_all(dir, error);
    }

    std::string bytes() const {
        std::ifstream input(wal, std::ios::binary);
        return {std::istreambuf_iterator<char>(input), {}};
    }
    void replace(View data) const {
        std::ofstream out(wal, std::ios::binary | std::ios::trunc);
        check(bool(out.write(data.data(), static_cast<std::streamsize>(data.size()))));
    }
};

void walCuts() {
    check(crc32c("123456789") == 0xe3069283);
    check(crc32c("456789", crc32c("123")) == 0xe3069283);
    Temp file;
    std::vector<std::pair<std::size_t, Entries>> commits{{0, {}}};
    {
        Store db(file.wal);
        rejects([&] { Store second(file.wal); });
        auto save = [&](const Transaction& tx) {
            db.commit(tx);
            commits.emplace_back(fs::file_size(file.wal), db.snapshot().prefix(""));
        };
        save(Transaction().put("a", "1").put("b", "2"));
        save(Transaction().put("a", "3").erase("b").putJson("c", 42));
        save(Transaction().put("b", "x\0y"s).erase("a").put("d", "4"));
    }
    auto data = file.bytes();
    std::size_t tx = 0;
    for (std::size_t cut = 0; cut <= data.size(); ++cut) {
        if (tx + 1 < commits.size() && cut == commits[tx + 1].first) ++tx;
        file.replace(View(data).substr(0, cut));
        Store db(file.wal);
        check(db.snapshot().prefix("") == commits[tx].second);
        check(fs::file_size(file.wal) == commits[tx].first);
    }
    for (std::size_t i = 0; i < commits[1].first; ++i) {
        auto bad = data;
        bad[i] ^= 0x40;
        file.replace(bad);
        rejects([&] { Store db(file.wal); });
        check(file.bytes() == bad);
    }
}

void checkpoint() {
    Temp file;
    core::JsonValue doc = core::JsonValue::Object{{"name", "Ada"}};
    auto before = [&] {
        Store db(file.wal);
        db.commit(Transaction().put("x", "old").putJson("a", doc));
        auto snapshot = db.snapshot();
        db.commit(Transaction().put("x", "new").erase("a").putJson("b", doc));
        auto size = fs::file_size(file.wal);
        db.checkpoint();
        check(fs::file_size(file.wal) < size);
        return snapshot;
    }();
    {
        Store db(file.wal);
        check(!db.snapshot().get("a"));
        check(db.snapshot().get("x") == "new");
        check(db.snapshot().getJson("b") == doc);
        db.commit(Transaction().put("z", "last"));
    }
    Store reopened(file.wal);
    check(reopened.snapshot().get("z") == "last");
    check(before.get("x") == "old");
    check(before.getJson("a") == doc);
    check(!before.get("b"));
}

void mixedPrefixes() {
    Temp file;
    Store db(file.wal);
    db.commit(Transaction().putJson("a", 1).put("a/blob", "x\0y"s).putJson("a/id", 2)
                  .put("a/raw", "true").putJson("a/z", false).putJson("ab/id", 3));
    const auto snap = db.snapshot();
    const auto rows = snap.prefix("a/");
    check(rows.size() == 4 && rows.front().value == "x\0y"s && rows.back().key == "a/z");
    const auto docs = snap.jsonPrefix("a/");
    check(docs.size() == 2 && docs.at("a/id") == 2 && docs.at("a/z") == false);
    check(snap.jsonPrefix("").size() == 4 && snap.jsonPrefix("a/x").empty());
    db.commit(Transaction().put("a/id", "2").erase("a/z"));
    check(db.snapshot().jsonPrefix("a/").empty());
    check(snap.jsonPrefix("a/") == docs);
}

void liveQueries() {
    Temp file;
    Store db(file.wal);
    HeadlessEventLoop loop;
    db.commit(Transaction().put("a/1", "one"));
    auto rows = db.watchPrefix("a/", loop);
    auto docs = db.watchJsonPrefix("a/", loop);
    check(rows->get().size() == 1);
    int calls = 0;
    auto both = makeComputed([&] { return rows->get().size() + docs->get().size(); }, *rows, *docs);
    auto connection = both.subscribe([&](std::size_t count) {
        check(count == 4);
        ++calls;
    });
    db.commit(Transaction().put("abc", "irrelevant"));
    check(!loop.runOnce());
    db.commit(Transaction().putJson("a/3", true).put("a/2", "two"));
    check(rows->get().size() == 1 && calls == 0);
    loop.run();
    check(calls == 1 && rows->get()[1].key == "a/2");
    check(docs->get().at("a/3") == core::JsonValue(true));
    check(rows->version() == 1 && docs->version() == 1);
}

void concurrentSnapshots() {
    Temp file;
    Store db(file.wal);
    HeadlessEventLoop loop;
    db.commit(Transaction().put("a", "0").put("b", "0"));
    auto before = db.snapshot();
    auto rows = db.watchPrefix("", loop);
    int seen = 0;
    auto connection = rows->subscribe([&](const Entries& values) {
        check(values.size() == 2);
        check(values[0].value == std::to_string(++seen));
        check(values[1].value == values[0].value);
    });
    constexpr int rounds = 32;
    auto writer = std::async(std::launch::async, [&] {
        for (int i = 1; i <= rounds; ++i) {
            auto value = std::to_string(i);
            db.commit(Transaction().put("a", value).put("b", value));
        }
    });
    do {
        auto snapshot = db.snapshot();
        auto value = snapshot.get("a");
        loop.runOnce();
        check(value && snapshot.get("b") == value);
    } while (writer.wait_for(0ms) != std::future_status::ready);
    writer.get();
    loop.run();
    check(seen == rounds && db.snapshot().get("a") == std::to_string(rounds));
    check(before.get("a") == "0" && before.get("b") == "0");
}

void droppedWatch() {
    Temp file;
    Store db(file.wal);
    HeadlessEventLoop loop;
    auto rows = db.watchPrefix("a/", loop);
    std::weak_ptr weak(rows);
    db.commit(Transaction().put("a/1", "queued"));
    rows.reset();
    check(weak.expired());
    loop.run();
    db.commit(Transaction().put("a/2", "ignored"));
    check(!loop.runOnce());
}

struct Wire {
    std::string input, output;
    std::size_t pos = 0;
    bool eof = false;
    bool blocked = true;
    std::size_t stride = 1;
    std::size_t writeLimit = std::string::npos;
    ReadinessMask readWait = ReadinessMask::Readable;
    ReadinessMask writeWait = ReadinessMask::Writable;
};

struct Script : Transport {
    Wire& wire;
    explicit Script(Wire& w) : wire(w) {}
    int fd() const noexcept override { return 41; }
    Io read(std::span<char> data) override {
        if (wire.pos == wire.input.size())
            return {0, wire.eof ? ReadinessMask::None : wire.readWait};
        auto n = std::min(data.size(), wire.stride);
        n = wire.input.copy(data.data(), n, wire.pos);
        wire.pos += n;
        return {static_cast<std::ptrdiff_t>(n)};
    }
    Io write(View bytes) override {
        if (wire.blocked || wire.output.size() >= wire.writeLimit) return {0, wire.writeWait};
        wire.output += bytes.front();
        return {1};
    }
};

struct Session {
    HeadlessEventLoop loop;
    Wire wire;
    Client client;
    std::string error;
    Response response;
    int completions = 0;
    std::vector<std::pair<Event, std::string>> events;

    explicit Session(Limits limits = {})
        : client(loop, std::make_unique<Script>(wire), "test", limits) {}

    void start(Request req = {}) {
        check(client.request(std::move(req), [&](Response r, std::string err) {
            response = std::move(r);
            error = std::move(err);
            ++completions;
        }, 10));
        loop.run();
        writable();
    }

    void writable() {
        if (!wire.blocked) return;
        wire.blocked = false;
        check(loop.triggerFdReady(41, false));
        loop.run();
    }

    void feed(View bytes) {
        wire.input += bytes;
        check(loop.triggerFdReady(41));
        loop.run();
    }

    void upgrade(std::string extra = {}, bool correct = true) {
        check(client.webSocket("/chat", [&](Event type, std::string payload) {
            events.emplace_back(type, std::move(payload));
        }));
        loop.run();
        writable();
        constexpr View field = "Sec-WebSocket-Key: ";
        auto pos = wire.output.find(field);
        check(pos != View::npos);
        auto key = wire.output.substr(pos + field.size(), 24);
        auto accept = correct ? net::detail::acceptKey(key) : "wrong";
        feed("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\n"
             "Connection: keep-alive, Upgrade\r\nSec-WebSocket-Accept: " + accept + "\r\n\r\n" + extra);
    }
};

void httpResponses() {
    Session s;
    s.start({"POST", "/x", {{"X-Test", "ok"}}, "abc"});
    check(s.wire.output == "POST /x HTTP/1.1\r\nHost: test\r\nX-Test: ok\r\nContent-Length: 3\r\n\r\nabc");
    s.feed("HTTP/1.1 100 Continue\r\n\r\nHTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nhello");
    check(s.completions == 1 && s.error.empty() && s.response.body == "hello");
    check(s.response.keepAlive);
    s.start();
    s.feed("HTTP/1.1 200\r\nTransfer-Encoding: Chunked\r\n\r\n"
           "3 \t;x=y\r\nabc\r\n2\r\nde\r\n0\r\nX-Sum: value\r\n\r\n");
    check(s.completions == 2 && s.response.body == "abcde");
    check(s.response.trailers == Headers{{"x-sum", "value"}});
    s.start({"HEAD", "/", {}, {}});
    s.feed("HTTP/1.1 200 OK\r\nContent-Length: 42\r\n\r\n");
    check(s.completions == 3 && s.response.body.empty());
    s.start();
    s.wire.eof = true;
    s.feed("HTTP/1.1 200 OK\r\nConnection: close\r\n\r\nend");
    check(s.completions == 4 && !s.response.keepAlive && s.response.body == "end");
}

void http10Responses() {
    Session s;
    s.start();
    s.feed("HTTP/1.0 200 OK\r\nConnection: keep-alive\r\nContent-Length: 2\r\n\r\nok");
    check(s.response.keepAlive && s.response.body == "ok");
    s.start();
    s.feed("HTTP/1.0 204\r\n\r\n");
    check(s.response.status == 204 && !s.response.keepAlive);
}

void earlyHttpResponse() {
    Session s;
    s.wire.writeLimit = 80;
    s.start({"POST", "/", {}, std::string(512, 'x')});
    check(s.wire.output.find("\r\n\r\n") != std::string::npos);
    s.feed("HTTP/1.1 413\r\nContent-Length: 0\r\n\r\n");
    check(s.error.empty() && s.response.status == 413 && !s.response.keepAlive);
    check(s.completions == 1 && !s.loop.activeFdWatchCount());
}

void malformedHttp() {
    std::vector<std::string> cases{
        "Transfer-Encoding: chunked\r\nContent-Length: 3\r\n\r\n",
        "Content-Length: 1\r\nContent-Length: 2\r\n\r\n",
        "Content-Length: -1\r\n\r\n", "Content-Length: 10\r\n\r\nx",
        "Transfer-Encoding: gzip\r\n\r\n", "Transfer-Encoding: chunked\r\n\r\ng\r\n",
        "Transfer-Encoding: chunked\r\n\r\n0\r\nContent-Length: 1\r\n\r\n",
        "Content-Length : 0\r\n\r\n", "X: " + std::string(65536, 'x') + "\r\n\r\n"
    };
    for (const auto& fields : cases) {
        Session s;
        s.start();
        s.wire.eof = true;
        s.feed("HTTP/1.1 200 OK\r\n" + fields);
        check(s.completions == 1 && !s.error.empty());
    }
    Session s;
    check(!s.client.request({"GET", "/\r\nBad", {}, {}}, [](Response, std::string) {}));
    Session small({2, 16, 128});
    small.start();
    small.feed("HTTP/1.1 200 OK\r\nContent-Length: 3\r\n\r\n");
    check(!small.error.empty());
}

void deadlines() {
    Session timeout;
    timeout.start();
    timeout.loop.advance(10ms);
    timeout.loop.run();
    check(timeout.error == "Timeout" && timeout.loop.activeFdWatchCount() == 0);
    Session cancel;
    cancel.start();
    cancel.client.cancel();
    cancel.loop.advance(20ms);
    cancel.loop.run();
    check(cancel.error == "Cancelled" && cancel.completions == 1);
    check(!cancel.loop.activeFdWatchCount() && !cancel.loop.activeTimerCount());
}

void masked(View frame, unsigned opcode, View payload) {
    check(frame.size() == payload.size() + 6);
    check(static_cast<unsigned char>(frame[0]) == (128 | opcode));
    check(static_cast<unsigned char>(frame[1]) == (128 | payload.size()));
    for (std::size_t i = 0; i < payload.size(); ++i)
        check((frame[i + 6] ^ frame[2 + i % 4]) == static_cast<int>(payload[i]));
}

void webSocket() {
    check(net::detail::acceptKey("dGhlIHNhbXBsZSBub25jZQ==") == "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=");
    Session s;
    s.upgrade();
    check(s.events.size() == 1 && s.events[0].first == Event::Open);
    s.wire.output.clear();
    check(s.client.sendText("hello"));
    s.loop.run();
    masked(s.wire.output, 1, "hello");
    s.wire.output.clear();
    s.feed("\x01\x02Hi\x00\x01\xe2\x89\x01!\x80\x02\x82\xac"s);
    check(s.events.size() == 3 && s.events[1].first == Event::Ping);
    check(s.events[2].first == Event::Text && s.events[2].second == "Hi\xe2\x82\xac");
    masked(s.wire.output, 10, "!");
    s.feed("\x02\x01\xff\x8a\x00\x80\x01\x00"s);
    check(s.events[3].first == Event::Pong && s.events[4].first == Event::Binary);
    check(s.events[4].second == "\xff\0"s);
    s.wire.output.clear();
    s.feed("\x88\x02\x03\xe8");
    check(s.events.back().first == Event::Close);
    masked(s.wire.output, 8, "\x03\xe8");
    check(!s.loop.activeFdWatchCount());
}

void duplexWebSocket() {
    Session s;
    s.upgrade();
    s.wire.output.clear();
    s.wire.blocked = true;
    check(s.client.sendText("out"));
    s.loop.run();
    s.feed("\x81\x02in");
    check(s.events.size() == 2 && s.events.back().first == Event::Text);
    check(s.events.back().second == "in" && s.wire.output.empty());
    s.writable();
    masked(s.wire.output, 1, "out");
}

void crossDirectionWaits() {
    Session s;
    s.upgrade();
    s.wire.blocked = true;
    s.wire.writeWait = ReadinessMask::Readable;
    check(s.client.sendText("out"));
    s.loop.run();
    check(!s.loop.triggerFdReady(41, false));
    s.wire.readWait = ReadinessMask::Writable;
    check(s.loop.triggerFdReady(41));
    s.loop.run();
    auto watches = s.loop.readinessWatches();
    check(watches.size() == 1);
    check(watches.front().interest == (ReadinessMask::Readable | ReadinessMask::Writable));
    s.writable();
    check(!s.loop.triggerFdReady(41));
    check(s.loop.triggerFdReady(41, false));
}

void invalidWebSocket() {
    Session wrong;
    wrong.upgrade({}, false);
    check(wrong.events.back().first == Event::Error);
    std::vector<std::string> invalid{
        "\x81\x02\xc0\x80", "\x81\x03\xed\xa0\x80", "\x81\x01\xe2",
        "\x81\x04\xf4\x90\x80\x80", "\x82\x05", "\x82\x7e\x01\x00"s,
        "\x80\x00"s, "\x89\x80", "\x09\x00"s, "\x88\x01!", "\x88\x02\x03\xed",
        "\x02\x03xyz\x80\x02"
    };
    for (auto& frame : invalid) {
        Session s({64, 4, 512});
        s.wire.stride = 8192;
        s.upgrade(frame);
        check(s.events.size() == 2 && s.events.back().first == Event::Error);
    }
    Session blocked({64, 512, 256});
    blocked.upgrade();
    check(blocked.client.sendBinary(std::string(200, 'x')));
    check(!blocked.client.sendBinary(std::string(64, 'x')));
    check(!blocked.client.sendText("\xc1\x80"));
    check(!blocked.client.ping(std::string(126, 'x')));
    check(blocked.client.close());
    blocked.loop.run();
    blocked.feed("\x88\x00"s);
    check(blocked.events.back().first == Event::Close);
}

#ifndef _WIN32
struct Server {
    EventLoop& loop;
    int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    int peer = -1;
    EventLoop::FdWatchId watch = 0;
    std::string input;

    explicit Server(EventLoop& l) : loop(l) {}
    ~Server() {
        if (watch) loop.removeFdWatch(watch);
        if (peer >= 0) ::close(peer);
        if (fd >= 0) ::close(fd);
    }
    std::uint16_t start() {
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        socklen_t size = sizeof(address);
        auto addr = reinterpret_cast<sockaddr*>(&address);
        check(fd >= 0 && ::bind(fd, addr, size) == 0);
        check(::getsockname(fd, addr, &size) == 0);
        check(::listen(fd, 1) == 0);
        check(fcntl(fd, F_SETFL, O_NONBLOCK) == 0);
        watch = loop.addFdWatch(fd, true, [&] {
            peer = ::accept(fd, nullptr, nullptr);
            check(peer >= 0 && fcntl(peer, F_SETFL, O_NONBLOCK) == 0);
            loop.removeFdWatch(watch);
            watch = loop.addFdWatch(peer, true, [&] { reply(); });
        });
        return ntohs(address.sin_port);
    }
    void reply() {
        char bytes[1024];
        auto n = ::recv(peer, bytes, sizeof(bytes), 0);
        check(n > 0);
        input.append(bytes, static_cast<std::size_t>(n));
        if (input.find("\r\n\r\n") == std::string::npos) return;
        constexpr View reply = "HTTP/1.1 200 OK\r\nContent-Length: 4\r\n\r\npong";
        check(::send(peer, reply.data(), reply.size(), 0) == static_cast<ssize_t>(reply.size()));
        loop.removeFdWatch(std::exchange(watch, 0));
    }
};

void loopback() {
    EventLoop loop;
    ThreadPool dns(1);
    Server server(loop);
    Client client(loop, dns, "127.0.0.1", server.start());
    bool finished = false;
    check(client.request({}, [&](Response r, std::string err) {
        check(err.empty() && r.status == 200 && r.body == "pong");
        finished = true;
    }, 3000));
    while (!finished) loop.runOnce(100);
    check(server.input.starts_with("GET / HTTP/1.1\r\nHost: 127.0.0.1:"));
}
#endif
} // namespace

int main() {
    try {
        walCuts();
        checkpoint();
        mixedPrefixes();
        liveQueries();
        concurrentSnapshots();
        droppedWatch();
        httpResponses();
        http10Responses();
        earlyHttpResponse();
        malformedHttp();
        deadlines();
        webSocket();
        duplexWebSocket();
        crossDirectionWaits();
        invalidWebSocket();
#ifndef _WIN32
        loopback();
#endif
        std::cout << "Store and network tests passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
