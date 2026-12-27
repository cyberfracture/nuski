// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/core/event_loop.h>
#include <nuski/core/theme.h>
#include <nuski/core/url.h>
#include "window_base.h"
#include "../core/float_chars.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <iosfwd>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#if defined(__linux__) || defined(__FreeBSD__) || defined(__OpenBSD__)
#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>
#endif

namespace nuski::window::detail {

struct WindowSizeLimits {
    std::uint32_t maxPhysicalAxis{16384u};
    std::uint64_t maxPhysicalPixels{64ull * 1024 * 1024};
};

struct ClampedWindowSize {
    std::uint32_t width, height;
};

inline unsigned logicalAxisLimit(float work, float scale, unsigned physical) noexcept {
    double limit = std::min(double(UINT32_MAX), double(physical) / scale);
    if (work > 0 && std::isfinite(work)) limit = std::min(limit, double(work));
    return std::max(1u, unsigned(limit));
}

inline ClampedWindowSize clampWindowSize(unsigned requestedW, unsigned requestedH,
                                        unsigned minW, unsigned minH, gfx::RectF workArea,
                                        float scale, WindowSizeLimits limits = {}) noexcept {
    scale = validScale(scale);
    const unsigned maxW = logicalAxisLimit(workArea.width, scale, limits.maxPhysicalAxis);
    const unsigned maxH = logicalAxisLimit(workArea.height, scale, limits.maxPhysicalAxis);
    minW = std::clamp(minW, 1u, maxW);
    minH = std::clamp(minH, 1u, maxH);
    const unsigned w = std::clamp(requestedW, minW, maxW);
    const unsigned h = std::clamp(requestedH, minH, maxH);
    const auto fits = [&](unsigned x, unsigned y) {
        const auto px = pixels(x, scale);
        const auto py = pixels(y, scale);
        return py == 0 || px <= limits.maxPhysicalPixels / py;
    };
    if (fits(w, h)) return {w, h};
    if (!fits(minW, minH)) minW = minH = 1;
    // Search the longer axis, preserving aspect ratio until a minimum binds.
    // Test rounded physical extents, including at fractional scales.
    const std::uint64_t extent = std::max(w, h);
    const auto at = [&](std::uint64_t n) {
        return ClampedWindowSize{std::max(minW, unsigned(n * w / extent)),
                                 std::max(minH, unsigned(n * h / extent))};
    };
    std::uint64_t low = 1, high = extent;
    while (low < high) {
        const auto mid = (low + high + 1) / 2;
        const auto size = at(mid);
        if (fits(size.width, size.height)) low = mid;
        else high = mid - 1;
    }
    return at(low);
}

inline constexpr std::size_t kMaxUriListBytes = 4u * 1024u * 1024u;
inline constexpr std::size_t kMaxUriListPaths = 4096u;
inline constexpr std::size_t kMaxTransferBytes = 4u * 1024u * 1024u;

#if !defined(_WIN32) && !defined(__APPLE__)
bool readKdePalette(std::istream& input, SystemThemeInfo& info);
#endif

inline nuski::SystemPalette paletteFromThemeInfo(const SystemThemeInfo& info) noexcept {
    return nuski::SystemPalette{
        info.dark,
        info.windowBg,
        info.surfaceBg,
        info.text,
        info.muted,
        info.accent,
        info.windowText,
        info.button,
        info.buttonText,
        info.alternateBase,
        info.linkVisited,
    };
}

inline std::string_view nextLine(std::string_view& rest) noexcept {
    const auto nl = rest.find('\n');
    auto line = nl == std::string_view::npos ? rest : rest.substr(0, nl);
    rest = nl == std::string_view::npos ? std::string_view{} : rest.substr(nl + 1);
    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
    return line;
}

inline std::string_view trimAsciiWs(std::string_view text) noexcept {
    const auto first = text.find_first_not_of(" \t\r");
    if (first == std::string_view::npos) return {};
    return text.substr(first, text.find_last_not_of(" \t\r") - first + 1);
}

inline char asciiLower(char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c;
}

inline bool asciiEqualIgnoreCase(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (asciiLower(a[i]) != asciiLower(b[i])) return false;
    }
    return true;
}

inline bool isLocalFileUrl(const nuski::core::Url& url) noexcept {
    if (!url.hasAuthority || !asciiEqualIgnoreCase(url.scheme, "file")) return false;
    return url.host.empty() || asciiEqualIgnoreCase(url.host, "localhost");
}

inline std::string localPathToUtf8(const std::filesystem::path& path) {
#ifdef _WIN32
    const auto u8 = path.u8string();
    return std::string(u8.begin(), u8.end());
#else
    return path.string();
#endif
}

inline std::optional<std::string> parseSingleFileUri(std::string_view line) {
    if (line.empty() || line.front() == '#' || line.find('\0') != std::string_view::npos) {
        return std::nullopt;
    }
    auto url = nuski::core::Url::parse(line);
    if (!url || !isLocalFileUrl(*url)) return std::nullopt;
    auto local = url->toLocalPath();
    return local ? std::optional<std::string>(localPathToUtf8(*local)) : std::nullopt;
}

inline std::vector<std::string> parseUriList(std::string_view payload) {
    std::vector<std::string> paths;
    if (payload.empty() || payload.size() > kMaxUriListBytes) return paths;
    while (!payload.empty() && paths.size() < kMaxUriListPaths) {
        if (auto parsed = parseSingleFileUri(nextLine(payload))) {
            paths.push_back(std::move(*parsed));
        }
    }
    return paths;
}

// wp_cursor_shape_device_v1 values and core X cursor font source glyphs.
inline constexpr std::array<std::uint32_t, 14> waylandShapes{
    1, 4, 9, 16, 17, 26, 27, 14, 12, 13, 6, 8, 28, 29};
inline constexpr std::array<std::uint16_t, 14> xcbGlyphs{
    68, 60, 152, 58, 52, 108, 116, 88, 90, 52, 150, 34, 136, 134};
static_assert(waylandShapes.size() == std::size_t(CursorShape::ResizeNWSE) + 1);
static_assert(xcbGlyphs.size() == waylandShapes.size());

inline constexpr std::string_view utf8Mime = "text/plain;charset=utf-8";
inline constexpr std::string_view plainMime = "text/plain";
inline constexpr std::string_view uriMime = "text/uri-list";

inline bool validMime(std::string_view type) noexcept {
    const auto slash = type.find('/');
    return type.size() <= 255 && slash != std::string_view::npos && slash > 0 &&
           slash + 1 < type.size() && std::ranges::all_of(type, [](unsigned char c) {
               return c >= 32 && c < 127;
           });
}

inline bool sameMime(std::string_view a, std::string_view b) noexcept {
    return (a == utf8Mime ? plainMime : a) == (b == utf8Mime ? plainMime : b);
}

inline std::string_view byteView(const ClipboardMimeData::Entry& entry) {
    if (entry.bytes.empty()) return {};
    return {reinterpret_cast<const char*>(entry.bytes.data()), entry.bytes.size()};
}

inline ClipboardMimeData singleMime(std::string_view type, std::string_view bytes) {
    ClipboardMimeData result;
    if (bytes.size() <= ClipboardMimeData::kMaxBytes)
        result.entries.push_back({std::string(type), {bytes.begin(), bytes.end()}});
    return result;
}

inline const ClipboardMimeData::Entry* findMime(const ClipboardMimeData& data, std::string_view type) {
    for (const auto& entry : data.entries)
        if (sameMime(type, entry.mimeType)) return &entry;
    return nullptr;
}

