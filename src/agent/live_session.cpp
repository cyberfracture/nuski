// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/agent/live_session.h>

#include <nuski/agent/agent_bridge.h>
#include <nuski/core/event_loop.h>
#include <nuski/core/fs.h>
#include <nuski/core/ipc.h>
#include <nuski/gfx/image.h>
#include <nuski/window/window.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <iterator>
#include <mutex>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

namespace nuski::agent {
namespace detail::bridge {
Object waitSelector(const Object& params);
void filterWaitNodes(Array& nodes, View stateName);
}

namespace {
namespace fs = std::filesystem;
using Json = core::JsonValue;
using Object = Json::Object;
using Array = Json::Array;
using Integer = std::int64_t;
using View = std::string_view;
using Time = std::chrono::steady_clock;
using Ms = std::chrono::milliseconds;
using detail::bridge::field;
using detail::bridge::Failure;
using detail::bridge::invalid;
using detail::bridge::stringParam;
constexpr Failure badRequest{-32600, "Invalid Request"};
constexpr Failure timeout{-32008, "TIMEOUT"};
constexpr Failure screenshotFailed{-32007, "SCREENSHOT_FAILED"};
constexpr Failure internalError{-32603, "Internal error"};

Json error(const Json& id, Failure failure) {
    return Object{{"jsonrpc", "2.0"}, {"id", id},
                  {"error", Object{{"code", failure.code}, {"message", failure.message}}}};
}

Json request(const Json& id, View method, Object params = {}) {
    return Object{{"jsonrpc", "2.0"}, {"id", id}, {"method", method}, {"params", std::move(params)}};
}

bool readOnly(View method) {
    static constexpr View allowed[]{"session.hello", "tree.snapshot", "tree.diff", "tree.query",
                                    "node.inspect", "audit.passive", "perf.counters"};
    return std::ranges::find(allowed, method) != std::end(allowed);
}

bool mutatesUi(View method) {
    static constexpr View methods[]{"view.configure", "agent.act", "node.invoke", "input.click",
                                    "input.drag", "input.hover", "input.type", "input.key", "input.scroll"};
    return std::ranges::find(methods, method) != std::end(methods);
}

bool liveMethod(View method) {
    static constexpr View writerOnly[]{"frame.settle", "frame.screenshot", "wait.for", "a11y.pollUpdates"};
    return readOnly(method) || mutatesUi(method) || std::ranges::find(writerOnly, method) != std::end(writerOnly);
}

bool responseHasError(const Json& response) {
    auto envelope = response.getIf<Object>();
    return !envelope || envelope->contains("error");
}

bool headlessOnly(View method) {
    return method == "clock.advance" || method == "audit.run" || method == "audit.sweep";
}

void checkSupported(View method, const Object& params) {
    const bool resize = params.contains("width") || params.contains("height") || params.contains("scale");
    if (headlessOnly(method) || (method == "view.configure" && resize))
        throw Failure{-32009, "LIVE_UNSUPPORTED"};
}

void filterCapabilities(Json& response, bool writer) {
    auto envelope = response.getIf<Object>();
    if (!envelope || !envelope->contains("result")) return;
    auto& result = *envelope->at("result").getIf<Object>();
    auto& capabilities = *result.at("capabilities").getIf<Array>();
    std::erase_if(capabilities, [writer](const Json& item) {
        auto method = item.getIf<std::string>();
        return !method || !(writer ? liveMethod(*method) : readOnly(*method));
    });
}

bool validEnvelope(const Object& obj) {
    auto type = field(obj, "id").type();
    if (field(obj, "jsonrpc") != Json("2.0") || !field(obj, "method").getIf<std::string>()) return false;
    return type == Json::Type::Null || type == Json::Type::Int64 ||
           type == Json::Type::Double || type == Json::Type::String;
}

bool safeComponent(const fs::path& part) {
    if (part == ".." || part == ".") return false;
#ifdef _WIN32
    const auto& native = part.native();
    if (native.find(L':') != std::wstring::npos || native.ends_with(L' ') || native.ends_with(L'.'))
        return false;
#endif
    return true;
}

void checkDestination(const fs::path& root, const fs::path& path) {
    std::error_code ec;
    if (!fs::is_directory(path.parent_path(), ec)) throw invalid;
    auto status = fs::symlink_status(path, ec);
    if (status.type() != fs::file_type::not_found && !fs::is_regular_file(status)) throw invalid;
    auto resolved = fs::weakly_canonical(path, ec);
    if (ec || resolved == root) throw invalid;
    auto rel = resolved.lexically_relative(root);
    if (rel.empty() || *rel.begin() == "..") throw invalid;
}

fs::path relativeArtifactPath(View name) {
    if (name.empty() || name.find('\0') != View::npos) throw invalid;
    fs::path relative(name);
    if (relative.has_root_path() || relative.filename().empty()) throw invalid;
    return relative;
}

fs::path artifactPath(const std::optional<fs::path>& root, View name) {
    if (!root || root->empty()) throw invalid;
    auto relative = relativeArtifactPath(name);
    auto base = fs::canonical(*root);
    auto path = base;
    for (const auto& part : relative) {
        if (!safeComponent(part)) throw invalid;
        path /= part;
        if (fs::is_symlink(fs::symlink_status(path))) throw invalid;
    }
    checkDestination(base, path);
    return path;
}

struct Viewport {
    unsigned width{640}, height{480};
    float scale{1.f};
};

std::optional<Viewport> viewport(window::Window* window) {
    if (!window) return Viewport{};
    Viewport v{window->logicalWidth(), window->logicalHeight(), window->scale()};
    if (v.width > 16384 || v.height > 16384) return {};
    if (!(v.scale > 0 && v.scale <= 8)) return {};
    double w = std::round(double(v.width) * v.scale);
    double h = std::round(double(v.height) * v.scale);
    if (std::min(w, h) < 1 || std::max(w, h) > 65535 || w * h > 16777216) return {};
    return v;
}

Viewport initialViewport(window::Window* window) {
    auto v = viewport(window).value_or(Viewport{});
    // AgentBridge allocates at scale 1 until the first scale configuration.
    if (std::uint64_t(v.width) * v.height > 16777216) return {};
    return v;
}

struct RequestSlot {
    Json id;
    std::string method;
    Object params;
    fs::path path;
    Ms waitTime{};
    std::string waitState;
    std::mutex mutex;
    std::condition_variable cv;
    bool done{};
    std::atomic<bool> cancelled{};
    Json reply;
    gfx::Image image;