inline ClipboardMimeData preferredData(const ClipboardMimeData& data,
                                       std::span<const std::string_view> types) {
    for (auto type : types)
        if (auto* entry = findMime(data, type)) return {{*entry}};
    return {};
}

inline void wipeData(ClipboardMimeData& data) noexcept {
    for (auto& entry : data.entries) wipeBytes(entry.bytes.data(), entry.bytes.size());
    data.entries.clear();
}

template<class Receive>
ClipboardMimeData receivePreferred(std::span<const std::string_view> preferred,
                                   const std::vector<std::string>& types, Receive receive) {
    for (auto type : preferred) {
        for (const auto& offered : types) {
            if (!sameMime(type, offered)) continue;
            auto bytes = receive(offered.c_str());
            if (!bytes) continue;
            ClipboardWipe wipe{*bytes};
            return singleMime(offered, *bytes);
        }
    }
    return {};
}

struct ReceivedBytesWipe {
    std::optional<std::string>& bytes;
    ~ReceivedBytesWipe() {
        if (bytes) wipeString(*bytes);
    }
};

struct PayloadWipe {
    ClipboardMimeData& data;
    ~PayloadWipe() { wipeData(data); }
};

class MimeWindow : public WindowBase {
public:
    using WindowBase::WindowBase;
    void setClipboardText(std::string_view text) override {
        setClipboardData(singleMime(plainMime, text));
    }
    std::string clipboardText() const override {
        auto data = clipboardData({&plainMime, 1});
        if (data.entries.empty()) return {};
        std::string result(byteView(data.entries.front()));
        wipeData(data);
        return result;
    }
    void setClipboardImage(const gfx::Image& image) override {
        auto png = gfx::encodePng(image);
        if (png.empty()) return;
        ClipboardMimeData data;
        data.entries.push_back({"image/png", std::move(png)});
        setClipboardData(std::move(data));
    }
    std::optional<gfx::Image> clipboardImage() const override {
        constexpr std::string_view png = "image/png";
        auto data = clipboardData({&png, 1});
        if (data.entries.empty()) return {};
        auto& bytes = data.entries.front().bytes;
        ClipboardWipe wipe{bytes};
        return gfx::decodePng(bytes);
    }
};

inline bool validActions(DragAction allowed) noexcept {
    constexpr auto all = DragAction::Copy | DragAction::Move | DragAction::Link;
    return hasAction(all, allowed);
}

inline bool validOutbound(const OutboundDragRequest& request) {
    if (!validActions(request.allowedActions)) return false;
    if (request.deferredFormats.empty()) return request.immediate.valid();
    if (!request.provideDeferred || request.deferredFormats.size() > ClipboardMimeData::kMaxFormats)
        return false;
    if (!request.immediate.entries.empty() && !request.immediate.valid()) return false;
    ClipboardMimeData names;
    for (const auto& entry : request.immediate.entries) names.entries.push_back({entry.mimeType, {}});
    for (const auto& type : request.deferredFormats) names.entries.push_back({type, {}});
    return names.valid();
}

inline void notifyDrag(std::function<void(DragOutcome)> callback, DragOutcome outcome) noexcept {
    if (!callback) return;
    try {
        callback(outcome);
    } catch (...) {
        // Never propagate a client exception through a native event dispatcher.
    }
}

// Only the loop owns pending replies and native resources. Provider callbacks
// retain a weak posting handle and a unique request number, even for repeated MIME.
class DeferredSends : public WeakAnchor {
    using Result = OutboundDragRequest::Result;
    using Completion = OutboundDragRequest::Completion;
    static constexpr int timeoutMs = 8000;
    struct Pending {
        EventLoop::TimerId timer{};
        Clock::Time started{};
        std::uint64_t destination{};
        Completion reply;
    };
    EventLoop& loop_;
    std::uint64_t serial_{};
    std::map<std::uint64_t, Pending> pending_;

    void resolve(std::uint64_t serial, Result result) {
        auto entry = pending_.extract(serial);
        if (entry.empty()) return;
        auto& pending = entry.mapped();
        // Posted completions can run ahead of already-due timers.
        auto& loop = loop_;
        const auto started = pending.started;
        if (pending.timer) loop.cancelTimer(pending.timer);
        if (loop.now() - started >= Clock::Time{timeoutMs}) result.reset();
        if (result && result->size() > ClipboardMimeData::kMaxBytes) result.reset();
        pending.reply(std::move(result));
    }

public:
    explicit DeferredSends(EventLoop& loop) : loop_(loop) {}
    ~DeferredSends() {
        detachLifetime();
        cancel();
    }
    std::size_t size() const noexcept { return pending_.size(); }

    bool busy(std::uint64_t destination) const {
        return std::ranges::any_of(pending_, [destination](const auto& item) {
            return item.second.destination == destination;
        });
    }

    void cancel() {
        auto& loop = loop_;
        auto old = std::exchange(pending_, {});
        for (auto& [serial, entry] : old) {
            if (entry.timer) loop.cancelTimer(entry.timer);
        }
        for (auto& [serial, entry] : old) {
            entry.reply(std::nullopt);
        }
    }

    void request(OutboundDragRequest::Provider provider, std::string mime, Completion reply,
                 std::uint64_t destination = 0) {
        if (!provider || size() >= 8) return reply(std::nullopt);
        const auto serial = ++serial_;
        const WeakRef<DeferredSends> self(*this);
        auto& loop = loop_;
        pending_.emplace(serial, Pending{0, loop.now(), destination, std::move(reply)});
        auto timer = loop.addTimer(timeoutMs, false, [self, serial] {
            self.invoke([&](DeferredSends& queue) { queue.resolve(serial, std::nullopt); });
        });
        if (!self.alive() || !pending_.contains(serial)) {
            if (timer) loop.cancelTimer(timer);
            return;
        }
        if (!timer) return resolve(serial, std::nullopt);
        pending_.at(serial).timer = timer;
        auto complete = [post = loop_.poster(), self, serial](Result result) {
            post.post(self, [serial, result = std::move(result)](DeferredSends& queue) mutable {
                queue.resolve(serial, std::move(result));
            });
        };
        try {
            provider(mime, complete);
        } catch (...) {
            complete(std::nullopt);
        }
    }
};

inline DragAction firstAction(DragAction allowed) noexcept {
    for (auto action : {DragAction::Copy, DragAction::Move, DragAction::Link})
        if (hasAction(allowed, action)) return action;
    return DragAction::None;
}

// Wayland bit 4 means ASK, not Link.
inline DragAction waylandActions(DragAction allowed) noexcept {
    return allowed & (DragAction::Copy | DragAction::Move);
}

struct DragChoice {
    DragAction action{};
    std::string mime;
};

template<class Event>
DragChoice negotiateDrag(Window& target, float x, float y, std::vector<std::string> types,
                         DragAction allowed, DragChoice choice) {
    if (types.empty()) return {};
    choice.mime = choice.mime.empty() ? types.front() : choice.mime;
    target.injectPlatformEvent(Event{x, y, types, allowed, &choice.action, &choice.mime});
    if (!hasAction(allowed, choice.action) || firstAction(choice.action) != choice.action ||
        std::ranges::find(types, choice.mime) == types.end()) choice.action = DragAction::None;
    return choice;
}

struct WaylandOffer {
    std::vector<std::string> types;
    DragAction allowed{DragAction::Copy};
    std::optional<DragAction> selected;
};