    void finish(Json response, gfx::Image pixels = {}) {
        std::lock_guard lock(mutex);
        if (cancelled) return;
        reply = std::move(response);
        image = std::move(pixels);
        done = true;
        cv.notify_one();
    }
};
using Slot = std::shared_ptr<RequestSlot>;

void prepareWait(RequestSlot& slot, const LiveSessionOptions& options) {
    const auto maxLiveWaitMs = std::clamp<Integer>(options.requestTimeoutMs, 60000, 600000);
    slot.waitTime = Ms(detail::bridge::intParam(slot.params, "timeoutMs", 0, maxLiveWaitMs, 1000));
    slot.waitState = stringParam(slot.params, "state");
    slot.params = detail::bridge::waitSelector(slot.params);
}

Slot prepare(const Object& obj, const LiveSessionOptions& options, bool writer) {
    auto slot = std::make_shared<RequestSlot>();
    slot->id = field(obj, "id");
    slot->method = stringParam(obj, "method");
    if (!liveMethod(slot->method) && !headlessOnly(slot->method))
        throw Failure{-32601, "Method not found"};
    if (!writer && !readOnly(slot->method)) throw Failure{-32012, "READ_ONLY_PEER"};
    if (obj.contains("params")) {
        auto params = field(obj, "params").getIf<Object>();
        if (!params) throw invalid;
        slot->params = *params;
    }
    checkSupported(slot->method, slot->params);
    if (slot->method == "frame.screenshot")
        slot->path = artifactPath(options.artifactRoot, stringParam(slot->params, "path"));
    if (slot->method == "wait.for") prepareWait(*slot, options);
    return slot;
}

void mask(gfx::Image& image, gfx::RectF bounds, float scale) {
    auto edge = [](float x, unsigned limit) {
        if (!std::isfinite(x)) throw screenshotFailed;
        return static_cast<unsigned>(std::clamp(x, 0.f, float(limit)));
    };
    if (bounds.empty()) return;
    auto left = edge(bounds.x * scale, image.width);
    auto top = edge(bounds.y * scale, image.height);
    auto right = edge(std::ceil(bounds.right() * scale), image.width);
    auto bottom = edge(std::ceil(bounds.bottom() * scale), image.height);
    for (unsigned y = top; y < bottom; ++y) {
        for (unsigned x = left; x < right; ++x) {
            auto* p = image.pixels.data() + 4 * (y * image.width + x);
            p[0] = p[1] = p[2] = 0;
            p[3] = 255;
        }
    }
}

gfx::Image maskedCopy(const AgentBridge& bridge) {
    const auto& pixels = bridge.pixels();
    auto bytes = pixels.pixels();
    gfx::Image image{pixels.width(), pixels.height(), {bytes.begin(), bytes.end()}};
    for (const auto& node : bridge.committedSnapshot()->nodes) {
        if (node.sensitive || (node.text && node.text->password))
            mask(image, node.clippedBounds, bridge.viewportScale());
    }
    return image;
}

// gfx::encodePng is a whole-image operation. Stream stored DEFLATE blocks
// so shutdown can interrupt even a 64 MiB capture between 64 KiB writes.
void append32(std::string& out, std::uint32_t n) {
    for (int shift = 24; shift >= 0; shift -= 8) out += static_cast<char>(n >> shift);
}

std::uint32_t chunkCrc(View data) {
    static constexpr auto table = [] {
        std::array<std::uint32_t, 256> values{};
        for (unsigned i = 0; i < values.size(); ++i) {
            unsigned x = i;
            for (int j = 0; j < 8; ++j) x = (x >> 1) ^ ((x & 1) ? 0xedb88320u : 0u);
            values[i] = x;
        }
        return values;
    }();
    std::uint32_t crc = 0xffffffffu;
    for (unsigned char byte : data) crc = (crc >> 8) ^ table[(crc ^ byte) & 255];
    return ~crc;
}

bool writeChunk(core::AtomicFile& file, View type, View data) {
    std::string chunk;
    chunk.reserve(12 + data.size());
    append32(chunk, static_cast<std::uint32_t>(data.size()));
    chunk += type;
    chunk += data;
    append32(chunk, chunkCrc(View(chunk).substr(4)));
    return file.append(chunk);
}

struct PngStream {
    core::AtomicFile file;
    std::string block;
    unsigned a{1}, b{};