template<class Key>
bool updateWaylandActions(std::map<Key, WaylandOffer>& offers, Key object, Key active,
                          DragAction actions) {
    auto it = offers.find(object);
    if (it == offers.end()) return false;
    it->second.allowed = waylandActions(actions);
    return object == active;
}

// Preserve the legacy file path callback for local URI lists. Other formats
// require explicit acceptance to avoid acknowledging an unhandled move.
inline DragChoice initialChoice(const std::vector<std::string>& types, DragAction allowed) {
    if (hasAction(allowed, DragAction::Copy) && std::ranges::find(types, uriMime) != types.end())
        return {DragAction::Copy, std::string(uriMime)};
    return {};
}

inline bool deliverDrop(WindowBase& target, float x, float y, DragAction allowed,
                        DragChoice choice, std::string_view bytes) {
    if (target.isClosed() || !hasAction(allowed, choice.action)) return false;
    WeakRef<WindowBase> self(target);
    auto action = choice.action;
    auto paths = choice.mime == uriMime ? parseUriList(bytes) : std::vector<std::string>{};
    if (choice.mime == uriMime && paths.empty()) action = DragAction::None;
    {
        PlatformEvent event = DragDropEvent{x, y, singleMime(choice.mime, bytes), allowed, &action};
        PayloadWipe wipe{std::get<DragDropEvent>(event).payload};
        target.injectPlatformEvent(event);
    }
    if (action != choice.action || !self.alive() || target.isClosed()) return false;
    if (!paths.empty()) target.injectPlatformEvent(FileDropEvent{x, y, std::move(paths)});
    return true;
}

#if defined(__linux__)
std::optional<bool> portalDarkPreference();
#endif

inline std::string waylandParent(const char* handle) {
    return handle && *handle ? std::string("wayland:") + handle : std::string{};
}


inline std::optional<float> parsePositiveFloat(std::string_view text) noexcept {
    if (text.empty()) return std::nullopt;
    float value = 0.0f;
    const auto* end = text.data() + text.size();
    const auto res = nuski::core::detail::fromCharsFloat(text.data(), end, value);
    if (res.ec != std::errc{} || res.ptr != end) return std::nullopt;
    if (!std::isfinite(value) || value <= 0.0f) return std::nullopt;
    return value;
}

inline std::optional<float> parseXftDpiLine(std::string_view line) noexcept {
    const auto colon = line.find(':');
    if (colon == std::string_view::npos) return std::nullopt;
    if (trimAsciiWs(line.substr(0, colon)) != "Xft.dpi") return std::nullopt;
    const auto dpi = parsePositiveFloat(trimAsciiWs(line.substr(colon + 1)));
    if (!dpi) return std::nullopt;
    return std::clamp(*dpi, 48.0f, 576.0f) / 96.0f;
}

inline std::optional<float> parseXftDpi(std::string_view resources) noexcept {
    std::optional<float> result;
    while (!resources.empty()) {
        if (auto scale = parseXftDpiLine(nextLine(resources))) result = scale;
    }
    return result;
}

inline float resolveXftDpiScale(std::string_view resources) noexcept {
    return parseXftDpi(resources).value_or(1.0f);
}

class IncrBuffer {
public:
    enum class ChunkStatus { More, Complete, Overflow };

    explicit IncrBuffer(std::size_t limit = kMaxTransferBytes) noexcept : limit_(limit) {}

    ~IncrBuffer() { reset(); }

    void reset() noexcept {
        wipeString(data_);
        active_ = false;
        overflowed_ = false;
    }

    void begin() noexcept {
        reset();
        active_ = true;
    }

    bool active() const noexcept { return active_; }
    bool overflowed() const noexcept { return overflowed_; }
    std::size_t size() const noexcept { return data_.size(); }
    std::size_t limit() const noexcept { return limit_; }

    ChunkStatus append(std::string_view chunk) {
        if (!active_) return ChunkStatus::Overflow;
        if (chunk.empty()) {
            active_ = false;
            return overflowed_ ? ChunkStatus::Overflow : ChunkStatus::Complete;
        }
        if (overflowed_ || chunk.size() > limit_ - data_.size()) {
            overflowed_ = true;
            wipeString(data_);
            return ChunkStatus::Overflow;
        }
        data_.append(chunk);
        return ChunkStatus::More;
    }

    std::string take() {
        active_ = false;
        overflowed_ = false;
        return std::exchange(data_, {});
    }

private:
    std::size_t limit_;
    std::string data_;
    bool active_{false};
    bool overflowed_{false};
};

inline std::optional<std::string> stripSingleDialogResult(std::optional<std::string> output) {
    if (!output || output->empty()) return std::nullopt;
    if (output->back() == '\n') {
        output->pop_back();
        if (!output->empty() && output->back() == '\r') output->pop_back();
    }
    if (output->empty()) return std::nullopt;
    return output;
}

inline std::vector<std::string> parseOpenDialogOutput(std::optional<std::string> output,
                                                      bool multiple) {
    if (!multiple) {
        if (auto path = stripSingleDialogResult(std::move(output))) return {std::move(*path)};
        return {};
    }
    std::vector<std::string> paths;
    if (!output) return paths;
    std::string_view rest(*output);
    while (!rest.empty()) {
        const auto nl = rest.find('\n');
        auto line = nl == std::string_view::npos ? rest : rest.substr(0, nl);
        rest = nl == std::string_view::npos ? std::string_view{} : rest.substr(nl + 1);
        if (!line.empty()) paths.emplace_back(line);
    }
    return paths;
}

inline std::string latin1ToUtf8(std::string_view latin1) {
    std::string out;
    out.reserve(latin1.size());
    for (unsigned char ch : latin1) {
        if (ch < 0x80u) {
            out.push_back(static_cast<char>(ch));
        } else {
            out.push_back(static_cast<char>(0xC0u | (ch >> 6)));
            out.push_back(static_cast<char>(0x80u | (ch & 0x3Fu)));
        }
    }
    return out;
}

inline std::optional<std::string> utf8ToLatin1(std::string_view utf8) {
    std::string out;
    out.reserve(utf8.size());
    for (std::size_t i = 0; i < utf8.size(); ++i) {
        const auto b0 = static_cast<std::uint8_t>(utf8[i]);
        if (b0 < 0x80u) {
            out.push_back(static_cast<char>(b0));
            continue;
        }
        if ((b0 != 0xC2u && b0 != 0xC3u) || i + 1 >= utf8.size()) return std::nullopt;
        const auto b1 = static_cast<std::uint8_t>(utf8[++i]);
        if ((b1 & 0xC0u) != 0x80u) return std::nullopt;
        out.push_back(static_cast<char>(((b0 & 0x1Fu) << 6) | (b1 & 0x3Fu)));
    }
    return out;
}

inline std::string wmClassPayload(std::string_view appId) {
    std::string name;
    if (auto latin1 = utf8ToLatin1(appId)) {
        name = std::move(*latin1);
        // ICCCM excludes control characters even for a valid Latin-1 name.
        std::erase_if(name, [](unsigned char ch) {
            return ch < 0x20u || (ch >= 0x7fu && ch < 0xa0u);
        });
    } else {
        for (char ch : appId) {
            if (ch >= ' ' && ch <= '~') name.push_back(ch);
        }
    }
    if (name.empty()) name = "nuski";
    // ICCCM WM_CLASS stores the instance and class as two terminated STRINGs.
    return name + '\0' + name + '\0';
}