    bool begin(unsigned width, unsigned height) {
        std::string header;
        append32(header, width);
        append32(header, height);
        header.append("\x08\x06\0\0\0", 5);
        block.reserve(65535);
        return file.append("\x89PNG\r\n\x1a\n") && writeChunk(file, "IHDR", header) &&
               writeChunk(file, "IDAT", "\x78\x01");
    }

    bool flush(bool last) {
        std::string data;
        data.reserve(block.size() + 9);
        data += static_cast<char>(last);
        for (auto n : {block.size(), block.size() ^ 65535u}) {
            data += static_cast<char>(n);
            data += static_cast<char>(n >> 8);
        }
        for (unsigned char byte : block) {
            a = (a + byte) % 65521;
            b = (b + a) % 65521;
        }
        data += block;
        block.clear();
        if (last) append32(data, (b << 16) | a);
        return writeChunk(file, "IDAT", data);
    }

    bool row(const std::uint8_t* pixels, unsigned width, const std::atomic<bool>& stopping) {
        if (stopping) return false;
        if (block.size() == 65535 && !flush(false)) return false;
        block += '\0'; // No PNG row filter.
        for (unsigned x = 0; x < width; ++x, pixels += 4) {
            if (block.size() > 65531 && (stopping || !flush(false))) return false;
            for (unsigned i = 0; i < 3; ++i)
                block += static_cast<char>(gfx::Rgba8::divide(pixels[i], pixels[3]));
            block += static_cast<char>(pixels[3]);
        }
        return true;
    }
};

bool writeScreenshot(const RequestSlot& slot, const std::atomic<bool>& stopping) {
    const auto& image = slot.image;
    PngStream png{core::AtomicFile(slot.path), {}};
    if (!png.begin(image.width, image.height)) return false;
    for (unsigned y = 0; y < image.height; ++y) {
        auto row = image.pixels.data() + 4 * y * image.width;
        if (!png.row(row, image.width, stopping)) return false;
    }
    if (stopping || !png.flush(true) || !writeChunk(png.file, "IEND", {})) return false;
    return !stopping && png.file.commit();
}

struct Peer {
    core::LocalSocket socket;
    bool writer;
    std::optional<Time::time_point> partialSince;

    bool keepOnTimeout(bool partial, Ms limit) {
        if (!partial) {
            partialSince.reset();
            return true;
        }
        auto now = Time::now();
        if (!partialSince) partialSince = now;
        return now - *partialSince < limit;
    }
};
} // namespace

std::filesystem::path defaultAgentSocketPath(std::string_view appName) {
#ifdef _WIN32
    const auto pid = _getpid();
    const auto uid = 0;
#else
    const auto pid = getpid();
    const auto uid = geteuid();
#endif
    auto name = core::sha256(appName).substr(0, 12) + "-" + std::to_string(pid) + ".sock";
#ifndef _WIN32
    if (auto runtime = std::getenv("XDG_RUNTIME_DIR")) {
        auto path = fs::path(runtime) / "nuski" / name;
        if (path.is_absolute() && path.native().size() < 104) return path;
    }
#endif
    std::error_code ec;
    auto temp = fs::temp_directory_path(ec);
    auto relative = fs::path("nk-" + std::to_string(uid)) / name;
    auto path = temp / relative;
    if (!ec && path.is_absolute() && path.native().size() < 104) return path;
#ifdef _WIN32
    return relative; // LocalServer hashes pipe names.
#else
    return "/tmp" / relative;
#endif
}

struct LiveAgentSession::Impl final : ui::SemanticSnapshotObserver {
    EventLoop& loop;
    EventLoop::Poster poster;
    ui::UiContext& context;
    window::Window* window;
    LiveSessionOptions options;
    AgentBridge bridge;
    WeakRef<LiveAgentSession> owner;

    core::LocalServer server;
    std::thread worker;
    std::atomic<bool> stopping{true};
    std::atomic<std::size_t> peers{};
    // The worker serializes requests. At most one slot can be awaiting UI work.
    std::mutex activeMutex;
    Slot active;

    // Only the UI thread owns these fields.
    Slot pending;
    EventLoop::TimerId timer{};
    Clock::Time started{}, lastChange{};
    bool probing{};

    Impl(EventLoop& loop, ui::Widget& root, ui::UiContext& context, window::Window* window,
         LiveSessionOptions options, Viewport initial)
        : loop(loop), poster(loop.poster()), context(context), window(window), options(std::move(options)),
          bridge(root, context, initial.width, initial.height, this->options.redactValues) {
        if (this->options.socketPath.empty()) this->options.socketPath = defaultAgentSocketPath("nuski");
        if (this->options.artifactRoot) bridge.setArtifactRoot(*this->options.artifactRoot);
    }

    bool syncViewport() {
        auto v = viewport(window);
        if (!v) return false;
        if (v->width == bridge.viewportWidth() && v->height == bridge.viewportHeight() &&
            v->scale == bridge.viewportScale()) return true;
        auto response = bridge.handleRequest(request(0, "view.configure", {
            {"width", Integer(v->width)}, {"height", Integer(v->height)}, {"scale", double(v->scale)}}));
        return response.getIf<Object>()->contains("result");
    }

    bool start(LiveAgentSession& session, std::string* errorMessage) {
        if (worker.joinable()) return !stopping;
        if (!server.listen(options.socketPath, core::Framing::Newline, errorMessage)) return false;
        owner = WeakRef<LiveAgentSession>(session);
        stopping = false;
        try {
            worker = std::thread([this] { serve(); });
            return true;
        } catch (const std::exception& e) {
            stopping = true;
            server.close();
            if (errorMessage) *errorMessage = e.what();
            return false;
        }
    }

    void stop() {
        stopping = true;
        Slot slot;
        {
            std::lock_guard lock(activeMutex);
            slot = active;
        }
        if (slot) {
            std::lock_guard lock(slot->mutex);
            slot->cancelled = true;
            slot->cv.notify_one();
        }
        cancelPending();
        if (worker.joinable()) worker.join();
    }

    void acceptPeer(std::vector<Peer>& clients) {
        auto socket = server.accept(clients.empty() ? 10 : 0);
        if (!socket) return;
        bool writer = std::ranges::none_of(clients, &Peer::writer);
        if (!writer && clients.size() > options.maxReadOnlyPeers) return;
        clients.push_back({std::move(*socket), writer, {}});
        peers = clients.size();
    }