#if defined(__linux__) || defined(__FreeBSD__) || defined(__OpenBSD__)
std::optional<std::string> readSelection(int fd, std::chrono::steady_clock::time_point end);

// Dispatch already queued events before waiting for any more socket traffic.
template<class Display, class Pending, class Poll>
bool waitWayland(Display& display, Pending pending, Poll poll) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(250);
    while (pending()) {
        if (!display.pumpEvents()) return false;
        if (!pending()) break;
        const short events = display.writable ? POLLIN | POLLOUT : POLLIN;
        const int rc = poll(deadline, events);
        if (rc == 0 || (rc < 0 && errno != EINTR)) return false;
    }
    return true;
}

inline bool createNonBlockingReadPipe(int fds[2]) noexcept {
    if (pipe2(fds, O_CLOEXEC) != 0) return false;
    const int flags = fcntl(fds[0], F_GETFL, 0);
    if (flags < 0 || fcntl(fds[0], F_SETFL, flags | O_NONBLOCK) != 0) {
        ::close(fds[0]);
        ::close(fds[1]);
        fds[0] = fds[1] = -1;
        return false;
    }
    return true;
}
#endif

enum class WaitPropertyAction : std::uint8_t {
    ForeignDelete,
    ForeignIgnore,
    Defer,
    SelfWindow,
};

inline WaitPropertyAction classifyWaitPropertyNotify(std::uint32_t evWin,
                                                     std::uint8_t evState,
                                                     std::uint32_t selfWin,
                                                     std::uint32_t rootWin) noexcept {
    if (evWin != 0u && evWin == selfWin) return WaitPropertyAction::SelfWindow;
    if (evWin != 0u && evWin == rootWin) return WaitPropertyAction::Defer;
    return evState == 1u ? WaitPropertyAction::ForeignDelete
                         : WaitPropertyAction::ForeignIgnore;
}

inline bool isTimestampBefore(std::uint32_t candidate, std::uint32_t reference) noexcept {
    return candidate != 0u && reference != 0u &&
           static_cast<std::int32_t>(candidate - reference) < 0;
}

inline bool isClipboardRequestTimeValid(std::uint32_t requestTime,
                                        std::uint32_t ownerTime,
                                        bool ownerTimeUnknown) noexcept {
    if (ownerTimeUnknown) return requestTime == 0u;
    return !isTimestampBefore(requestTime, ownerTime);
}

inline bool isSequenceAtLeast(std::uint16_t eventSeq, std::uint32_t requestSeq) noexcept {
    const auto diff = static_cast<std::uint16_t>(eventSeq - static_cast<std::uint16_t>(requestSeq));
    return static_cast<std::int16_t>(diff) >= 0;
}

enum class TimestampNotifyAction : std::uint8_t {
    Accept,
    DiscardStale,
    NotTimestamp,
};

inline TimestampNotifyAction classifyTimestampPropertyNotify(std::uint32_t evWin,
                                                             std::uint32_t evAtom,
                                                             std::uint8_t evState,
                                                             std::uint16_t evSeq,
                                                             std::uint32_t selfWin,
                                                             std::uint32_t timestampAtom,
                                                             std::uint32_t requestSeq) noexcept {
    if (timestampAtom == 0u || evWin != selfWin || evAtom != timestampAtom) {
        return TimestampNotifyAction::NotTimestamp;
    }
    if (evState != 0u || !isSequenceAtLeast(evSeq, requestSeq)) {
        return TimestampNotifyAction::DiscardStale;
    }
    return TimestampNotifyAction::Accept;
}

// X11 measures requests in four-byte words. ChangeProperty needs six
// header words, plus one for the extended length with BIG-REQUESTS.
template<class T>
constexpr std::size_t x11PropertyCapacity(std::uint32_t requestWords) noexcept {
    static_assert(sizeof(T) == 1 || sizeof(T) == 2 || sizeof(T) == 4);
    if (!requestWords) requestWords = 4096; // Minimum X11 request capacity.
    const auto header = requestWords > 65535u ? 7u : 6u;
    if (requestWords <= header) return 0;
    const auto bytes = std::uint64_t(requestWords - header) * 4u;
    return static_cast<std::size_t>(std::min<std::uint64_t>(bytes / sizeof(T), UINT32_MAX));
}

template<class T, class Write>
void writeX11Property(std::uint32_t requestWords, std::span<const T> values, Write write) {
    const auto capacity = x11PropertyCapacity<T>(requestWords);
    if (!capacity) return;
    std::uint8_t mode = 0; // Replace, then append if the property exceeds the request limit.
    while (!values.empty()) {
        const auto count = std::min(capacity, values.size());
        write(mode, values.first(count));
        values = values.subspan(count);
        mode = 2;
    }
}

inline bool isAsciiDigits(std::string_view text) noexcept {
    if (text.empty()) return false;
    for (char c : text) {
        if (c < '0' || c > '9') return false;
    }
    return true;
}

inline std::string_view normalizeX11Display(std::string_view displayName) noexcept {
    const auto colon = displayName.rfind(':');
    if (colon == std::string_view::npos) return displayName;
    const auto afterColon = displayName.substr(colon + 1u);
    const auto dot = afterColon.find('.');
    if (dot == std::string_view::npos) return displayName;
    if (!isAsciiDigits(afterColon.substr(0u, dot)) ||
        !isAsciiDigits(afterColon.substr(dot + 1u))) {
        return displayName;
    }
    return displayName.substr(0u, colon + 1u + dot);
}

inline std::string makeX11ServerKey(std::string_view displayName, std::uint32_t rootWindow) {
    const auto normalized = normalizeX11Display(displayName);
    std::string key;
    key.reserve(normalized.size() + 12u);
    key.append(normalized);
    key.push_back('#');
    key.append(std::to_string(rootWindow));
    return key;
}

class LocalClipboardRegistry {
public:
    using Key = std::pair<std::string, std::uint32_t>;

    static std::shared_ptr<LocalClipboardRegistry> shared() {
        static auto reg = std::make_shared<LocalClipboardRegistry>();
        return reg;
    }

    void set(std::string_view serverKey, std::uint32_t win, std::string text) {
        if (win == 0u) return;
        std::lock_guard<std::mutex> lock(mutex_);
        entries_[Key{std::string(serverKey), win}] = std::move(text);
    }

    void erase(std::string_view serverKey, std::uint32_t win) {
        if (win == 0u) return;
        std::lock_guard<std::mutex> lock(mutex_);
        entries_.erase(Key{std::string(serverKey), win});
    }

    std::optional<std::string> find(std::string_view serverKey, std::uint32_t win) const {
        if (win == 0u) return std::nullopt;
        std::lock_guard<std::mutex> lock(mutex_);
        const auto it = entries_.find(Key{std::string(serverKey), win});
        if (it == entries_.end()) return std::nullopt;
        return it->second;
    }

private:
    mutable std::mutex mutex_;
    std::map<Key, std::string> entries_;
};

struct OutgoingIncrChunk {
    std::uint32_t target{};
    std::string data;
    bool finished{false};
    bool unsubscribeRequestor{false};
};

class OutgoingIncrManager {
public:
    static constexpr std::size_t kMaxConcurrent = 8u;
    static constexpr std::int64_t kExpiryMs = 5000;

    explicit OutgoingIncrManager(std::size_t maxPayloadBytes = kMaxTransferBytes) noexcept
        : maxPayloadBytes_(maxPayloadBytes) {}
    ~OutgoingIncrManager() { clear(); }
    OutgoingIncrManager(const OutgoingIncrManager&) = delete;
    OutgoingIncrManager& operator=(const OutgoingIncrManager&) = delete;

    std::size_t activeCount() const noexcept { return transfers_.size(); }
    bool busy(std::uint32_t requestor, std::uint32_t property) const noexcept {
        return std::ranges::any_of(transfers_, [requestor, property](const Transfer& t) {
            return t.requestor == requestor && t.property == property;
        });
    }
    bool hasSelection(std::uint32_t selection) const noexcept {
        return std::ranges::any_of(transfers_, [selection](const auto& transfer) {
            return transfer.selection == selection;
        });
    }
    std::size_t wipedBytes() const noexcept { return wipedBytes_; }

    std::size_t requestorActiveCount(std::uint32_t requestor) const noexcept {
        return std::size_t(std::count_if(transfers_.begin(), transfers_.end(),
                                         [requestor](const Transfer& t) noexcept {
                                             return t.requestor == requestor;
                                         }));
    }

    std::int64_t nextExpiryDelayMs(std::int64_t nowMs) const noexcept {
        if (transfers_.empty()) return 0;
        std::int64_t minRemain = kExpiryMs;
        for (const auto& t : transfers_) {
            const std::int64_t age = std::max<std::int64_t>(0, nowMs - t.lastActivityMs);
            minRemain = std::min(minRemain, std::max<std::int64_t>(1, kExpiryMs - age));
        }
        return minRemain;
    }

    void clear() noexcept {
        for (auto& t : transfers_) wipePayload(t.payload);
        transfers_.clear();
    }

    std::vector<std::uint32_t> cancelAll() {
        std::vector<std::uint32_t> requestors;
        for (auto& t : transfers_) {
            if (std::find(requestors.begin(), requestors.end(), t.requestor) == requestors.end()) {
                requestors.push_back(t.requestor);
            }
            wipePayload(t.payload);
        }
        transfers_.clear();
        return requestors;
    }

    std::vector<std::uint32_t> cancelSelection(std::uint32_t selection) {
        std::vector<std::uint32_t> removed;
        std::erase_if(transfers_, [&](Transfer& transfer) {
            if (transfer.selection != selection) return false;
            removed.push_back(transfer.requestor);
            wipePayload(transfer.payload);
            return true;
        });
        std::erase_if(removed, [&](auto id) { return requestorActiveCount(id) != 0; });
        return removed;
    }

    bool cancel(std::uint32_t requestor, std::uint32_t property) noexcept {
        const auto it = findTransfer(requestor, property);
        if (it == transfers_.end()) return false;
        wipePayload(it->payload);
        transfers_.erase(it);
        return requestorActiveCount(requestor) == 0u;
    }

    std::vector<std::uint32_t> expire(std::int64_t nowMs) {
        std::vector<std::uint32_t> candidates;
        std::erase_if(transfers_, [&](Transfer& t) {
            if (nowMs - t.lastActivityMs < kExpiryMs) return false;
            candidates.push_back(t.requestor);
            wipePayload(t.payload);
            return true;
        });
        std::vector<std::uint32_t> unsubscribed;
        for (std::uint32_t req : candidates) {
            if (requestorActiveCount(req) == 0 &&
                std::find(unsubscribed.begin(), unsubscribed.end(), req) == unsubscribed.end()) {
                unsubscribed.push_back(req);
            }
        }
        return unsubscribed;
    }

    bool begin(std::uint32_t requestor, std::uint32_t property, std::uint32_t target,
               std::string_view payload, std::size_t chunkSize, std::int64_t nowMs,
               std::uint32_t selection = 0) {
        if (!validBegin(requestor, property, payload, chunkSize)) return false;
        const auto it = findTransfer(requestor, property);
        if (it == transfers_.end() && transfers_.size() >= kMaxConcurrent) return false;
        Transfer next{requestor, property, target, std::string(payload), 0u, chunkSize, nowMs, selection};
        if (it != transfers_.end()) {
            wipePayload(it->payload);
            *it = std::move(next);
        } else {
            transfers_.push_back(std::move(next));
        }
        return true;
    }

    std::optional<OutgoingIncrChunk> nextChunk(std::uint32_t requestor, std::uint32_t property,
                                               std::int64_t nowMs) {
        const auto it = findTransfer(requestor, property);
        if (it == transfers_.end()) return std::nullopt;
        if (it->offset >= it->payload.size()) {
            const std::uint32_t target = it->target;
            wipePayload(it->payload);
            transfers_.erase(it);
            return OutgoingIncrChunk{target, {}, true, requestorActiveCount(requestor) == 0};
        }
        const std::size_t count = std::min(it->chunkSize, it->payload.size() - it->offset);
        OutgoingIncrChunk chunk{it->target, it->payload.substr(it->offset, count), false, false};
        it->offset += count;
        it->lastActivityMs = nowMs;
        return chunk;
    }

private:
    struct Transfer {
        std::uint32_t requestor{};
        std::uint32_t property{};
        std::uint32_t target{};
        std::string payload;
        std::size_t offset{};
        std::size_t chunkSize{};
        std::int64_t lastActivityMs{};
        std::uint32_t selection{};
    };

    void wipePayload(std::string& payload) noexcept {
        wipedBytes_ += payload.size();
        detail::wipeString(payload);
    }

    bool validBegin(std::uint32_t requestor, std::uint32_t property,
                    std::string_view payload, std::size_t chunkSize) const noexcept {
        return requestor != 0 && property != 0 && chunkSize > 0 &&
               !payload.empty() && payload.size() <= maxPayloadBytes_;
    }

    std::vector<Transfer>::iterator findTransfer(std::uint32_t requestor,
                                                 std::uint32_t property) noexcept {
        return std::find_if(transfers_.begin(), transfers_.end(),
                            [requestor, property](const Transfer& t) noexcept {
                                return t.requestor == requestor && t.property == property;
                            });
    }

    std::size_t maxPayloadBytes_;
    std::size_t wipedBytes_{0};
    std::vector<Transfer> transfers_;
};

class ClipPropertyPool {
public:
    static constexpr std::size_t kMaxSlots = 64u;
    enum class State : std::uint8_t { Free, Active, Unresolved };

    void addSlot(std::uint32_t atom) noexcept {
        if (atom == 0 || count_ >= kMaxSlots || find(atom) != nullptr) return;
        slots_[count_++] = Slot{atom, State::Free, 0u, 0u, false};
    }

    std::size_t size() const noexcept { return count_; }

    bool contains(std::uint32_t atom) const noexcept { return find(atom) != nullptr; }

    bool isActive(std::uint32_t atom) const noexcept {
        const Slot* slot = find(atom);
        return slot != nullptr && slot->state == State::Active;
    }

    bool isUnresolved(std::uint32_t atom) const noexcept {
        const Slot* slot = find(atom);
        return slot != nullptr && slot->state == State::Unresolved;
    }

    bool isIncrQuarantined(std::uint32_t atom) const noexcept {
        const Slot* slot = find(atom);
        return slot != nullptr && slot->state == State::Unresolved && slot->incrQuarantined;
    }

    bool hasReqTime(std::uint32_t reqTime) const noexcept {
        if (reqTime == 0u) return false;
        for (std::size_t i = 0; i < count_; ++i) {
            if (slots_[i].state != State::Free && slots_[i].reqTime == reqTime) return true;
        }
        return false;
    }