    void serve() noexcept {
        try {
            std::vector<Peer> clients;
            while (!stopping) {
                for (auto it = clients.begin(); it != clients.end() && !stopping;) {
                    if (receive(*it)) ++it;
                    else it = clients.erase(it);
                    peers = clients.size();
                }
                if (!stopping) acceptPeer(clients);
            }
        } catch (const std::exception&) {
            stopping = true;
        }
        // LocalServer::close destroys the listener. Never race it against accept.
        server.close();
        peers = 0;
    }

    bool receive(Peer& peer) {
        auto result = peer.socket.receiveResult(10);
        if (stopping) return false;
        switch (result.status) {
        case core::ReceiveStatus::Ok:
            peer.partialSince.reset();
            return respond(peer, result.payload);
        case core::ReceiveStatus::Timeout:
            return peer.keepOnTimeout(result.partial, Ms(options.partialLineTimeoutMs));
        case core::ReceiveStatus::TooLong:
            peer.socket.sendJson(error(nullptr, badRequest), 10);
            return false;
        case core::ReceiveStatus::Closed:
            return false;
        }
        return false;
    }

    bool respond(Peer& peer, View line) {
        try {
            auto message = Json::parse(line);
            auto response = message ? process(*message, peer.writer)
                                    : error(nullptr, {-32700, "Parse error"});
            if (stopping) return false;
            if (response.type() == Json::Type::Null) return true;
            auto bytes = response.serialize();
            if (stopping) return false;
            return peer.socket.send(bytes, 20);
        } catch (const std::exception&) {
            return false;
        }
    }

    Json process(const Json& message, bool writer) {
        auto batch = message.getIf<Array>();
        if (!batch || batch->empty()) return single(message, writer);
        Array replies;
        for (const auto& item : *batch) {
            if (stopping) break;
            auto reply = single(item, writer);
            if (reply.type() != Json::Type::Null) replies.push_back(std::move(reply));
        }
        return replies.empty() ? Json{} : Json(std::move(replies));
    }

    Json single(const Json& message, bool writer) {
        auto obj = message.getIf<Object>();
        if (!obj || !validEnvelope(*obj)) return error(nullptr, badRequest);
        Json response;
        try {
            auto slot = prepare(*obj, options, writer);
            response = submit(slot);
            if (slot->method == "session.hello") filterCapabilities(response, writer);
        } catch (Failure failure) {
            response = error(field(*obj, "id"), failure);
        } catch (const fs::filesystem_error&) {
            response = error(field(*obj, "id"), invalid);
        } catch (const std::exception&) {
            response = error(field(*obj, "id"), internalError);
        }
        return obj->contains("id") ? std::move(response) : Json{};
    }

    void awaitUi(const Slot& slot) {
        auto budget = Ms(options.requestTimeoutMs);
        if (slot->method == "wait.for") budget = std::max(budget, slot->waitTime + Ms(100));
        const auto deadline = Time::now() + budget;
        {
            std::lock_guard lock(activeMutex);
            active = slot;
        }
        if (!stopping && poster.post(owner, [slot](LiveAgentSession& session) {
                auto impl = session.impl_; // A widget callback may release its session.
                impl->dispatch(slot);
            })) {
            std::unique_lock lock(slot->mutex);
            slot->cv.wait_until(lock, deadline, [&] { return slot->done || stopping; });
            if (!slot->done) slot->cancelled = true;
        }
        {
            std::lock_guard lock(activeMutex);
            active.reset();
        }
    }

    Json submit(const Slot& slot) {
        awaitUi(slot);
        if (stopping) return {};
        if (!slot->done) return error(slot->id, timeout);
        if (!slot->image.pixels.empty() && !writeScreenshot(*slot, stopping))
            return error(slot->id, screenshotFailed);
        return std::move(slot->reply);
    }

    void dispatch(const Slot& slot) {
        if (stopping || slot->cancelled) return;
        cancelPending();
        try {
            dispatchMethod(slot);
        } catch (Failure failure) {
            slot->finish(error(slot->id, failure));
        } catch (const std::exception&) {
            slot->finish(error(slot->id, internalError));
        }
    }

    void prepareViewport(View method) {
        if (method == "session.hello" || method == "audit.passive") return;
        if (!syncViewport() && method == "frame.screenshot") throw screenshotFailed;
    }