    template<class InternFn>
    std::uint32_t acquire(InternFn&& internFn, std::uint32_t reqTime = 0u,
                          std::uint32_t target = 0u) {
        for (std::size_t i = 0; i < count_; ++i) {
            if (slots_[i].state == State::Free) {
                slots_[i] = Slot{slots_[i].atom, State::Active, reqTime, target, false};
                return slots_[i].atom;
            }
        }
        if (count_ >= kMaxSlots) return 0u;
        const std::uint32_t fresh = internFn(count_);
        if (fresh == 0 || find(fresh) != nullptr) return 0u;
        slots_[count_++] = Slot{fresh, State::Active, reqTime, target, false};
        return fresh;
    }

    void markFree(std::uint32_t atom) noexcept {
        if (Slot* slot = find(atom)) resetSlot(*slot);
    }

    void markUnresolved(std::uint32_t atom) noexcept {
        if (Slot* slot = find(atom)) {
            slot->state = State::Unresolved;
            slot->incrQuarantined = false;
        }
    }

    void markIncrQuarantined(std::uint32_t atom) noexcept {
        if (Slot* slot = find(atom)) {
            slot->state = State::Unresolved;
            slot->reqTime = 0u;
            slot->target = 0u;
            slot->incrQuarantined = true;
        }
    }

    bool matchesActive(std::uint32_t atom, std::uint32_t property,
                       std::uint32_t time, std::uint32_t target) const noexcept {
        const Slot* slot = find(atom);
        if (!slot || slot->state != State::Active) return false;
        if (slot->target != target || slot->reqTime != time) return false;
        return property == 0u || property == slot->atom;
    }

    bool matchesUnresolvedNotify(std::uint32_t property, std::uint32_t time,
                                 std::uint32_t target) const noexcept {
        return findMatchingUnresolved(property, time, target) != nullptr;
    }

    bool resolveStale(std::uint32_t property, std::uint32_t time = 0u,
                      std::uint32_t target = 0u) noexcept {
        Slot* slot = findMatchingUnresolved(property, time, target);
        if (!slot) return false;
        resetSlot(*slot);
        return true;
    }

    bool quarantineIfUnresolvedIncr(std::uint32_t atom, bool isIncr) noexcept {
        Slot* slot = find(atom);
        if (!slot || slot->state != State::Unresolved || slot->incrQuarantined || !isIncr) {
            return false;
        }
        markIncrQuarantined(atom);
        return true;
    }

    bool resolveIncrQuarantined(std::uint32_t atom) noexcept {
        Slot* slot = find(atom);
        if (!slot || slot->state != State::Unresolved || !slot->incrQuarantined) return false;
        resetSlot(*slot);
        return true;
    }

    bool resolveIncrTerminator(std::uint32_t atom, std::uint32_t actualType,
                               bool empty) noexcept {
        if (actualType == 0u || !empty) return false;
        return resolveIncrQuarantined(atom);
    }

private:
    struct Slot {
        std::uint32_t atom{};
        State state{State::Free};
        std::uint32_t reqTime{};
        std::uint32_t target{};
        bool incrQuarantined{false};
    };

    static void resetSlot(Slot& slot) noexcept {
        slot.state = State::Free;
        slot.reqTime = 0u;
        slot.target = 0u;
        slot.incrQuarantined = false;
    }

    static bool slotMatchesUnresolved(const Slot& s, std::uint32_t property,
                                      std::uint32_t time, std::uint32_t target) noexcept {
        if (s.state != State::Unresolved || s.incrQuarantined) return false;
        if (s.reqTime != time || s.target != target) return false;
        return property == 0u ? (time != 0u) : (s.atom == property);
    }

    Slot* findMatchingUnresolved(std::uint32_t property, std::uint32_t time,
                                 std::uint32_t target) noexcept {
        if (property != 0u) {
            Slot* slot = find(property);
            return (slot && slotMatchesUnresolved(*slot, property, time, target)) ? slot : nullptr;
        }
        if (time == 0u) return nullptr;
        for (std::size_t i = 0; i < count_; ++i) {
            if (slotMatchesUnresolved(slots_[i], 0u, time, target)) return &slots_[i];
        }
        return nullptr;
    }

    const Slot* findMatchingUnresolved(std::uint32_t property, std::uint32_t time,
                                       std::uint32_t target) const noexcept {
        if (property != 0u) {
            const Slot* slot = find(property);
            return (slot && slotMatchesUnresolved(*slot, property, time, target)) ? slot : nullptr;
        }
        if (time == 0u) return nullptr;
        for (std::size_t i = 0; i < count_; ++i) {
            if (slotMatchesUnresolved(slots_[i], 0u, time, target)) return &slots_[i];
        }
        return nullptr;
    }

    Slot* find(std::uint32_t atom) noexcept {
        if (atom == 0) return nullptr;
        for (std::size_t i = 0; i < count_; ++i) {
            if (slots_[i].atom == atom) return &slots_[i];
        }
        return nullptr;
    }

    const Slot* find(std::uint32_t atom) const noexcept {
        if (atom == 0) return nullptr;
        for (std::size_t i = 0; i < count_; ++i) {
            if (slots_[i].atom == atom) return &slots_[i];
        }
        return nullptr;
    }

    std::array<Slot, kMaxSlots> slots_{};
    std::size_t count_{0};
};

struct XdndOffer {
    std::map<std::uint32_t, std::string> formats;
    std::optional<DragAction> listedActions;
    DragAction allowed{};

    template<class Resolve>
    void readTypes(std::span<const std::uint32_t> types, Resolve resolve) {
        for (auto type : types) {
            if (formats.size() == ClipboardMimeData::kMaxFormats) break;
            if (!type || formats.contains(type)) continue;
            auto name = resolve(type);
            if (!validMime(name)) continue;
            if (std::ranges::find(formats, name, &decltype(formats)::value_type::second) == formats.end())
                formats.emplace(type, std::move(name));
        }
    }

    void updateActions(DragAction proposed, DragChoice& choice, std::uint32_t uriList) {
        const auto next = listedActions.value_or(proposed);
        if (allowed == next) return;
        allowed = next;
        choice = {};
        if (formats.contains(uriList) && hasAction(allowed, DragAction::Copy))
            choice = {DragAction::Copy, std::string(uriMime)};
    }
};

struct XdndAtoms {
    std::uint32_t uriList{};
    std::uint32_t actionCopy{};
    std::array<std::uint32_t, 8> dropProps{};
};

struct XdndStatusReply {
    std::uint32_t sourceWindow{};
    bool accepted{false};
    std::uint32_t action{};
};

struct XdndFinishedReply {
    std::uint32_t sourceWindow{};
    bool accepted{false};
    std::uint32_t action{};
};

struct XdndEnterResult {
    bool needTypeList{false};
    std::uint32_t sourceWindow{};
    bool hasUriList{false};
    std::optional<XdndFinishedReply> supersededFinished{};
};

struct XdndDropAction {
    bool convertSelection{false};
    std::uint32_t sourceWindow{};
    std::uint32_t targetAtom{};
    std::uint32_t propertyAtom{};
    std::uint32_t timestamp{};
    std::uint64_t generation{};
    std::optional<XdndFinishedReply> immediateFinished;
};

class XdndStateMachine {
public:
    explicit XdndStateMachine(XdndAtoms atoms = {}) noexcept { setAtoms(atoms); }

    void setAtoms(XdndAtoms atoms) noexcept {
        atoms_ = atoms;
        for (std::size_t i = 0; i < dropSlots_.size(); ++i) {
            dropSlots_[i] = DropSlot{atoms_.dropProps[i], false, false, 0u};
        }
        nextDropSlot_ = 0u;
        hasQuarantinedZeroTimestamp_ = false;
    }

    void reset() noexcept {
        sourceWindow_ = 0;
        version_ = 0;
        lastTimestamp_ = 0;
        pendingDropTimestamp_ = 0;
        pendingDropProperty_ = 0;
        activeGeneration_ = 0;
        rootX_ = 0;
        rootY_ = 0;
        active_ = false;
        hasUriList_ = false;
        target_ = action_ = 0;
        accepted_ = false;
        awaitingSelection_ = false;
        activeIncr_ = false;
    }

    bool active() const noexcept { return active_; }
    bool hasUriList() const noexcept { return hasUriList_; }
    bool accepted() const noexcept { return accepted_; }
    bool awaitingSelection() const noexcept { return awaitingSelection_; }
    bool isActiveIncr() const noexcept { return activeIncr_; }
    void beginActiveIncr() noexcept {
        if (awaitingSelection_) activeIncr_ = true;
    }
    bool hasQuarantinedZeroTimestamp() const noexcept { return hasQuarantinedZeroTimestamp_; }
    std::uint32_t sourceWindow() const noexcept { return sourceWindow_; }
    std::uint32_t version() const noexcept { return version_; }
    std::uint32_t pendingDropProperty() const noexcept { return pendingDropProperty_; }
    std::uint32_t pendingDropTimestamp() const noexcept { return pendingDropTimestamp_; }
    std::uint64_t activeGeneration() const noexcept { return activeGeneration_; }
    std::int16_t rootX() const noexcept { return rootX_; }
    std::int16_t rootY() const noexcept { return rootY_; }

    bool isDropProperty(std::uint32_t prop) const noexcept {
        return prop != 0u && findSlot(prop) != nullptr;
    }

    bool shouldDeleteStaleDropProperty(std::uint32_t prop) const noexcept {
        const DropSlot* slot = findSlot(prop);
        return slot != nullptr && prop != pendingDropProperty_ && !slot->quarantined;
    }

    bool isDropPropertyQuarantined(std::uint32_t prop) const noexcept {
        const DropSlot* slot = findSlot(prop);
        return slot != nullptr && slot->quarantined;
    }

    bool isDropPropertyIncrQuarantined(std::uint32_t prop) const noexcept {
        const DropSlot* slot = findSlot(prop);
        return slot != nullptr && slot->quarantined && slot->incrQuarantined;
    }

    bool hasQuarantinedTimestamp(std::uint32_t ts) const noexcept {
        if (ts == 0u) return false;
        for (const auto& slot : dropSlots_) {
            if (slot.quarantined && slot.reqTimestamp == ts) return true;
        }
        return false;
    }

    bool matchesQuarantinedDropNotify(std::uint32_t prop,
                                      std::uint32_t timestamp) const noexcept {
        if (prop == 0u || prop == pendingDropProperty_) return false;
        const DropSlot* slot = findSlot(prop);
        return slot != nullptr && slot->quarantined && !slot->incrQuarantined &&
               slot->reqTimestamp == timestamp;
    }

    void markIncrQuarantined(std::uint32_t prop) noexcept {
        if (DropSlot* slot = findSlot(prop)) {
            if (awaitingSelection_ && prop == pendingDropProperty_) {
                slot->reqTimestamp = pendingDropTimestamp_;
            }
            slot->quarantined = true;
            slot->incrQuarantined = true;
        }
    }

    bool quarantineDropIfIncr(std::uint32_t prop, std::uint32_t timestamp,
                              bool isIncr) noexcept {
        if (!isIncr || !matchesQuarantinedDropNotify(prop, timestamp)) return false;
        markIncrQuarantined(prop);
        return true;
    }

    bool resolveStaleDropProperty(std::uint32_t prop, std::uint32_t timestamp) noexcept {
        if (prop == 0u) return resolveStaleDropRejection(timestamp);
        if (!matchesQuarantinedDropNotify(prop, timestamp)) return false;
        resetSlot(*findSlot(prop));
        return true;
    }

    bool resolveDropIncrTerminator(std::uint32_t prop, std::uint32_t actualType,
                                   bool empty) noexcept {
        if (actualType == 0u || !empty) return false;
        DropSlot* slot = findSlot(prop);
        if (!slot || !slot->quarantined || !slot->incrQuarantined) return false;
        resetSlot(*slot);
        return true;
    }

    bool matchesDropProperty(std::uint32_t prop) const noexcept {
        return awaitingSelection_ && prop != 0 && prop == pendingDropProperty_;
    }

    bool matchesSelectionNotify(std::uint32_t prop, std::uint32_t timestamp) const noexcept {
        if (!awaitingSelection_ || activeIncr_ || timestamp != pendingDropTimestamp_) return false;
        if (prop == 0u) return !(timestamp == 0u && hasQuarantinedZeroTimestamp_);
        return pendingDropProperty_ != 0u && prop == pendingDropProperty_;
    }

    bool needsDropTimestamp(std::uint32_t ts) const noexcept {
        return ts == 0u || hasQuarantinedTimestamp(ts);
    }

    bool needsDropTimestamp(const std::array<std::uint32_t, 5>& data) const noexcept {
        if (!active_ || awaitingSelection_ || data[0] != sourceWindow_ || !accepted_) {
            return false;
        }
        const std::uint32_t ts = version_ >= 1 ? data[2] : lastTimestamp_;
        return ts == 0u || collidesWithPendingOrQuarantined(ts);
    }

    std::optional<XdndFinishedReply> abortActiveSession(std::uint32_t src) noexcept {
        if (!active_ || src != sourceWindow_) return std::nullopt;
        quarantinePendingDrop();
        reset();
        return XdndFinishedReply{src, false, 0u};
    }

    XdndEnterResult onEnter(const std::array<std::uint32_t, 5>& data) noexcept {
        std::optional<XdndFinishedReply> superseded;
        if (awaitingSelection_ && sourceWindow_ != 0u) {
            superseded = XdndFinishedReply{sourceWindow_, false, 0u};
        }
        quarantinePendingDrop();
        reset();
        sourceWindow_ = data[0];
        version_ = (data[1] >> 24) & 0xffu;
        active_ = sourceWindow_ != 0;
        if (!active_) return {false, 0u, false, superseded};
        if ((data[1] & 1u) != 0) {
            return {true, sourceWindow_, false, superseded};
        }
        const std::array<std::uint32_t, 3> inlineTypes{data[2], data[3], data[4]};
        setTypeList(inlineTypes);
        return {false, sourceWindow_, hasUriList_, superseded};
    }

    bool setTypeList(std::span<const std::uint32_t> types) noexcept {
        if (!active_) return false;
        hasUriList_ = containsAtom(types, atoms_.uriList);
        choose(hasUriList_ ? atoms_.uriList : 0, atoms_.actionCopy);
        return hasUriList_;
    }

    void choose(std::uint32_t target, std::uint32_t action) noexcept {
        if (!active_ || awaitingSelection_) return;
        target_ = target;
        action_ = action;
        accepted_ = target && action;
    }

    std::uint32_t target() const noexcept { return target_; }