    void dispatchMethod(const Slot& slot) {
        const auto& method = slot->method;
        prepareViewport(method);
        if (method == "wait.for" || method == "frame.settle") return beginPending(slot);
        if (method == "frame.screenshot") return capture(slot);
        if (method == "agent.act") slot->params["settle"] = false;
        auto response = bridge.handleRequest(request(slot->id, method, std::move(slot->params)));
        if (!stopping && window && mutatesUi(method) && !responseHasError(response))
            window->requestFrame();
        slot->finish(std::move(response));
    }

    void capture(const Slot& slot) {
        // One refresh/present pass, without draining a virtual clock or nesting runOnce().
        auto frame = bridge.handleRequest(request(slot->id, "perf.counters"));
        if (!frame.getIf<Object>()->contains("result") || !bridge.hasCoherentPixels() ||
            !bridge.committedSnapshot()) throw screenshotFailed;
        auto revision = bridge.layoutRevision();
        Object result{{"frameDigest", std::to_string(bridge.frameDigest())},
                      {"layoutRevision", revision}, {"revision", revision}};
        gfx::Image image;
        if (!slot->path.empty()) image = maskedCopy(bridge);
        slot->finish(Object{{"jsonrpc", "2.0"}, {"id", slot->id}, {"result", std::move(result)}},
                     std::move(image));
    }

    void cancelPending() {
        if (!pending) return;
        loop.cancelTimer(timer);
        context.removeSemanticSnapshotObserver(this);
        pending.reset();
    }

    void onSnapshot(const std::shared_ptr<const ui::SemanticSnapshot>&,
                    const ui::SemanticDelta* delta) override {
        if (delta) lastChange = loop.now();
        if (!pending || probing || pending->method != "wait.for") return;
        poster.post(owner, [slot = pending](LiveAgentSession& session) {
            auto impl = session.impl_;
            if (impl->pending == slot) impl->tick();
        });
    }

    void beginPending(const Slot& slot) {
        pending = slot;
        started = lastChange = loop.now();
        context.addSemanticSnapshotObserver(this);
        timer = loop.addTimer(16, true, [weak = owner] {
            weak.invoke([](LiveAgentSession& session) {
                auto impl = session.impl_;
                impl->tick();
            });
        });
        tick();
        if (pending && !stopping && window) window->requestFrame();
    }

    void probePending(const Slot& slot) {
        if (slot->method == "wait.for") checkWait(slot);
        else if (loop.now() - lastChange >= Ms(32)) capture(slot);
    }

    void tick() {
        auto slot = pending;
        if (!slot || slot->cancelled || stopping) return cancelPending();
        probing = true;
        try {
            probePending(slot);
        } catch (Failure failure) {
            slot->finish(error(slot->id, failure));
        } catch (const std::exception&) {
            slot->finish(error(slot->id, internalError));
        }
        probing = false;
        if (slot->done || slot->cancelled) cancelPending();
    }

    void checkWait(const Slot& slot) {
        auto reply = bridge.handleRequest(request(slot->id, "tree.query", slot->params));
        auto& envelope = *reply.getIf<Object>();
        if (envelope.contains("error")) return slot->finish(std::move(reply));
        auto& result = *envelope.at("result").getIf<Object>();
        auto& nodes = *result.at("nodes").getIf<Array>();
        detail::bridge::filterWaitNodes(nodes, slot->waitState);
        auto elapsed = loop.now() - started;
        if (nodes.empty()) {
            if (elapsed >= slot->waitTime) throw timeout;
            return;
        }
        result["matched"] = true;
        result["elapsedMs"] = Integer(elapsed.count());
        slot->finish(std::move(reply));
    }
};

LiveAgentSession::LiveAgentSession(EventLoop& loop, ui::Widget& root, ui::UiContext& context,
                                   window::Window* window, LiveSessionOptions options)
    : impl_(std::make_shared<Impl>(loop, root, context, window, std::move(options),
                                   initialViewport(window))) {}

LiveAgentSession::~LiveAgentSession() { stop(); }

bool LiveAgentSession::start(std::string* error) {
    attachLifetime();
    return impl_->start(*this, error);
}

void LiveAgentSession::stop() {
    detachLifetime();
    impl_->stop();
}

bool LiveAgentSession::running() const noexcept { return !impl_->stopping; }
const fs::path& LiveAgentSession::socketPath() const noexcept { return impl_->options.socketPath; }
std::size_t LiveAgentSession::activePeerCount() const noexcept { return impl_->peers.load(); }

} // namespace nuski::agent