    std::optional<XdndStatusReply> onPosition(const std::array<std::uint32_t, 5>& data) noexcept {
        if (!active_ || data[0] != sourceWindow_) return std::nullopt;
        rootX_ = static_cast<std::int16_t>((data[2] >> 16) & 0xffffu);
        rootY_ = static_cast<std::int16_t>(data[2] & 0xffffu);
        lastTimestamp_ = data[3];
        return XdndStatusReply{sourceWindow_, accepted_, accepted_ ? action_ : 0u};
    }

    bool onLeave(std::uint32_t sourceWindow) noexcept {
        if (!active_ || sourceWindow != sourceWindow_) return false;
        quarantinePendingDrop();
        reset();
        return true;
    }

    std::optional<XdndDropAction> onDrop(const std::array<std::uint32_t, 5>& data,
                                         std::uint32_t fallbackTimestamp = 0u) noexcept {
        const std::uint32_t src = data[0];
        if (!active_ || awaitingSelection_ || src != sourceWindow_) return std::nullopt;
        if (!accepted_) {
            reset();
            return XdndDropAction{false, src, 0u, 0u, 0u, 0u, XdndFinishedReply{src, false, 0u}};
        }
        const std::uint32_t ts = resolveDropTimestamp(data, fallbackTimestamp);
        if (collidesWithPendingOrQuarantined(ts)) return std::nullopt;
        const std::uint32_t prop = allocateDropProperty();
        awaitingSelection_ = true;
        activeIncr_ = false;
        pendingDropTimestamp_ = ts;
        pendingDropProperty_ = prop;
        activeGeneration_ = dropGeneration_;
        return XdndDropAction{true, sourceWindow_, target_, prop, ts, activeGeneration_,
                              std::nullopt};
    }

    std::optional<XdndFinishedReply> onSelectionComplete(bool succeeded) noexcept {
        if (!awaitingSelection_) return std::nullopt;
        const std::uint32_t src = sourceWindow_;
        const std::uint32_t action = succeeded ? action_ : 0u;
        reset();
        return XdndFinishedReply{src, succeeded, action};
    }

private:
    struct DropSlot {
        std::uint32_t atom{};
        bool quarantined{false};
        bool incrQuarantined{false};
        std::uint32_t reqTimestamp{};
    };

    static bool containsAtom(std::span<const std::uint32_t> list, std::uint32_t target) noexcept {
        if (target == 0) return false;
        return std::find(list.begin(), list.end(), target) != list.end();
    }

    static void resetSlot(DropSlot& slot) noexcept {
        slot.quarantined = false;
        slot.incrQuarantined = false;
        slot.reqTimestamp = 0u;
    }

    bool collidesWithPendingOrQuarantined(std::uint32_t ts) const noexcept {
        if (ts == 0u) return false;
        return hasQuarantinedTimestamp(ts) || (awaitingSelection_ && pendingDropTimestamp_ == ts);
    }

    std::uint32_t resolveDropTimestamp(const std::array<std::uint32_t, 5>& data,
                                       std::uint32_t fallbackTimestamp) const noexcept {
        const std::uint32_t rawTs = version_ >= 1 ? data[2] : lastTimestamp_;
        if (fallbackTimestamp != 0u && (rawTs == 0u || collidesWithPendingOrQuarantined(rawTs))) {
            return fallbackTimestamp;
        }
        return rawTs;
    }

    DropSlot* findSlot(std::uint32_t prop) noexcept {
        if (prop == 0u) return nullptr;
        for (auto& slot : dropSlots_) {
            if (slot.atom == prop) return &slot;
        }
        return nullptr;
    }

    const DropSlot* findSlot(std::uint32_t prop) const noexcept {
        if (prop == 0u) return nullptr;
        for (const auto& slot : dropSlots_) {
            if (slot.atom == prop) return &slot;
        }
        return nullptr;
    }

    bool resolveStaleDropRejection(std::uint32_t timestamp) noexcept {
        if (timestamp == 0u) return false;
        for (auto& slot : dropSlots_) {
            if (slot.quarantined && !slot.incrQuarantined && slot.reqTimestamp == timestamp) {
                resetSlot(slot);
                return true;
            }
        }
        return false;
    }

    void quarantinePendingDrop() noexcept {
        if (!awaitingSelection_) return;
        if (pendingDropTimestamp_ == 0u) hasQuarantinedZeroTimestamp_ = true;
        if (DropSlot* slot = findSlot(pendingDropProperty_)) {
            slot->quarantined = true;
            slot->incrQuarantined = activeIncr_;
            slot->reqTimestamp = pendingDropTimestamp_;
        }
    }

    std::uint32_t allocateDropProperty() noexcept {
        const std::size_t n = dropSlots_.size();
        const std::size_t start = nextDropSlot_ % n;
        for (std::size_t offset = 0; offset < n; ++offset) {
            const std::size_t idx = (start + offset) % n;
            if (!dropSlots_[idx].quarantined) {
                nextDropSlot_ = (idx + 1u) % n;
                ++dropGeneration_;
                return dropSlots_[idx].atom;
            }
        }
        return 0u;
    }

    std::uint32_t target_{}, action_{};
    XdndAtoms atoms_{};
    std::array<DropSlot, 8> dropSlots_{};
    std::size_t nextDropSlot_{0};
    std::uint64_t dropGeneration_{0};
    std::uint32_t sourceWindow_{};
    std::uint32_t version_{};
    std::uint32_t lastTimestamp_{};
    std::uint32_t pendingDropTimestamp_{};
    std::uint32_t pendingDropProperty_{};
    std::uint64_t activeGeneration_{};
    std::int16_t rootX_{};
    std::int16_t rootY_{};
    bool active_{false};
    bool hasUriList_{false};
    bool accepted_{false};
    bool awaitingSelection_{false};
    bool activeIncr_{false};
    bool hasQuarantinedZeroTimestamp_{false};
};

#if defined(__linux__)
class LinuxThemeWatcher {
public:
    using Callback = std::function<void(const SystemThemeInfo&)>;
    using QueryFn = std::function<SystemThemeInfo()>;

    LinuxThemeWatcher() = default;
    ~LinuxThemeWatcher();
    LinuxThemeWatcher(const LinuxThemeWatcher&) = delete;
    LinuxThemeWatcher& operator=(const LinuxThemeWatcher&) = delete;

    // Watches configDir (or $XDG_CONFIG_HOME / ~/.config if empty) for kdeglobals
    // and configDir/dconf for user changes via Linux inotify.
    bool start(EventLoop& loop, Callback callback, std::string configDir = {},
               QueryFn queryFn = {});
    void stop();
    bool active() const noexcept { return inotifyFd_ >= 0; }
    bool watchingDconf() const noexcept { return dconfWd_ >= 0; }

private:
    bool attachDconfWatch();
    void detachDconfWatch(bool alreadyIgnored);
    bool handleDconfWatchInvalidated(std::uint32_t mask);
    void handleReadable();
    bool scanInotifyBuffer(const char* buffer, std::size_t len);
    bool matchesWatchedFile(int wd, std::uint32_t mask, std::string_view name);
    void refreshTheme();
    SystemThemeInfo queryWatchedTheme() const;

    EventLoop* loop_{};
    EventLoop::FdWatchId watchId_{};
    int inotifyFd_{-1};
    int configWd_{-1};
    int dconfWd_{-1};
    std::string configDir_;
    bool customDir_{false};
    Callback callback_;
    QueryFn queryFn_;
    SystemThemeInfo lastInfo_{};
    bool hasLast_{false};
};
#endif

} // namespace nuski::window::detail
