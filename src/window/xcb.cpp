// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#if defined(__linux__) || defined(__FreeBSD__) || defined(__OpenBSD__)
#include "window_base.h"
#include "platform_logic.h"
#include "xkb_helper.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <dlfcn.h>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <poll.h>
#include <span>
#include <string>
#include <unistd.h>
#include <utility>
#include <vector>

namespace nuski::window {
namespace {
using Byte = std::uint8_t;
using Word = std::uint16_t;
using Id = std::uint32_t;
using Coord = std::int16_t;

// Core XCB ABI. No xcb-util, libxkbcommon-x11, or Xlib dependency.
struct Connection;
struct Setup;
struct Screen {
    Id root, colormap, white, black, masks;
    Word width, height, widthMm, heightMm, minMaps, maxMaps;
    Id visual;
    Byte backing, saveUnders, depth, depths;
};
struct Iterator { Screen* screen; int remaining, index; };
struct Cookie { unsigned sequence; };
struct AtomNameReply {
    Byte response, pad;
    Word sequence;
    Id length;
    Word size;
    Byte reserved[22];
};
static_assert(sizeof(AtomNameReply) == 32);
struct AtomReply { Byte response, pad; Word sequence; Id length, atom; };
struct WindowAttributesReply { Byte prefix[32]; Id allEventMasks; };
struct GetPropertyReply {
    Byte response, format;
    Word sequence;
    Id length, type, bytesAfter, valueLen;
    Byte pad[12];
};
struct SelectionOwnerReply { Byte response, pad; Word sequence; Id length, owner; };
struct TranslateCoordsReply {
    Byte response, sameScreen;
    Word sequence;
    Id length, child;
    Coord dstX, dstY;
};
struct Event {
    Byte type, detail;
    Word sequence;
    Id time, root, window, child;
    Coord rootX, rootY, x, y;
    Word state;
    Byte mode, flags;
};
struct FocusEventX11 {
    Byte type, detail;
    Word sequence;
    Id event;
    Byte mode;
    Byte pad[3];
};
struct DestroyNotify {
    Byte type, pad;
    Word sequence;
    Id event, window;
};
struct UnmapNotify {
    Byte type, pad;
    Word sequence;
    Id event, window;
    Byte fromConfigure, padding[19];
};
struct Configure {
    Byte type, pad;
    Word sequence;
    Id event, window, above;
    Coord x, y;
    Word width, height;
};
struct PropertyNotify {
    Byte type, pad;
    Word sequence;
    Id window, atom, time;
    Byte state;
};
struct SelectionClear {
    Byte type, pad;
    Word sequence;
    Id time, owner, selection;
};
struct SelectionRequest {
    Byte type, pad;
    Word sequence;
    Id time, owner, requestor, selection, target, property;
};
struct SelectionNotify {
    Byte type, pad;
    Word sequence;
    Id time, requestor, selection, target, property;
    Byte pad2[8]{};
};
struct ClientMessage {
    Byte type, format;
    Word sequence;
    Id window, atom, data[5];
};

static_assert(sizeof(Screen) == 40 && offsetof(Event, state) == 28);
static_assert(offsetof(Event, mode) == 30 && sizeof(Event) == 32);
static_assert(offsetof(FocusEventX11, event) == 4 && offsetof(FocusEventX11, mode) == 8);
static_assert(offsetof(DestroyNotify, window) == 8);
static_assert(sizeof(UnmapNotify) == 32 && offsetof(UnmapNotify, fromConfigure) == 12);
static_assert(sizeof(ClientMessage) == 32 && sizeof(SelectionNotify) == 32);
static_assert(sizeof(GetPropertyReply) == 32 && offsetof(PropertyNotify, state) == 16);
static_assert(offsetof(SelectionClear, selection) == 12 && offsetof(SelectionRequest, property) == 24);
static_assert(offsetof(SelectionOwnerReply, owner) == 8 && offsetof(TranslateCoordsReply, dstY) == 14);

struct Api {
    void* lib{};
    Connection* (*connect)(const char*, int*){};
    void (*disconnect)(Connection*){};
    int (*error)(Connection*){};
    int (*fd)(Connection*){};
    const Setup* (*setup)(Connection*){};
    Iterator (*roots)(const Setup*){};
    void (*next)(Iterator*){};
    Id (*generate)(Connection*){};
    Cookie (*create)(Connection*, Byte, Id, Id, Coord, Coord, Word, Word, Word, Word, Id, Id, const void*){};
    Cookie (*gc)(Connection*, Id, Id, Id, const void*){};
    Cookie (*destroy)(Connection*, Id){};
    Cookie (*freeGc)(Connection*, Id){};
    Cookie (*map)(Connection*, Id){};
    Cookie (*unmap)(Connection*, Id){};
    Cookie (*property)(Connection*, Byte, Id, Id, Id, Byte, Id, const void*){};
    Cookie (*getProperty)(Connection*, Byte, Id, Id, Id, Id, Id){};
    GetPropertyReply* (*getPropertyReply)(Connection*, Cookie, void**){};
    void* (*getPropertyValue)(const GetPropertyReply*){};
    int (*getPropertyLength)(const GetPropertyReply*){};
    Cookie (*deleteProperty)(Connection*, Id, Id){};
    Cookie (*changeAttributes)(Connection*, Id, Id, const void*){};
    Cookie (*configureWindow)(Connection*, Id, Word, const void*){};
    Cookie (*getAttributes)(Connection*, Id){};
    WindowAttributesReply* (*attributesReply)(Connection*, Cookie, void**){};
    Cookie (*ungrabPointer)(Connection*, Id){};
    Cookie (*sendEvent)(Connection*, Byte, Id, Id, const char*){};
    Cookie (*setSelectionOwner)(Connection*, Id, Id, Id){};
    Cookie (*getSelectionOwner)(Connection*, Id){};
    SelectionOwnerReply* (*getSelectionOwnerReply)(Connection*, Cookie, void**){};
    Cookie (*convertSelection)(Connection*, Id, Id, Id, Id, Id){};
    Cookie (*openFont)(Connection*, Id, Word, const char*){};
    Cookie (*closeFont)(Connection*, Id){};
    Cookie (*createPixmap)(Connection*, Byte, Id, Id, Word, Word){};
    Cookie (*freePixmap)(Connection*, Id){};
    Cookie (*createCursor)(Connection*, Id, Id, Id, Word, Word, Word, Word, Word, Word, Word, Word){};
    Cookie (*createGlyphCursor)(Connection*, Id, Id, Id, Word, Word, Word, Word, Word, Word, Word, Word){};
    Cookie (*freeCursor)(Connection*, Id){};
    Cookie (*translateCoords)(Connection*, Id, Id, Coord, Coord){};
    TranslateCoordsReply* (*translateCoordsReply)(Connection*, Cookie, void**){};
    Cookie (*intern)(Connection*, Byte, Word, const char*){};
    Cookie (*atomName)(Connection*, Id){};
    AtomNameReply* (*atomNameReply)(Connection*, Cookie, void**){};
    AtomReply* (*reply)(Connection*, Cookie, void**){};
    Cookie (*put)(Connection*, Byte, Id, Id, Word, Word, Coord, Coord, Byte, Byte, Id, const Byte*){};
    void* (*poll)(Connection*){};
    void* (*check)(Connection*, Cookie){};
    int (*flush)(Connection*){};
    Id (*maxRequestLength)(Connection*){};

    ~Api() { if (lib) dlclose(lib); }
    bool init() {
        lib = dlopen("libxcb.so.1", RTLD_NOW | RTLD_LOCAL);
        if (!detail::loadDlSymbols(lib, {
                {"xcb_connect", &connect}, {"xcb_disconnect", &disconnect},
                {"xcb_connection_has_error", &error}, {"xcb_get_file_descriptor", &fd},
                {"xcb_get_setup", &setup}, {"xcb_setup_roots_iterator", &roots},
                {"xcb_screen_next", &next}, {"xcb_generate_id", &generate},
                {"xcb_create_window_checked", &create}, {"xcb_create_gc_checked", &gc},
                {"xcb_destroy_window", &destroy}, {"xcb_free_gc", &freeGc},
                {"xcb_map_window", &map}, {"xcb_unmap_window", &unmap},
                {"xcb_change_property", &property}, {"xcb_get_property", &getProperty},
                {"xcb_get_property_reply", &getPropertyReply},
                {"xcb_get_property_value", &getPropertyValue},
                {"xcb_get_property_value_length", &getPropertyLength},
                {"xcb_delete_property", &deleteProperty},
                {"xcb_change_window_attributes", &changeAttributes},
                {"xcb_configure_window", &configureWindow},
                {"xcb_get_window_attributes", &getAttributes},
                {"xcb_get_window_attributes_reply", &attributesReply},
                {"xcb_ungrab_pointer", &ungrabPointer},
                {"xcb_send_event", &sendEvent},
                {"xcb_set_selection_owner", &setSelectionOwner},
                {"xcb_get_selection_owner", &getSelectionOwner},
                {"xcb_get_selection_owner_reply", &getSelectionOwnerReply},
                {"xcb_convert_selection", &convertSelection},
                {"xcb_open_font", &openFont}, {"xcb_close_font", &closeFont},
                {"xcb_create_pixmap", &createPixmap}, {"xcb_free_pixmap", &freePixmap},
                {"xcb_create_cursor", &createCursor},
                {"xcb_create_glyph_cursor", &createGlyphCursor}, {"xcb_free_cursor", &freeCursor},
                {"xcb_translate_coordinates", &translateCoords},
                {"xcb_translate_coordinates_reply", &translateCoordsReply},
                {"xcb_get_atom_name", &atomName}, {"xcb_get_atom_name_reply", &atomNameReply},
                {"xcb_intern_atom", &intern}, {"xcb_intern_atom_reply", &reply},
                {"xcb_put_image", &put}, {"xcb_poll_for_event", &poll},
                {"xcb_request_check", &check}, {"xcb_flush", &flush},
            })) {
            return false;
        }
        if (void* sym = dlsym(lib, "xcb_get_maximum_request_length")) {
            std::memcpy(&maxRequestLength, &sym, sizeof maxRequestLength);
        }
        return true;
    }
};

struct Atoms {
    Id protocols{}, deletion{}, titleAtom{}, icon{}, utf8{};
    Id netWmPid{}, activeWindow{}, plain{}, utf8Plain{}, html{};
    Id xkbRulesNames{}, resourceManager{};
    Id clipboard{}, targets{}, incr{}, timestampProp{}, png{};
    Id workArea{}, currentDesktop{}, supportingWm{}, motifHints{};
    Id moveResize{}, wmState{}, wmChangeState{}, netWmState{};
    Id netWmWindowType{}, netWmWindowTypeNotification{};
    Id netWmStateAbove{}, netWmStateSkipTaskbar{}, netWmStateSkipPager{};
    Id netWmUserTime{}, wmHints{}, wmNormalHints{};
    Id netWmMaxVert{}, netWmMaxHorz{}, netWmFullscreen{}, netWmHidden{};
    Id xdndAware{}, xdndProxy{}, xdndEnter{}, xdndPosition{}, xdndStatus{};
    Id xdndLeave{}, xdndDrop{}, xdndFinished{}, xdndTypeList{};
    Id xdndSelection{}, xdndActionCopy{}, uriList{}, actionMove{}, actionLink{}, actionList{};
    std::array<Id, 8> xdndProps{};
};

class XcbWindow;

struct ScopedEvent {
    void* data{};
    explicit ScopedEvent(void* event) noexcept : data(event) {}
    ~ScopedEvent() { std::free(data); }
    ScopedEvent(const ScopedEvent&) = delete;
    ScopedEvent& operator=(const ScopedEvent&) = delete;
    void* get() const noexcept { return data; }
    void* release() noexcept { return std::exchange(data, nullptr); }
    void reset(void* event) noexcept {
        if (data != event) std::free(data);
        data = event;
    }
};

struct XcbDisplay : WeakAnchor, std::enable_shared_from_this<XcbDisplay> {
    EventLoop& loop;
    Api api;
    Connection* conn{};
    Screen* selected{};
    std::string serverKey_;
    EventLoop::FdWatchId watch{};
    std::unordered_map<Id, XcbWindow*> windows;
    bool scheduled{};
    std::deque<void*> deferred;
#if defined(__linux__)
    detail::LinuxThemeWatcher themeWatcher_;
    void themeChanged(const SystemThemeInfo& info);
#endif

    explicit XcbDisplay(EventLoop& owner) : loop(owner) {}
    ~XcbDisplay() {
        detachLifetime();
#if defined(__linux__)
        themeWatcher_.stop();
#endif
        if (watch) loop.removeFdWatch(watch);
        for (auto* event : deferred) std::free(event);
        if (conn) api.disconnect(conn);
    }
    static std::string currentDisplayName() {
        const char* env = std::getenv("DISPLAY");
        return env ? std::string(env) : std::string{};
    }
    Screen* selectScreen(int screenIndex, Id& serverRoot) const {
        auto roots = api.roots(api.setup(conn));
        if (!roots.remaining || !roots.screen) return nullptr;
        serverRoot = roots.screen->root;
        while (roots.remaining && screenIndex-- > 0) api.next(&roots);
        return roots.remaining ? roots.screen : nullptr;
    }
    bool hasWindowManager() const {
        // A window manager takes SubstructureRedirect on the screen's root, including pre-EWMH WMs.
        constexpr Id substructureRedirect = 1u << 20;
        auto* reply = api.attributesReply(conn, api.getAttributes(conn, selected->root), nullptr);
        const bool managed = reply && (reply->allEventMasks & substructureRedirect);
        std::free(reply);
        return managed;
    }
    bool init() {
        int screen = 0;
        if (!api.init()) return false;
        const std::string displayName = currentDisplayName();
        conn = api.connect(displayName.empty() ? nullptr : displayName.c_str(), &screen);
        if (!conn || api.error(conn)) return false;
        Id serverRoot = 0u;
        selected = selectScreen(screen, serverRoot);
        if (!selected) return false;
        serverKey_ = detail::makeX11ServerKey(displayName, serverRoot);
        watch = loop.addFdWatch(api.fd(conn), true, [this] { drain(); });
#if defined(__linux__)
        themeWatcher_.start(loop, [this](const SystemThemeInfo& info) { themeChanged(info); });
#endif
        return watch != 0;
    }

    Id internAtom(const char* name) const {
        auto* reply = api.reply(conn, api.intern(conn, 0, Word(std::strlen(name)), name), nullptr);
        if (!reply) return 0;
        const Id value = reply->atom;
        std::free(reply);
        return value;
    }
    std::optional<Id> readWindowId(Id window, Id property) const {
        if (!conn || !window || !property) return std::nullopt;
        constexpr Id windowType = 33;
        auto* reply = api.getPropertyReply(
            conn, api.getProperty(conn, 0, window, property, windowType, 0, 1), nullptr);
        if (!reply) return std::nullopt;
        std::optional<Id> result;
        if (reply->type == windowType && reply->format == 32 && api.getPropertyLength(reply) == 4 &&
            reply->bytesAfter == 0) {
            Id value{};
            std::memcpy(&value, api.getPropertyValue(reply), sizeof value);
            result = value;
        }
        std::free(reply);
        return result;
    }
    bool supportsNotificationType() {
        if (!selected) return false;
        const Id supporting = internAtom("_NET_SUPPORTING_WM_CHECK");
        const auto manager = readWindowId(selected->root, supporting);
        const bool ok = manager && readWindowId(*manager, supporting) == manager;
        scheduleDrain();
        return ok;
    }

    void scheduleDrain() {
        if (scheduled) return;
        scheduled = loop.post(WeakRef<XcbDisplay>(*this), [](XcbDisplay& display) {
            display.scheduled = false;
            display.drain();
        });
    }
    void* nextEvent() {
        if (deferred.empty()) return api.poll(conn);
        auto* data = deferred.front();
        deferred.pop_front();
        return data;
    }
    void* peekEvent() {
        if (deferred.empty()) {
            if (void* polled = api.poll(conn)) deferred.push_back(polled);
        }
        return deferred.empty() ? nullptr : deferred.front();
    }
    // Core X11 events place the destination at byte 4, 8 or 12.
    static Id destination(void* data, int type) {
        if (type >= 2 && type <= 8) return static_cast<Event*>(data)->window;
        if (type == 17) return static_cast<DestroyNotify*>(data)->window;
        if (type == 22) return static_cast<Configure*>(data)->window;
        if (type == 29) return static_cast<SelectionClear*>(data)->owner;
        if (type == 30) return static_cast<SelectionRequest*>(data)->owner;
        if (type == 31) return static_cast<SelectionNotify*>(data)->requestor;
        Id target;
        std::memcpy(&target, static_cast<Byte*>(data) + 4, sizeof target);
        return target;
    }
    std::vector<WeakRef<XcbWindow>> snapshotWindows() const;
    void* coalesceConfigure(void* data);
    bool tryConsumeAutoRepeat(void* data);
    void route(void* data);
    void dispatchEvent(void* data);
    void drain();
};

// Local paste must not wait on a selection request to the same event loop.
// Borrow the owner's buffer so there is only one persistent copy to wipe.
// Readers copy under the lock, and the owner erases before modifying the buffer.
class LocalSelections {
    std::mutex mutex_;
    std::map<detail::LocalClipboardRegistry::Key, const ClipboardMimeData*> entries_;

public:
    static std::shared_ptr<LocalSelections> shared() {
        static auto registry = std::make_shared<LocalSelections>();
        return registry;
    }
    static std::shared_ptr<LocalSelections> primary() {
        static auto registry = std::make_shared<LocalSelections>();
        return registry;
    }
    void set(const std::string& server, Id id, const ClipboardMimeData& data) {
        std::lock_guard lock(mutex_);
        entries_[{server, id}] = &data;
    }
    void erase(const std::string& server, Id id) {
        std::lock_guard lock(mutex_);
        entries_.erase({server, id});
    }
    std::optional<ClipboardMimeData> find(const std::string& server, Id id,
                                          std::span<const std::string_view> types) {
        std::lock_guard lock(mutex_);
        const auto it = entries_.find({server, id});
        if (it == entries_.end()) return std::nullopt;
        return detail::preferredData(*it->second, types);
    }
};

class XcbWindow final : public detail::MimeWindow {
    friend struct XcbDisplay;
    std::shared_ptr<XcbDisplay> session;
    Api& api;
    Connection* conn;
    Id owner{};
    Coord originX{}, originY{};
    MultiClickTracker clicks_;
    detail::XkbHelper xkb_;
    detail::XdndStateMachine xdnd_;
    detail::IncrBuffer xdndIncr_{ClipboardMimeData::kMaxBytes};
    mutable detail::OutgoingIncrManager outgoingIncr_{ClipboardMimeData::kMaxBytes};
    mutable detail::ClipPropertyPool clipPool_;
    std::shared_ptr<LocalSelections> clipboardRegistry_{LocalSelections::shared()};
    std::shared_ptr<LocalSelections> primaryRegistry_{LocalSelections::primary()};
    Atoms atoms_{};
    Id id{}, gc{}, root_{}, cursorFont_{};
    std::string serverKey_;
    std::array<Id, detail::xcbGlyphs.size()> cursors_{};
    Id hiddenCursor_{};
    Byte depth{};
    bool clipboardOwnerTimeUnknown_{false};
    ClipboardMimeData selection_;
    OutboundDragRequest outbound_;
    detail::DeferredSends deferred_{*loop_};
    std::uint64_t dragGeneration_{};
    using Formats = std::map<Id, std::string>;
    Formats clipFormats_, dragFormats_, primaryFormats_;
    static constexpr Id xaPrimary = 1;
    ClipboardMimeData primary_;
    Id primaryTime_{};
    detail::XdndOffer incoming_;
    detail::DragChoice choice_;
    EventLoop::TimerId dropTimer_{}, dragTimer_{};
    Event pointerEvent_{};
    Byte pressedButton_{};
    Id lastInputTime_{};
    struct Outbound {
        Id target{}, destination{}, version{}, time{};
        DragAction allowed{}, accepted{};
        bool pending{}, dirty{}, released{}, dropped{}, finished{}, ending{};
    } drag_;
    bool mapped_{}, managed_{}, obscured_{};
    std::optional<Configure> pendingMapConfigure_;
    std::vector<Id> pendingMapIcon_;
    gfx::RectF workAreaPx_{};
    bool icccmIconic_{false}, ewmhHidden_{false};
    Id clipboardOwnerTime_{0u};
    float baseScale_{1.0f};
    float dropX_{}, dropY_{};
    mutable EventLoop::TimerId incrPruneTimer_{0};
    mutable Id lastServerTime_{0};

    struct DrainGuard {
        const XcbWindow* window;
        ~DrainGuard() {
            if (window) window->session->scheduleDrain();
        }
    };

    Id atom(const char* name) const {
        auto* r = api.reply(conn, api.intern(conn, 0, Word(std::strlen(name)), name), nullptr);
        if (!r) return 0;
        const auto value = r->atom;
        std::free(r);
        return value;
    }
    void initAtoms() {
        struct Entry { const char* name; Id Atoms::*slot; };
        static constexpr Entry table[] = {
            {"WM_PROTOCOLS", &Atoms::protocols},
            {"WM_DELETE_WINDOW", &Atoms::deletion},
            {"_NET_WM_NAME", &Atoms::titleAtom},
            {"_NET_WM_ICON", &Atoms::icon},
            {"_NET_WM_PID", &Atoms::netWmPid},
            {"UTF8_STRING", &Atoms::utf8},
            {"_XKB_RULES_NAMES", &Atoms::xkbRulesNames},
            {"RESOURCE_MANAGER", &Atoms::resourceManager},
            {"_NET_ACTIVE_WINDOW", &Atoms::activeWindow},
            {"text/plain", &Atoms::plain},
            {"text/plain;charset=utf-8", &Atoms::utf8Plain},
            {"text/html", &Atoms::html},
            {"XdndActionMove", &Atoms::actionMove},
            {"XdndActionLink", &Atoms::actionLink},
            {"XdndActionList", &Atoms::actionList},
            {"CLIPBOARD", &Atoms::clipboard},
            {"image/png", &Atoms::png},
            {"_NET_WORKAREA", &Atoms::workArea},
            {"_NET_SUPPORTING_WM_CHECK", &Atoms::supportingWm},
            {"_MOTIF_WM_HINTS", &Atoms::motifHints},
            {"_NET_CURRENT_DESKTOP", &Atoms::currentDesktop},
            {"TARGETS", &Atoms::targets},
            {"INCR", &Atoms::incr},
            {"NUSKI_TIMESTAMP", &Atoms::timestampProp},
            {"_NET_WM_MOVERESIZE", &Atoms::moveResize},
            {"WM_STATE", &Atoms::wmState},
            {"WM_CHANGE_STATE", &Atoms::wmChangeState},
            {"_NET_WM_STATE", &Atoms::netWmState},
            {"_NET_WM_WINDOW_TYPE", &Atoms::netWmWindowType},
            {"_NET_WM_WINDOW_TYPE_NOTIFICATION", &Atoms::netWmWindowTypeNotification},
            {"_NET_WM_STATE_ABOVE", &Atoms::netWmStateAbove},
            {"_NET_WM_STATE_SKIP_TASKBAR", &Atoms::netWmStateSkipTaskbar},
            {"_NET_WM_STATE_SKIP_PAGER", &Atoms::netWmStateSkipPager},
            {"_NET_WM_USER_TIME", &Atoms::netWmUserTime},
            {"WM_HINTS", &Atoms::wmHints},
            {"WM_NORMAL_HINTS", &Atoms::wmNormalHints},
            {"_NET_WM_STATE_MAXIMIZED_VERT", &Atoms::netWmMaxVert},
            {"_NET_WM_STATE_MAXIMIZED_HORZ", &Atoms::netWmMaxHorz},
            {"_NET_WM_STATE_FULLSCREEN", &Atoms::netWmFullscreen},
            {"_NET_WM_STATE_HIDDEN", &Atoms::netWmHidden},
            {"XdndAware", &Atoms::xdndAware},
            {"XdndProxy", &Atoms::xdndProxy},
            {"XdndEnter", &Atoms::xdndEnter},
            {"XdndPosition", &Atoms::xdndPosition},
            {"XdndStatus", &Atoms::xdndStatus},
            {"XdndLeave", &Atoms::xdndLeave},
            {"XdndDrop", &Atoms::xdndDrop},
            {"XdndFinished", &Atoms::xdndFinished},
            {"XdndTypeList", &Atoms::xdndTypeList},
            {"XdndSelection", &Atoms::xdndSelection},
            {"XdndActionCopy", &Atoms::xdndActionCopy},
            {"text/uri-list", &Atoms::uriList},
        };
        for (const auto& entry : table) atoms_.*entry.slot = atom(entry.name);
        for (std::size_t i = 0; i < 8u; ++i) {
            const std::string name = "NUSKI_CLIP_" + std::to_string(i);
            clipPool_.addSlot(atom(name.c_str()));
        }
        static constexpr const char* kXdndPropNames[8] = {
            "NUSKI_XDND_0", "NUSKI_XDND_1", "NUSKI_XDND_2", "NUSKI_XDND_3",
            "NUSKI_XDND_4", "NUSKI_XDND_5", "NUSKI_XDND_6", "NUSKI_XDND_7",
        };
        for (std::size_t i = 0; i < atoms_.xdndProps.size(); ++i) {
            atoms_.xdndProps[i] = atom(kXdndPropNames[i]);
        }
    }
    bool checked(Cookie cookie) {
        void* error = api.check(conn, cookie);
        if (!error) return true;
        std::free(error);
        return false;
    }
    static std::int64_t nowMs() noexcept {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::steady_clock::now().time_since_epoch())
            .count();
    }
    std::size_t selectionChunkSize() const noexcept {
        std::size_t maxReqBytes = 65536u;
        if (conn && api.maxRequestLength) {
            const Id words = api.maxRequestLength(conn);
            if (words > 0) maxReqBytes = std::size_t(words) * 4u;
        }
        return std::min<std::size_t>(std::max<std::size_t>(maxReqBytes / 4u, 4096u), 65536u);
    }
    // A property change is visible immediately. Keep icons and other window
    // metadata in a single request whenever the server permits it.
    template<class T>
    void writePropertyChunks(Id property, Id type, std::span<const T> values) const {
        constexpr Byte format = sizeof(T) * 8u;
        const auto limit = api.maxRequestLength ? api.maxRequestLength(conn) : 0u;
        detail::writeX11Property(limit, values, [&](Byte mode, std::span<const T> chunk) {
            api.property(conn, mode, id, property, type, format, Id(chunk.size()), chunk.data());
        });
    }
    void deleteProperty(Id win, Id prop) const {
        if (!conn || !win || !prop) return;
        api.deleteProperty(conn, win, prop);
        api.flush(conn);
    }
    static bool isPropertyOversized(const GetPropertyReply& r, int len, std::size_t limit) noexcept {
        return r.bytesAfter > 0 || len < 0 || std::size_t(len) > limit;
    }
    std::optional<std::string> extractPropertyBytes(const GetPropertyReply& r,
                                                    Id win, Id prop, bool del, std::size_t limit) const {
        const int len = api.getPropertyLength(&r);
        if (isPropertyOversized(r, len, limit)) {
            if (del && r.bytesAfter > 0) deleteProperty(win, prop);
            return std::nullopt;
        }
        if (len == 0) return std::string{};
        return std::string(static_cast<const char*>(api.getPropertyValue(&r)), std::size_t(len));
    }
    std::optional<std::string> readProperty(Id win, Id prop, Id reqType, bool del,
                                            Id& actualType, std::size_t limit = detail::kMaxTransferBytes) const {
        actualType = 0;
        if (!conn || !win || !prop) return std::nullopt;
        const Id maxWords = static_cast<Id>((limit / 4u) + 1u);
        auto* r = api.getPropertyReply(
            conn, api.getProperty(conn, del ? 1 : 0, win, prop, reqType, 0, maxWords), nullptr);
        if (!r) return std::nullopt;
        actualType = r->type;
        auto out = extractPropertyBytes(*r, win, prop, del, limit);
        if (del && r->length <= maxWords) detail::wipeBytes(r + 1, std::size_t(r->length) * 4);
        std::free(r);
        return out;
    }
    std::vector<Id> readPropertyAtoms(Id win, Id prop, Id reqType,
                                      std::size_t limit = detail::kMaxTransferBytes) const {
        Id actualType{};
        const auto bytes = readProperty(win, prop, reqType, false, actualType, limit);
        if (!bytes || (reqType && actualType != reqType) || bytes->size() % sizeof(Id)) return {};
        std::vector<Id> values(bytes->size() / sizeof(Id));
        if (!values.empty()) std::memcpy(values.data(), bytes->data(), values.size() * sizeof(Id));
        return values;
    }
    void sendClientMessage(Id dest, Id targetWin, Id atomId, Id eventMask,
                           const std::array<Id, 5>& data) {
        if (!conn || !dest || !atomId) return;
        ClientMessage msg{};
        msg.type = 33;
        msg.format = 32;
        msg.window = targetWin;
        msg.atom = atomId;
        for (std::size_t i = 0; i < 5; ++i) msg.data[i] = data[i];
        api.sendEvent(conn, 0, dest, eventMask, reinterpret_cast<const char*>(&msg));
        api.flush(conn);
    }
    void loadXkbKeymap() {
        Id type{};
        const auto raw = readProperty(root_, atoms_.xkbRulesNames, 31u, false, type);
        if (!raw) {
            xkb_.keymapFromNames(nullptr, nullptr, nullptr, nullptr, nullptr);
            return;
        }
        const auto names = detail::parseXkbRulesNames(*raw);
        xkb_.keymapFromNames(names[0].c_str(), names[1].c_str(), names[2].c_str(),
                             names[3].c_str(), names[4].c_str());
    }
    std::optional<float> queryRootDpiScale() const {
        if (!conn || !root_) return std::nullopt;
        const Id resAtom = atoms_.resourceManager ? atoms_.resourceManager : atom("RESOURCE_MANAGER");
        if (!resAtom) return std::nullopt;
        Id type{};
        const auto raw = readProperty(root_, resAtom, 31u, false, type);
        if (!raw || type == 0u) return std::nullopt;
        return detail::parseXftDpi(*raw);
    }
    static std::optional<float> queryEnvDpiScale() noexcept {
        for (const char* name : {"GDK_SCALE", "QT_SCALE_FACTOR"}) {
            const char* raw = std::getenv(name);
            if (!raw || !*raw) continue;
            if (const auto parsed = detail::parsePositiveFloat(detail::trimAsciiWs(raw))) {
                return detail::validScale(*parsed);
            }
        }
        return std::nullopt;
    }
    float resolveDpiScale() const {
        if (const auto rootScale = queryRootDpiScale()) return detail::validScale(*rootScale);
        if (const auto envScale = queryEnvDpiScale()) return *envScale;
        return baseScale_;
    }
    void refreshDpiScale() {
        if (!physicalWidth() || !physicalHeight()) return;
        const float target = resolveDpiScale();
        if (std::abs(target - scale()) <= 1e-4f) return;
        const unsigned logicalW = std::max(1u, detail::logicalFromPhysical(physicalWidth(), target));
        const unsigned logicalH = std::max(1u, detail::logicalFromPhysical(physicalHeight(), target));
        injectEvent(ResizeEvent{logicalW, logicalH, physicalWidth(), physicalHeight(), target});
        if (id && !owner) publishSizeHints(physicalWidth(), physicalHeight(), target);
        requestFrame();
    }
    void initCursorFont() {
        cursorFont_ = api.generate(conn);
        api.openFont(conn, cursorFont_, 6, "cursor");
    }
    void ensureHiddenCursor() {
        if (hiddenCursor_ || !conn || !root_) return;
        const Id pixmap = api.generate(conn);
        const Id tmpGc = api.generate(conn);
        constexpr Id gcFgBg = (1u << 2) | (1u << 3);
        const Id gcVals[]{0u, 0u};
        const std::array<Byte, 4> zeros{};
        api.createPixmap(conn, 1, pixmap, root_, 1, 1);
        if (checked(api.gc(conn, tmpGc, pixmap, gcFgBg, gcVals))) {
            api.put(conn, 0, pixmap, tmpGc, 1, 1, 0, 0, 0, 1, Id(zeros.size()), zeros.data());
            hiddenCursor_ = api.generate(conn);
            api.createCursor(conn, hiddenCursor_, pixmap, pixmap, 0, 0, 0, 0, 0, 0, 0, 0);
            api.freeGc(conn, tmpGc);
        }
        api.freePixmap(conn, pixmap);
    }
    void freeCursors() {
        if (!conn) return;
        for (Id& cid : cursors_) {
            if (cid) api.freeCursor(conn, std::exchange(cid, 0));
        }
        if (hiddenCursor_) api.freeCursor(conn, std::exchange(hiddenCursor_, 0));
        if (cursorFont_) api.closeFont(conn, std::exchange(cursorFont_, 0));
    }
    static bool validDimension(unsigned w, unsigned h) noexcept {
        return w > 0 && h > 0 && w <= 32767 && h <= 32767;
    }
    bool positionPopup(const PopupConfig& config) {
        auto* reply = api.translateCoordsReply(conn, api.translateCoords(conn, owner, root_, 0, 0), nullptr);
        if (!reply) return false;
        const int x = reply->dstX, y = reply->dstY;
        std::free(reply);
        refreshWorkArea();
        const float s = scale();
        popupRect_ = detail::placePopup(
            config, {(workAreaPx_.x - x) / s, (workAreaPx_.y - y) / s,
                     workAreaPx_.width / s, workAreaPx_.height / s});
        originX = Coord(std::clamp(std::round(x + popupRect_->x * s), -32768.f, 32767.f));
        originY = Coord(std::clamp(std::round(y + popupRect_->y * s), -32768.f, 32767.f));
        return true;
    }
    bool isToast() const noexcept { return config_.role == WindowRole::NotificationToast; }
    void positionToast(unsigned physW, unsigned physH, float factor) {
        refreshWorkArea();
        const float marginX = float(detail::pixels(config_.toastMarginX, factor));
        const float marginY = float(detail::pixels(config_.toastMarginY, factor));
        const bool right = config_.toastAnchor == ToastAnchor::BottomRight ||
                           config_.toastAnchor == ToastAnchor::TopRight;
        const bool bottom = config_.toastAnchor == ToastAnchor::BottomRight ||
                            config_.toastAnchor == ToastAnchor::BottomLeft;
        const double x = right ? double(workAreaPx_.x + workAreaPx_.width - marginX - physW)
                               : double(workAreaPx_.x + marginX);
        const double y = bottom ? double(workAreaPx_.y + workAreaPx_.height - marginY - physH)
                                : double(workAreaPx_.y + marginY);
        originX = Coord(std::clamp(std::round(x), -32768.0, 32767.0));
        originY = Coord(std::clamp(std::round(y), -32768.0, 32767.0));
    }
    struct InitialGeometry {
        float scale{};
        unsigned width{};
        unsigned height{};
    };
    std::optional<InitialGeometry> prepareGeometry(Screen& screen) {
        root_ = screen.root;
        depth = screen.depth;
        if (depth != 24 && depth != 32) return std::nullopt;
        baseScale_ = detail::validScale(config_.scale);
        const float initialScale = resolveDpiScale();
        InitialGeometry geometry{initialScale, detail::pixels(config_.width, initialScale),
                                 detail::pixels(config_.height, initialScale)};
        if (!validDimension(geometry.width, geometry.height)) return std::nullopt;
        resize({config_.width, config_.height, geometry.width, geometry.height, geometry.scale});
        return geometry;
    }
    static Id hintDimension(unsigned logical, float scale) noexcept {
        return std::min<unsigned>(detail::pixels(logical, scale), 32767u);
    }
    void fillToastSizeHints(std::array<Id, 18>& hints, unsigned physW, unsigned physH) const {
        constexpr Id posFlag = 1u << 2;
        constexpr Id minSizeFlag = 1u << 4;
        constexpr Id maxSizeFlag = 1u << 5;
        hints[0] = posFlag | minSizeFlag | maxSizeFlag;
        hints[1] = static_cast<Id>(std::int32_t{originX});
        hints[2] = static_cast<Id>(std::int32_t{originY});
        hints[5] = hints[7] = physW;
        hints[6] = hints[8] = physH;
    }
    void fillTopLevelSizeHints(std::array<Id, 18>& hints, unsigned physW, unsigned physH,
                               float scale) const {
        constexpr Id minSizeFlag = 1u << 4;
        constexpr Id maxSizeFlag = 1u << 5;
        const bool fixed = !config_.resizable;
        const bool hasMin = fixed || config_.minWidth > 0 || config_.minHeight > 0;
        hints[0] = (hasMin ? minSizeFlag : 0u) | (fixed ? maxSizeFlag : 0u);
        hints[5] = fixed ? physW : hintDimension(config_.minWidth, scale);
        hints[6] = fixed ? physH : hintDimension(config_.minHeight, scale);
        if (fixed) {
            hints[7] = physW;
            hints[8] = physH;
        }
    }
    void publishSizeHints(unsigned physW, unsigned physH, float scale) const {
        constexpr Id wmSizeHints = 41;
        std::array<Id, 18> hints{};
        if (isToast()) fillToastSizeHints(hints, physW, physH);
        else fillTopLevelSizeHints(hints, physW, physH, scale);
        const Id property = atoms_.wmNormalHints ? atoms_.wmNormalHints : 40u;
        api.property(conn, 0, id, property, wmSizeHints, 32, Id(hints.size()), hints.data());
    }
    Id createNativeWindow(Screen& screen, unsigned physW, unsigned physH, bool popup) {
        constexpr Id events = 0xf | (1 << 5) | (1 << 6) | (1 << 15) | (1 << 16) |
                              (1 << 17) | (1 << 21) | (1 << 22);
        constexpr Id overrideRedirect = 1u << 9; // XCB_CW_OVERRIDE_REDIRECT
        constexpr Id eventMask = 1u << 11;
        const Id values[]{1, events};
        const Id mask = popup ? overrideRedirect | eventMask : eventMask;
        const Id xid = api.generate(conn);
        if (!checked(api.create(conn, depth, xid, screen.root, originX, originY, Word(physW), Word(physH),
                                0, 1, screen.visual, mask, popup ? values : &events))) return 0;
        return xid;
    }
    bool createGraphicsContext() {
        const Id context = api.generate(conn);
        if (checked(api.gc(conn, context, id, 0, nullptr))) {
            gc = context;
            return true;
        }
        api.destroy(conn, id);
        id = 0;
        return false;
    }
    bool create(Screen& screen, const PopupConfig* popup) {
        const auto geometry = prepareGeometry(screen);
        if (!geometry) return false;
        if (popup && !positionPopup(*popup)) return false;
        if (!popup && isToast()) positionToast(geometry->width, geometry->height, geometry->scale);
        const Id xid = createNativeWindow(screen, geometry->width, geometry->height, popup != nullptr);
        if (!xid) return false;
        id = xid;
        publishSizeHints(geometry->width, geometry->height, geometry->scale);
        constexpr Id eventMask = 1u << 11;
        constexpr Id rootEvents = 1u << 22;
        api.changeAttributes(conn, root_, eventMask, &rootEvents);
        return createGraphicsContext();
    }
    static Byte modifiers(Word state) {
        return Byte((state & 1) | ((state & 12) >> 1) | ((state & 64) >> 3));
    }
    void pointerScroll(float x, float y, Byte detail, Byte mods) {
        if (detail > 7) return;
        const float delta = detail % 2 ? 48.f : -48.f;
        injectEvent(ScrollEvent{x, y, detail >= 6 ? delta : 0, detail < 6 ? delta : 0, mods});
    }
    static MouseButton xcbMouseButton(Byte detail) noexcept {
        constexpr MouseButton buttons[]{MouseButton::None, MouseButton::Left,
                                        MouseButton::Middle, MouseButton::Right};
        if (detail < 4) return buttons[detail];
        if (detail == 8) return MouseButton::X1;
        if (detail == 9) return MouseButton::X2;
        return MouseButton::None;
    }
    void pointer(const Event& e, int type) {
        WeakRef<XcbWindow> self(*this);
        trackDrag(e, type);
        if (!self.alive() || externalRelease(e, type)) return;
        const float x = e.x / scale(), y = e.y / scale();
        const auto mods = modifiers(e.state);
        if (type == 6) return injectEvent(PointerMoveEvent{x, y, mods});
        if (const MouseButton btn = xcbMouseButton(e.detail); btn != MouseButton::None) {
            const bool down = type == 4;
            const std::uint8_t count =
                down ? clicks_.recordPress(btn, x, y, loop_->now().count()) : std::uint8_t{1};
            return injectEvent(PointerButtonEvent{x, y, btn, down, mods, count});
        }
        if (type == 4) pointerScroll(x, y, e.detail, mods);
    }
    void handleKey(const Event& e, bool down, bool repeat = false) {
        lastInputTime_ = e.time;
        const Id locked = e.state & 0x12u;
        const Id depressed = (e.state & 0xffu) & ~locked;
        const Id group = (e.state >> 13) & 0x3u;
        xkb_.updateStateMask(depressed, 0, locked, 0, 0, group);
        if (!xkb_.hasState()) xkb_.mods = modifiers(e.state);
        const Id code = e.detail >= 8 ? Id(e.detail - 8) : 0u;
        auto ev = xkb_.key(code, down);
        const bool escape = down && ev.key == Key::Escape;
        ev.repeat = repeat;
        injectEvent(std::move(ev));
        if (escape && !outbound_.localPointerEvents) endDrag();
    }
    bool unchangedSize(const Configure& e) const noexcept {
        return e.width == physicalWidth() && e.height == physicalHeight();
    }
    void configure(const Configure& e) {
        if (e.width == 0 || e.height == 0) return;
        if (owner || isToast()) return applyConfigure(e);
        // The WM can resize us before MapNotify, when state hints are still ours.
        if (!mapped_) {
            if (isVisible()) pendingMapConfigure_ = e;
            return;
        }
        if (unchangedSize(e)) return; // Avoid a property round trip on every move.
        WeakRef<XcbWindow> self(*this);
        // ConfigureNotify can precede PropertyNotify for the same WM action.
        updateWindowStateFromEwmh();
        if (self.alive() && !isClosed()) applyConfigure(e);
    }
    void applyConfigure(const Configure& e) {
        if (unchangedSize(e)) return;
        WeakRef<XcbWindow> self(*this);
        injectEvent(ResizeEvent{std::max(1u, detail::logicalFromPhysical(e.width, scale())),
                                std::max(1u, detail::logicalFromPhysical(e.height, scale())),
                                e.width, e.height, scale()});
        if (self.alive()) requestFrame();
    }
    void updateWindowStateFromEwmh() {
        const auto list = readPropertyAtoms(id, atoms_.netWmState, 4u);
        bool maxV = false, maxH = false, full = false, hidden = false;
        for (Id a : list) {
            if (a == atoms_.netWmMaxVert) maxV = true;
            else if (a == atoms_.netWmMaxHorz) maxH = true;
            else if (a == atoms_.netWmFullscreen) full = true;
            else if (a == atoms_.netWmHidden) hidden = true;
        }
        ewmhHidden_ = hidden;
        tiled_ = maxV != maxH;
        emitWindowState({ewmhHidden_ || icccmIconic_, maxV && maxH, full});
    }
    void readWmState() {
        const auto words = readPropertyAtoms(id, atoms_.wmState, 0u);
        icccmIconic_ = !words.empty() && words[0] == 3u;
        updateWindowStateFromEwmh();
    }
    void handleXdndIncrChunk(Id propAtom) {
        Id type{};
        auto chunk = readProperty(id, propAtom, 0u, true, type, ClipboardMimeData::kMaxBytes);
        detail::ReceivedBytesWipe wipe{chunk};
        if (!chunk || (type && type != xdnd_.target())) {
            xdnd_.markIncrQuarantined(propAtom);
            xdndIncr_.reset();
            abortXdndDrop();
            return;
        }
        if (type == 0u) return;
        armDropTimeout();
        const auto status = xdndIncr_.append(*chunk);
        if (status == detail::IncrBuffer::ChunkStatus::Complete) {
            auto payload = xdndIncr_.take();
            detail::ClipboardWipe wipePayload{payload};
            completeXdndDrop(payload);
        } else if (status == detail::IncrBuffer::ChunkStatus::Overflow) {
            xdnd_.markIncrQuarantined(propAtom);
            xdndIncr_.reset();
            abortXdndDrop();
        }
    }
    Id selectionOwner(Id selection) const {
        if (!conn || !selection) return 0u;
        DrainGuard guard{this};
        auto* reply = api.getSelectionOwnerReply(
            conn, api.getSelectionOwner(conn, selection), nullptr);
        const Id owner = reply ? reply->owner : 0u;
        std::free(reply);
        return owner;
    }
    void setRequestorEventMask(Id requestor, Id mask) const {
        if (!conn || !requestor || session->windows.contains(requestor) || requestor == root_) return;
        api.changeAttributes(conn, requestor, 1u << 11, &mask);
    }
    void subscribeRequestor(Id requestor) const {
        setRequestorEventMask(requestor, 1u << 22);
    }
    void unsubscribeRequestor(Id requestor) const {
        setRequestorEventMask(requestor, 0u);
        if (conn) api.flush(conn);
    }
    void cancelOutgoingIncrPrune() const {
        if (incrPruneTimer_ && loop_) loop_->cancelTimer(std::exchange(incrPruneTimer_, 0));
    }
    void queueDragFinish() const {
        if (!drag_.finished || transfersPending()) return;
        auto self = WeakRef<XcbWindow>(*this, *const_cast<XcbWindow*>(this));
        loop_->post(self, [generation = dragGeneration_](XcbWindow& window) {
            if (window.dragGeneration_ == generation) window.finishIfDrained();
        });
    }
    void pruneOutgoingIncr(std::int64_t now) const {
        const auto count = outgoingIncr_.activeCount();
        for (Id req : outgoingIncr_.expire(now)) unsubscribeRequestor(req);
        if (outgoingIncr_.activeCount() == 0) cancelOutgoingIncrPrune();
        if (count != outgoingIncr_.activeCount()) queueDragFinish();
    }
    void scheduleOutgoingIncrPrune(std::int64_t now) const {
        if (!loop_ || incrPruneTimer_ != 0) return;
        const std::int64_t delayMs = outgoingIncr_.nextExpiryDelayMs(now);
        if (delayMs <= 0) return;
        auto selfRef = WeakRef<XcbWindow>(*this, *const_cast<XcbWindow*>(this));
        incrPruneTimer_ = loop_->addTimer(int(delayMs), false, [selfRef] {
            selfRef.invoke([](XcbWindow& self) {
                self.incrPruneTimer_ = 0;
                const std::int64_t t = nowMs();
                self.pruneOutgoingIncr(t);
                self.scheduleOutgoingIncrPrune(t);
            });
        });
    }
    bool handleOutgoingIncrDelete(Id win, Id prop) const {
        if (!outgoingIncr_.activeCount()) return false;
        const std::int64_t now = nowMs();
        pruneOutgoingIncr(now);
        auto chunk = outgoingIncr_.nextChunk(win, prop, now);
        if (!chunk) return false;
        detail::ClipboardWipe wipeChunk{chunk->data};
        const char empty = 0;
        const void* ptr = chunk->data.empty() ? static_cast<const void*>(&empty)
                                              : static_cast<const void*>(chunk->data.data());
        api.property(conn, 0, win, prop, chunk->target, 8, Id(chunk->data.size()), ptr);
        if (chunk->unsubscribeRequestor) setRequestorEventMask(win, 0u);
        api.flush(conn);
        if (outgoingIncr_.activeCount() == 0) cancelOutgoingIncrPrune();
        if (chunk->finished) queueDragFinish();
        return true;
    }
    void refreshWorkArea() {
        const auto& screen = *session->selected;
        workAreaPx_ = {0, 0, float(screen.width), float(screen.height)};
        constexpr Id cardinal = 6;
        const auto current = readPropertyAtoms(root_, atoms_.currentDesktop, cardinal);
        const auto areas = readPropertyAtoms(root_, atoms_.workArea, cardinal);
        const auto desktop = current.empty() ? 0u : current.front();
        if (desktop >= areas.size() / 4) return;
        const auto* area = areas.data() + desktop * 4;
        if (area[2] && area[3])
            workAreaPx_ = {float(std::int32_t(area[0])), float(std::int32_t(area[1])),
                           float(area[2]), float(area[3])};
    }
    void rootPropertyNotify(Id propAtom) {
        if (propAtom == atoms_.resourceManager) refreshDpiScale();
        else if (propAtom == atoms_.xkbRulesNames) loadXkbKeymap();
        else if (propAtom == atoms_.workArea || propAtom == atoms_.currentDesktop) refreshWorkArea();
        else if (propAtom == atoms_.supportingWm) updateDecorationMode();
    }
    void handleXdndPropertyNotify(Id propAtom) {
        if (xdnd_.matchesDropProperty(propAtom)) {
            if (xdndIncr_.active()) handleXdndIncrChunk(propAtom);
            return;
        }
        if (xdnd_.isDropPropertyIncrQuarantined(propAtom)) {
            drainQuarantinedXdndIncrProperty(propAtom);
            return;
        }
        if (xdnd_.shouldDeleteStaleDropProperty(propAtom)) deleteWindowProperty(propAtom);
    }
    void windowPropertyNotify(const PropertyNotify& e) {
        if (!e.atom || e.atom == atoms_.timestampProp) return;
        if (managed_ && e.atom == atoms_.netWmState) return updateWindowStateFromEwmh();
        if (managed_ && e.atom == atoms_.wmState) return readWmState();
        if (e.state != 0) return;
        if (xdnd_.isDropProperty(e.atom)) handleXdndPropertyNotify(e.atom);
        else if (clipPool_.contains(e.atom)) handleClipPropertyNotify(e.atom);
    }
    void propertyNotify(const PropertyNotify& e) {
        if (e.state == 1 && handleOutgoingIncrDelete(e.window, e.atom)) return;
        if (e.window == root_) return rootPropertyNotify(e.atom);
        if (e.window == id) windowPropertyNotify(e);
    }
    void selectionClear(const SelectionClear& e) {
        if (e.selection == atoms_.xdndSelection && selectionOwner(e.selection) != id) return endDrag();
        if (e.selection == xaPrimary) {
            if (selectionOwner(xaPrimary) != id) forgetPrimary();
            return;
        }
        if (e.selection != atoms_.clipboard) return;
        if (detail::isTimestampBefore(e.time, clipboardOwnerTime_)) return;
        if (selectionOwner(atoms_.clipboard) == id) return;
        forgetClipboard();
    }
    void cancelTransfers(Id selection) const {
        for (Id req : outgoingIncr_.cancelSelection(selection)) setRequestorEventMask(req, 0u);
        if (outgoingIncr_.activeCount() == 0) cancelOutgoingIncrPrune();
    }
    void forgetPrimary() {
        if (primary_.entries.empty()) return;
        cancelTransfers(xaPrimary);
        primaryRegistry_->erase(serverKey_, id);
        detail::wipeData(primary_);
        primaryFormats_.clear();
        primaryTime_ = 0;
    }
    void forgetClipboard() {
        cancelTransfers(atoms_.clipboard);
        clipboardRegistry_->erase(serverKey_, id);
        detail::wipeData(selection_);
        clipFormats_.clear();
        ownsClipboard_ = false;
        clipboardOwnerTime_ = 0u;
        clipboardOwnerTimeUnknown_ = false;
    }
    void startOutgoingIncr(const SelectionRequest& e, Id prop, std::string_view payload,
                           std::size_t chunkBytes, SelectionNotify& reply) const {
        const std::int64_t now = nowMs();
        pruneOutgoingIncr(now);
        const bool alreadySubscribed = outgoingIncr_.requestorActiveCount(e.requestor) > 0;
        if (!atoms_.incr ||
            !outgoingIncr_.begin(e.requestor, prop, e.target, payload, chunkBytes, now, e.selection)) {
            return;
        }
        if (!alreadySubscribed) subscribeRequestor(e.requestor);
        scheduleOutgoingIncrPrune(now);
        const Id totalSize = Id(payload.size());
        api.property(conn, 0, e.requestor, prop, atoms_.incr, 32, 1, &totalSize);
        reply.property = prop;
    }
    Id mimeAtom(std::string_view name) const {
        if (name == detail::plainMime) return atoms_.plain;
        if (name == detail::utf8Mime) return atoms_.utf8Plain;
        if (name == detail::uriMime) return atoms_.uriList;
        if (name == "image/png") return atoms_.png;
        if (name == "text/html") return atoms_.html;
        return detail::validMime(name) ? atom(std::string(name).c_str()) : 0;
    }
    Formats formats(const ClipboardMimeData& data) const {
        Formats result;
        for (const auto& entry : data.entries) {
            const auto type = mimeAtom(entry.mimeType);
            if (!type) return {};
            result[type] = entry.mimeType;
        }
        if (auto* plain = detail::findMime(data, detail::plainMime)) {
            for (Id type : {atoms_.utf8, atoms_.plain, atoms_.utf8Plain})
                if (type) result[type] = plain->mimeType;
            if (auto latin = detail::utf8ToLatin1(detail::byteView(*plain))) {
                result[31] = plain->mimeType;
                detail::wipeString(*latin);
            }
        }
        return result;
    }
    static std::vector<Id> formatIds(const Formats& formats) {
        std::vector<Id> result;
        for (const auto& item : formats) result.push_back(item.first);
        return result;
    }
    void sendClipboardPayload(const SelectionRequest& e, Id prop, SelectionNotify& reply,
                              std::string_view payload) const {
        if (payload.size() > ClipboardMimeData::kMaxBytes) return;
        const std::size_t chunkBytes = selectionChunkSize();
        if (payload.size() <= chunkBytes) {
            const char empty = 0;
            const void* ptr = payload.empty() ? static_cast<const void*>(&empty)
                                              : static_cast<const void*>(payload.data());
            api.property(conn, 0, e.requestor, prop, e.target, 8, Id(payload.size()), ptr);
            reply.property = prop;
            return;
        }
        startOutgoingIncr(e, prop, payload, chunkBytes, reply);
    }
    void fulfillClipboardRequest(const SelectionRequest& e, Id prop, SelectionNotify& reply,
                                 const Formats& offered, const ClipboardMimeData& data) const {
        if (e.target == atoms_.targets) {
            auto supported = formatIds(offered);
            supported.push_back(atoms_.targets);
            api.property(conn, 0, e.requestor, prop, 4u, 32, Id(supported.size()), supported.data());
            reply.property = prop;
            return;
        }
        const auto it = offered.find(e.target);
        if (it == offered.end()) return;
        const auto* entry = detail::findMime(data, it->second);
        if (!entry) return;
        auto bytes = detail::byteView(*entry);
        if (e.target != 31u) return sendClipboardPayload(e, prop, reply, bytes);
        if (auto latin = detail::utf8ToLatin1(bytes)) {
            detail::ClipboardWipe wipe{*latin};
            sendClipboardPayload(e, prop, reply, *latin);
        }
    }
    static SelectionNotify selectionReply(const SelectionRequest& e) {
        SelectionNotify reply{};
        reply.type = 31;
        reply.time = e.time;
        reply.requestor = e.requestor;
        reply.selection = e.selection;
        reply.target = e.target;
        return reply;
    }
    void sendSelectionReply(const SelectionNotify& reply) const {
        api.sendEvent(conn, 0, reply.requestor, 0, reinterpret_cast<const char*>(&reply));
        api.flush(conn);
    }
    // An X property holds one result. A concurrent conversion must use a
    // different property, even when it requests the same MIME or another selection.
    static std::uint64_t propertyKey(Id requestor, Id property) {
        return (std::uint64_t(requestor) << 32) | property;
    }
    bool propertyBusy(Id requestor, Id property) const {
        return deferred_.busy(propertyKey(requestor, property)) || outgoingIncr_.busy(requestor, property);
    }
    bool canServePrimary(const SelectionRequest& e, Id prop) const {
        return prop && e.selection == xaPrimary && !primary_.entries.empty() &&
               detail::isClipboardRequestTimeValid(e.time, primaryTime_, primaryTime_ == 0) &&
               selectionOwner(xaPrimary) == id;
    }
    void clipboardRequest(const SelectionRequest& e) const {
        auto reply = selectionReply(e);
        const Id prop = e.property ? e.property : e.target;
        if (propertyBusy(e.requestor, prop)) return sendSelectionReply(reply);
        if (prop && e.selection == atoms_.clipboard && ownsClipboard_ &&
            detail::isClipboardRequestTimeValid(e.time, clipboardOwnerTime_, clipboardOwnerTimeUnknown_)) {
            fulfillClipboardRequest(e, prop, reply, clipFormats_, selection_);
        } else if (canServePrimary(e, prop)) {
            fulfillClipboardRequest(e, prop, reply, primaryFormats_, primary_);
        }
        sendSelectionReply(reply);
    }
    void completeDeferred(const SelectionRequest& e, Id prop, std::uint64_t generation,
                          OutboundDragRequest::Result bytes) {
        auto reply = selectionReply(e);
        const bool current = generation == dragGeneration_ && isLocalDragActive();
        const bool owned = current && selectionOwner(e.selection) == id;
        if (bytes && owned) {
            detail::ClipboardWipe wipe{*bytes};
            const auto* data = bytes->empty() ? "" : reinterpret_cast<const char*>(bytes->data());
            sendClipboardPayload(e, prop, reply, {data, bytes->size()});
        }
        sendSelectionReply(reply);
        if (current && !owned) return endDrag();
        if (current) finishIfDrained();
    }
    bool canServeDrag(const SelectionRequest& e) const {
        return e.owner == id && e.requestor && e.target && drag_.target && !drag_.finished &&
               !detail::isTimestampBefore(e.time, drag_.time) && selectionOwner(e.selection) == id;
    }
    void selectionRequest(const SelectionRequest& e) {
        if (e.selection != atoms_.xdndSelection) return clipboardRequest(e);
        auto reply = selectionReply(e);
        if (!canServeDrag(e)) return sendSelectionReply(reply);
        const Id prop = e.property ? e.property : e.target;
        if (propertyBusy(e.requestor, prop)) return sendSelectionReply(reply);
        const auto format = dragFormats_.find(e.target);
        if (format != dragFormats_.end() && !detail::findMime(outbound_.immediate, format->second)) {
            // Copy the complete wire request. The dispatch buffer expires on return.
            return deferred_.request(outbound_.provideDeferred, format->second,
                [self = WeakRef<XcbWindow>(*this), e, prop,
                 generation = dragGeneration_](OutboundDragRequest::Result bytes) mutable {
                    self.invoke([&](XcbWindow& window) {
                        window.completeDeferred(e, prop, generation, std::move(bytes));
                    });
                }, propertyKey(e.requestor, prop));
        }
        fulfillClipboardRequest(e, prop, reply, dragFormats_, outbound_.immediate);
        sendSelectionReply(reply);
    }
    void sendXdndStatus(const detail::XdndStatusReply& rep) {
        const Id flags = rep.accepted ? 3u : 2u;
        sendClientMessage(rep.sourceWindow, rep.sourceWindow, atoms_.xdndStatus, 0,
                          {id, flags, 0u, 0u, rep.action});
    }
    void sendXdndFinished(const detail::XdndFinishedReply& rep) {
        sendClientMessage(rep.sourceWindow, rep.sourceWindow, atoms_.xdndFinished, 0,
                          {id, rep.accepted ? 1u : 0u, rep.action, 0u, 0u});
    }
    void updateDropCoords() {
        auto* r = api.translateCoordsReply(
            conn, api.translateCoords(conn, root_, id, xdnd_.rootX(), xdnd_.rootY()), nullptr);
        if (!r) return;
        dropX_ = r->dstX / scale();
        dropY_ = r->dstY / scale();
        std::free(r);
    }
    void cancelTimer(EventLoop::TimerId& timer) {
        if (timer) loop_->cancelTimer(std::exchange(timer, 0));
    }
    void armDropTimeout() {
        cancelTimer(dropTimer_);
        dropTimer_ = loop_->addTimer(5000, false, [self = WeakRef<XcbWindow>(*this)] {
            self.invoke([](XcbWindow& window) {
                window.dropTimer_ = 0;
                window.cancelIncoming();
            });
        });
    }
    void cancelIncoming() {
        cancelTimer(dropTimer_);
        xdndIncr_.reset();
        if (!xdnd_.active()) return;
        if (xdnd_.awaitingSelection()) {
            auto fin = xdnd_.abortActiveSession(xdnd_.sourceWindow());
            if (fin) sendXdndFinished(*fin);
        } else xdnd_.reset();
        if (!isClosed()) injectPlatformEvent(DragLeaveEvent{});
    }
    void abortXdndDrop() {
        cancelTimer(dropTimer_);
        if (const auto fin = xdnd_.onSelectionComplete(false)) sendXdndFinished(*fin);
        injectPlatformEvent(DragLeaveEvent{});
    }
    void completeXdndDrop(std::string_view payload) {
        if (!xdnd_.awaitingSelection()) return;
        cancelTimer(dropTimer_);
        auto fin = xdnd_.onSelectionComplete(true);
        WeakRef<XcbWindow> self(*this);
        const bool ok = detail::deliverDrop(*this, dropX_, dropY_, incoming_.allowed, choice_, payload);
        if (!self.alive() || !fin) return;
        if (!ok) *fin = {fin->sourceWindow, false, 0};
        sendXdndFinished(*fin);
    }
    bool isXdndSelectionNotify(const SelectionNotify& e) const noexcept {
        return e.requestor == id && atoms_.xdndSelection != 0u && e.selection == atoms_.xdndSelection;
    }
    void resolveQuarantinedXdndNotify(const SelectionNotify& e) {
        if (!isXdndSelectionNotify(e)) return;
        if (!xdnd_.matchesQuarantinedDropNotify(e.property, e.time)) return;
        const Id actualType = propertyType(e.property);
        if (xdnd_.quarantineDropIfIncr(e.property, e.time, isIncrType(actualType))) {
            deleteWindowProperty(e.property);
            return;
        }
        if (xdnd_.resolveStaleDropProperty(e.property, e.time)) {
            deleteWindowProperty(e.property);
        }
    }
    void handleStaleXdndNotify(const SelectionNotify& e) {
        if (e.property == 0u) {
            xdnd_.resolveStaleDropProperty(0u, e.time);
            return;
        }
        if (xdnd_.matchesDropProperty(e.property)) return;
        if (xdnd_.isDropPropertyIncrQuarantined(e.property)) return;
        if (xdnd_.isDropPropertyQuarantined(e.property)) {
            resolveQuarantinedXdndNotify(e);
            return;
        }
        if (xdnd_.shouldDeleteStaleDropProperty(e.property)) {
            deleteWindowProperty(e.property);
        }
    }
    void selectionNotify(const SelectionNotify& e) {
        if (consumeStaleClipboardNotify(e)) return;
        if (!isXdndSelectionNotify(e)) return;
        if (e.target != xdnd_.target() || !xdnd_.matchesSelectionNotify(e.property, e.time)) {
            handleStaleXdndNotify(e);
            return;
        }
        if (e.property == 0) return abortXdndDrop();
        receiveDropProperty(e);
    }
    void receiveDropProperty(const SelectionNotify& e) {
        Id type{};
        auto bytes = readProperty(id, e.property, 0u, true, type, ClipboardMimeData::kMaxBytes);
        detail::ReceivedBytesWipe wipe{bytes};
        if (!bytes || type == 0u) {
            if (isIncrType(type)) xdnd_.markIncrQuarantined(e.property);
            return abortXdndDrop();
        }
        if (isIncrType(type)) {
            xdnd_.beginActiveIncr();
            xdndIncr_.begin();
            return;
        }
        if (type != e.target) return abortXdndDrop();
        completeXdndDrop(*bytes);
    }
    Id actionAtom(DragAction action) const {
        if (action == DragAction::Copy) return atoms_.xdndActionCopy;
        if (action == DragAction::Move) return atoms_.actionMove;
        if (action == DragAction::Link) return atoms_.actionLink;
        return 0;
    }
    DragAction dragAction(Id value) const {
        if (!value) return DragAction::None;
        for (auto action : {DragAction::Copy, DragAction::Move, DragAction::Link})
            if (actionAtom(action) == value) return action;
        return DragAction::None;
    }
    std::string mimeName(Id type) const {
        if (!type || type == 31u) return {};
        if (type == atoms_.utf8) return std::string(detail::utf8Mime);
        auto* r = api.atomNameReply(conn, api.atomName(conn, type), nullptr);
        if (!r) return {};
        std::string name;
        if (r->size <= 255 && r->size <= std::size_t(r->length) * 4)
            name.assign(reinterpret_cast<const char*>(r + 1), r->size);
        std::free(r);
        return name;
    }
    // Read a bounded prefix even when bytesAfter is nonzero. An empty ATOM
    // property explicitly advertises no supported actions.
    std::optional<std::vector<Id>> offerAtoms(Id source, Id property) const {
        if (!property) return {};
        constexpr Id maxAtoms = 1024;
        auto* r = api.getPropertyReply(
            conn, api.getProperty(conn, 0, source, property, 4u, 0, maxAtoms), nullptr);
        if (!r) return {};
        std::optional<std::vector<Id>> atoms;
        if (r->type == 4u && r->format == 32 && r->valueLen <= std::min(maxAtoms, r->length)) {
            atoms.emplace(r->valueLen);
            if (!atoms->empty())
                std::memcpy(atoms->data(), api.getPropertyValue(r), atoms->size() * sizeof(Id));
        }
        std::free(r);
        return atoms;
    }
    void readOffer(const std::array<Id, 5>& data, bool more) {
        incoming_ = {};
        choice_ = {};
        auto resolve = [this](Id type) { return mimeName(type); };
        if (more) {
            if (auto types = offerAtoms(data[0], atoms_.xdndTypeList))
                incoming_.readTypes(*types, resolve);
        } else {
            incoming_.readTypes(std::span(data).subspan(2), resolve);
        }
        if (auto actions = offerAtoms(data[0], atoms_.actionList)) {
            incoming_.listedActions = DragAction::None;
            for (auto action : *actions) *incoming_.listedActions |= dragAction(action);
        }
        incoming_.updateActions(DragAction::None, choice_, atoms_.uriList);
    }
    template<class EventType>
    bool negotiateIncoming() {
        std::vector<std::string> types;
        for (const auto& item : incoming_.formats) types.push_back(item.second);
        WeakRef<XcbWindow> self(*this);
        const Id src = xdnd_.sourceWindow();
        auto next = detail::negotiateDrag<EventType>(*this, dropX_, dropY_, std::move(types),
                                                     incoming_.allowed, choice_);
        if (!self.alive() || src != xdnd_.sourceWindow()) return false;
        choice_ = std::move(next);
        Id target = 0;
        for (const auto& item : incoming_.formats)
            if (item.second == choice_.mime) target = item.first;
        xdnd_.choose(target, actionAtom(choice_.action));
        return true;
    }
    void handleXdndEnter(const std::array<Id, 5>& data) {
        WeakRef<XcbWindow> self(*this);
        cancelIncoming();
        if (!self.alive() || !isVisible()) return;
        const auto res = xdnd_.onEnter(data);
        if (!xdnd_.active()) return;
        readOffer(data, res.needTypeList);
        dropX_ = dropY_ = 0;
        negotiateIncoming<DragEnterEvent>();
    }
    bool acquireXdndDropTimestamp(const std::array<Id, 5>& data, Id& outTs) {
        outTs = 0u;
        if (!xdnd_.needsDropTimestamp(data)) return true;
        const auto deadline =
            std::chrono::steady_clock::now() + std::chrono::milliseconds(100);
        outTs = fetchServerTimestamp(deadline);
        return outTs != 0u;
    }
    void handleXdndDrop(const std::array<Id, 5>& data) {
        if (xdnd_.awaitingSelection()) return;
        Id fallbackTs = 0u;
        if (!acquireXdndDropTimestamp(data, fallbackTs)) {
            if (auto fin = xdnd_.abortActiveSession(data[0])) sendXdndFinished(*fin);
            xdndIncr_.reset();
            return injectPlatformEvent(DragLeaveEvent{});
        }
        const auto action = xdnd_.onDrop(data, fallbackTs);
        if (!action) return;
        if (action->immediateFinished) {
            sendXdndFinished(*action->immediateFinished);
            return injectPlatformEvent(DragLeaveEvent{});
        }
        if (!action->convertSelection) return;
        if (!action->propertyAtom || selectionOwner(atoms_.xdndSelection) != data[0])
            return abortXdndDrop();
        armDropTimeout();
        xdndIncr_.reset();
        api.deleteProperty(conn, id, action->propertyAtom);
        api.convertSelection(conn, id, atoms_.xdndSelection, action->targetAtom,
                             action->propertyAtom, action->timestamp);
        api.flush(conn);
    }
    void handleXdndPosition(const std::array<Id, 5>& data) {
        if (xdnd_.awaitingSelection() || !xdnd_.onPosition(data)) return;
        updateDropCoords();
        incoming_.updateActions(dragAction(data[4]), choice_, atoms_.uriList);
        if (!negotiateIncoming<DragMoveEvent>()) return;
        sendXdndStatus({data[0], xdnd_.accepted(), actionAtom(choice_.action)});
    }
    void handleXdndLeave(Id sourceWindow) {
        if (!xdnd_.onLeave(sourceWindow)) return;
        cancelTimer(dropTimer_);
        xdndIncr_.reset();
        injectPlatformEvent(DragLeaveEvent{});
    }
    // During the implicit X button grab motion stays routed to the source.
    // Walk through window-manager frames to find the XDND-aware client.
    struct DragTarget {
        Id window{}, destination{}, version{};
    };
    Id proxyFor(Id window) const {
        const auto proxy = session->readWindowId(window, atoms_.xdndProxy);
        // XDND requires a self-reference on the proxy. Never follow chains or cycles.
        if (!proxy || !*proxy || session->readWindowId(*proxy, atoms_.xdndProxy) != proxy)
            return window;
        return *proxy;
    }
    DragTarget dragTarget() const {
        Id window = root_;
        for (int depth = 0; depth < 16; ++depth) {
            auto cookie = api.translateCoords(conn, root_, window, pointerEvent_.rootX, pointerEvent_.rootY);
            auto* reply = api.translateCoordsReply(conn, cookie, nullptr);
            if (!reply) break;
            window = reply->child;
            std::free(reply);
            if (!window) break;
            const Id destination = proxyFor(window);
            auto version = readPropertyAtoms(destination, atoms_.xdndAware, 4u, 256);
            if (!version.empty() && version.front() >= 3)
                return {window, destination, std::min(5u, version.front())};
        }
        return {};
    }
    void leaveTarget() {
        if (drag_.target && !drag_.dropped)
            sendClientMessage(drag_.destination, drag_.target, atoms_.xdndLeave, 0, {id});
        cancelTimer(dragTimer_);
        drag_.pending = drag_.dirty = false;
        drag_.accepted = DragAction::None;
        drag_.target = drag_.destination = 0;
    }
    bool isLocalDragActive() const noexcept override { return !dragFormats_.empty(); }
    void cancelDrag() override { endDrag(); }
    bool transfersPending() const {
        return deferred_.size() != 0 || outgoingIncr_.hasSelection(atoms_.xdndSelection);
    }
    void finishIfDrained() {
        if (drag_.finished && !transfersPending()) endDrag(DragOutcome::Finished);
    }
    void endDrag(DragOutcome outcome = DragOutcome::Cancelled) {
        if (!isLocalDragActive() || std::exchange(drag_.ending, true)) return;
        auto callback = std::move(outbound_.onFinished);
        ++dragGeneration_;
        leaveTarget();
        deferred_.cancel();
        cancelTransfers(atoms_.xdndSelection);
        if (selectionOwner(atoms_.xdndSelection) == id)
            api.setSelectionOwner(conn, 0, atoms_.xdndSelection, drag_.time);
        deleteProperty(id, atoms_.xdndTypeList);
        deleteProperty(id, atoms_.actionList);
        detail::wipeData(outbound_.immediate);
        outbound_ = {};
        dragFormats_.clear();
        drag_ = {};
        api.flush(conn);
        detail::notifyDrag(std::move(callback), outcome);
    }
    void enterTarget(DragTarget target) {
        leaveTarget();
        if (!target.window) return;
        drag_.target = target.window;
        drag_.destination = target.destination;
        drag_.version = target.version;
        const auto types = formatIds(dragFormats_);
        std::array<Id, 5> data{id, (target.version << 24) | Id(types.size() > 3)};
        std::copy_n(types.begin(), std::min<std::size_t>(3, types.size()), data.begin() + 2);
        sendClientMessage(target.destination, target.window, atoms_.xdndEnter, 0, data);
    }
    bool armDragTimeout() {
        const auto generation = dragGeneration_;
        const WeakRef<XcbWindow> self(*this);
        auto& loop = *loop_;
        cancelTimer(dragTimer_);
        if (!self.alive() || generation != dragGeneration_) return false;
        const auto timer = loop.addTimer(10000, false, [self, generation] {
            self.invoke([generation](XcbWindow& window) {
                if (window.dragGeneration_ != generation) return;
                window.dragTimer_ = 0;
                if (window.drag_.dropped && window.transfersPending()) window.armDragTimeout();
                else window.endDrag();
            });
        });
        // A synchronous timer hook may have cancelled or replaced this drag.
        if (!self.alive() || generation != dragGeneration_) {
            loop.cancelTimer(timer);
            return false;
        }
        dragTimer_ = timer;
        return true;
    }
    void sendPosition() {
        const auto& e = pointerEvent_;
        const Id coords = (Id(Word(e.rootX)) << 16) | Word(e.rootY);
        auto action = detail::firstAction(drag_.allowed);
        if ((e.state & 1) && hasAction(drag_.allowed, DragAction::Move)) action = DragAction::Move;
        drag_.dirty = false;
        drag_.pending = true;
        sendClientMessage(drag_.destination, drag_.target, atoms_.xdndPosition, 0,
                          {id, 0, coords, e.time, actionAtom(action)});
        armDragTimeout();
    }
    void updateDrag() {
        const auto target = dragTarget();
        if (target.window == id && outbound_.localPointerEvents) {
            leaveTarget();
            if (drag_.released) armDragTimeout();
            return;
        }
        if (target.window != drag_.target || target.destination != drag_.destination) enterTarget(target);
        if (!target.window) {
            if (drag_.released) endDrag();
            return;
        }
        if (drag_.pending) drag_.dirty = true;
        else sendPosition();
    }
    void dragStatus(const std::array<Id, 5>& data) {
        if (!drag_.pending || data[0] != drag_.target) return;
        drag_.pending = false;
        const WeakRef<XcbWindow> self(*this);
        const auto generation = dragGeneration_;
        cancelTimer(dragTimer_);
        if (!self.alive() || generation != dragGeneration_) return;
        if (drag_.dirty) return sendPosition();
        drag_.accepted = (data[1] & 1) ? dragAction(data[4]) : DragAction::None;
        if (!drag_.released) return;
        if (!hasAction(drag_.allowed, drag_.accepted)) return endDrag();
        drag_.dropped = true;
        sendClientMessage(drag_.destination, drag_.target, atoms_.xdndDrop, 0, {id, 0, pointerEvent_.time});
        if (armDragTimeout()) detail::notifyDrag(outbound_.onFinished, DragOutcome::DropPerformed);
    }
    bool externalRelease(const Event& e, int type) const {
        // The source still gets ButtonRelease under X11's implicit pointer grab.
        // Let XdndStatus decide the remote drop before ending the UI session.
        constexpr Byte kX11LeftButton = 1;
        return type == 5 && e.detail == kX11LeftButton && outbound_.localPointerEvents &&
               drag_.released && drag_.target;
    }
    void trackDrag(const Event& e, int type) {
        lastInputTime_ = e.time;
        if (drag_.released) return;
        pointerEvent_ = e;
        constexpr Byte kX11LeftButton = 1;
        if (type == 4 && e.detail == kX11LeftButton) pressedButton_ = kX11LeftButton;
        const bool release = type == 5 && e.detail == kX11LeftButton;
        if (release) pressedButton_ = 0;
        if (!isLocalDragActive() || (type != 6 && !release)) return;
        drag_.released = release;
        updateDrag();
    }
    void publishDragFormats() {
        auto types = formatIds(dragFormats_);
        if (types.size() > 3) writePropertyChunks<Id>(atoms_.xdndTypeList, 4u, types);
        std::vector<Id> actions;
        for (auto action : {DragAction::Copy, DragAction::Move, DragAction::Link})
            if (hasAction(drag_.allowed, action)) actions.push_back(actionAtom(action));
        writePropertyChunks<Id>(atoms_.actionList, 4u, actions);
    }
    bool startDrag(ClipboardMimeData data, DragAction allowed) override {
        return startDrag(OutboundDragRequest{std::move(data), {}, allowed});
    }
    Formats dragFormats(const OutboundDragRequest& request) const {
        auto offered = formats(request.immediate);
        if (offered.empty() && !request.immediate.entries.empty()) return {};
        for (const auto& type : request.deferredFormats) {
            auto target = mimeAtom(type);
            if (!target) return {};
            offered[target] = type;
        }
        return offered;
    }
    bool startDrag(OutboundDragRequest request) override {
        if (!isVisible() || !pressedButton_ || isLocalDragActive() || !atoms_.xdndSelection)
            return false;
        if (!detail::validOutbound(request)) return false;
        auto display = session;
        display->scheduleDrain();
        auto offered = dragFormats(request);
        if (offered.empty()) return false;
        api.setSelectionOwner(conn, id, atoms_.xdndSelection, pointerEvent_.time);
        if (selectionOwner(atoms_.xdndSelection) != id) return false;
        ++dragGeneration_;
        outbound_ = std::move(request);
        dragFormats_ = std::move(offered);
        drag_.allowed = outbound_.allowedActions;
        drag_.time = pointerEvent_.time;
        publishDragFormats();
        updateDrag();
        display->api.flush(display->conn);
        return true;
    }
    void client(const ClientMessage& e) {
        if (e.format != 32) return;
        const std::array<Id, 5> data{e.data[0], e.data[1], e.data[2], e.data[3], e.data[4]};
        if (e.atom == atoms_.protocols && data[0] == atoms_.deletion) return queueNativeClose();
        if (e.atom == atoms_.xdndEnter) return handleXdndEnter(data);
        if (e.atom == atoms_.xdndPosition) return handleXdndPosition(data);
        if (e.atom == atoms_.xdndLeave) return handleXdndLeave(data[0]);
        if (e.atom == atoms_.xdndDrop) return handleXdndDrop(data);
        sourceMessage(e.atom, data);
    }
    void sourceMessage(Id message, const std::array<Id, 5>& data) {
        if (message == atoms_.xdndStatus) return dragStatus(data);
        if (message != atoms_.xdndFinished || !drag_.dropped || drag_.finished || data[0] != drag_.target)
            return;
        if (drag_.version >= 5 && (!(data[1] & 1) || !hasAction(drag_.allowed, dragAction(data[2]))))
            return endDrag();
        drag_.finished = true;
        cancelTimer(dragTimer_);
        finishIfDrained();
    }
    void handleLeave(const Event& e) {
        if (e.mode == 1 || e.mode == 2 || e.detail == 2) return;
        clicks_.reset();
        if ((e.state & 0x1F00u) == 0u) {
            injectEvent(PointerMoveEvent{-1e9f, -1e9f, modifiers(e.state)});
        }
        injectPlatformEvent(PointerLeaveEvent{});
    }
    void handleFocus(const FocusEventX11& e, bool focused) {
        if (e.mode == 1 || e.mode == 2 || e.detail == 2 || e.detail == 5) return;
        if (!focused) {
            if (!isLocalDragActive()) pressedButton_ = 0;
            xkb_.resetCompose();
            xkb_.mods = 0;
            clicks_.reset();
        }
        injectEvent(FocusEvent{focused});
    }
    void input(const Event& e, int type) {
        if (type == 2 || type == 3) handleKey(e, type == 2);
        else if (type >= 4 && type <= 6) pointer(e, type);
        else if (type == 8) handleLeave(e);
    }
    void processMisc(void* data, int type) {
        if (type == 17) {
            if (static_cast<const DestroyNotify*>(data)->window == id) finishClose();
        } else if (type == 21) updateDecorationMode(); // ReparentNotify, including older window managers.
        else if (type == 28) propertyNotify(*static_cast<PropertyNotify*>(data));
        else if (type == 29) selectionClear(*static_cast<SelectionClear*>(data));
        else if (type == 30) selectionRequest(*static_cast<SelectionRequest*>(data));
        else if (type == 31) selectionNotify(*static_cast<SelectionNotify*>(data));
        else if (type == 33) client(*static_cast<ClientMessage*>(data));
        else if (type == 34) loadXkbKeymap();
    }
    void updateMapped(bool mapped) {
        mapped_ = mapped && isVisible();
        if (!mapped_) {
            pressedButton_ = 0;
            return;
        }
        // Iconification can unmap the window before the WM publishes its state.
        managed_ = true;
        WeakRef<XcbWindow> self(*this);
        if (!owner && !isToast()) readWmState();
        if (!self.alive() || isClosed()) return;
        if (auto pending = std::exchange(pendingMapConfigure_, {})) applyConfigure(*pending);
        if (!self.alive() || pendingMapIcon_.empty()) return;
        // A window manager can install its default icon while mapping us.
        // Replay the application icon once mapping is complete.
        auto words = std::exchange(pendingMapIcon_, {});
        writePropertyChunks<Id>(atoms_.icon, 6u, words);
        api.flush(conn);
    }
    void process(void* data) {
        const int type = *static_cast<Byte*>(data) & 127;
        if (type == 9 || type == 10) handleFocus(*static_cast<FocusEventX11*>(data), type == 9);
        else if (type <= 8) input(*static_cast<Event*>(data), type);
        else if (type == 12) requestFrame();
        else if (type == 15) obscured_ = static_cast<Byte*>(data)[8] == 2; // FullyObscured
        else if (type == 18 || type == 19) updateMapped(type == 19); // UnmapNotify, MapNotify
        else if (type == 22) configure(*static_cast<Configure*>(data));
        else processMisc(data, type);
    }
    int waitFdReadable(std::chrono::steady_clock::time_point deadline, short& revents) const {
        revents = 0;
        if (api.error(conn)) return 0;
        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline) return 0;
        const auto remainMs =
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
        pollfd p{api.fd(conn), POLLIN, 0};
        const int ready = ::poll(&p, 1, int(std::max<long long>(1, remainMs)));
        revents = p.revents;
        return ready;
    }
    void* waitForNextEvent(std::chrono::steady_clock::time_point deadline) const {
        for (;;) {
            if (auto* ev = api.poll(conn)) return ev;
            short revents = 0;
            const int ready = waitFdReadable(deadline, revents);
            if (ready < 0 && errno == EINTR) continue;
            if (ready <= 0) return nullptr;
            if (auto* ev = api.poll(conn)) return ev;
            if ((revents & (POLLERR | POLLHUP | POLLNVAL)) != 0) return nullptr;
        }
    }
    bool isTargetPropertyNotify(const void* raw, Id prop) const {
        if ((*static_cast<const Byte*>(raw) & 127) != 28) return false;
        const auto& ev = *static_cast<const PropertyNotify*>(raw);
        return ev.window == id && ev.atom == prop && ev.state == 0;
    }
    Id acquireClipProperty(Id reqTime, Id target) const {
        return clipPool_.acquire(
            [this](std::size_t index) {
                const std::string name = "NUSKI_CLIP_" + std::to_string(index);
                return atom(name.c_str());
            },
            reqTime, target);
    }
    void deleteWindowProperty(Id propAtom) const {
        deleteProperty(id, propAtom);
    }
    bool isIncrType(Id actualType) const noexcept {
        return atoms_.incr != 0u && actualType == atoms_.incr;
    }
    Id propertyType(Id propAtom) const {
        if (!conn || !id || !propAtom) return 0u;
        auto* r = api.getPropertyReply(
            conn, api.getProperty(conn, 0, id, propAtom, 0u, 0, 0), nullptr);
        if (!r) return 0u;
        const Id type = r->type;
        std::free(r);
        return type;
    }
    bool drainIncrChunkAndCheckTerminator(Id propAtom, Id& actualType) const {
        actualType = 0u;
        auto* r = api.getPropertyReply(
            conn, api.getProperty(conn, 1, id, propAtom, 0u, 0, 0), nullptr);
        if (!r) return false;
        actualType = r->type;
        const bool empty = r->bytesAfter == 0u && api.getPropertyLength(r) == 0;
        const bool needsDelete = actualType != 0u && r->bytesAfter > 0u;
        std::free(r);
        if (needsDelete) deleteWindowProperty(propAtom);
        return actualType != 0u && empty;
    }
    void drainQuarantinedIncrProperty(Id propAtom) const {
        Id actualType = 0u;
        const bool empty = drainIncrChunkAndCheckTerminator(propAtom, actualType);
        clipPool_.resolveIncrTerminator(propAtom, actualType, empty);
    }
    void drainQuarantinedXdndIncrProperty(Id propAtom) {
        Id actualType = 0u;
        const bool empty = drainIncrChunkAndCheckTerminator(propAtom, actualType);
        xdnd_.resolveDropIncrTerminator(propAtom, actualType, empty);
    }
    void handleClipPropertyNotify(Id propAtom) const {
        if (clipPool_.isIncrQuarantined(propAtom)) {
            drainQuarantinedIncrProperty(propAtom);
        }
    }
    bool isUniqueServerTimestamp(Id ts) const noexcept {
        return ts != 0u && ts != lastServerTime_ && ts != xdnd_.pendingDropTimestamp() &&
               !xdnd_.hasQuarantinedTimestamp(ts) && !clipPool_.hasReqTime(ts);
    }
    detail::TimestampNotifyAction classifyTimestampWaitEvent(const void* raw,
                                                             Id requestSeq) const noexcept {
        if ((*static_cast<const Byte*>(raw) & 127) != 28) {
            return detail::TimestampNotifyAction::NotTimestamp;
        }
        const auto& ev = *static_cast<const PropertyNotify*>(raw);
        return detail::classifyTimestampPropertyNotify(
            ev.window, ev.atom, ev.state, ev.sequence, id, atoms_.timestampProp, requestSeq);
    }
    std::optional<Id> fetchTimestampOnce(std::chrono::steady_clock::time_point deadline) const {
        const char empty = 0;
        const Cookie cookie = api.property(conn, 2, id, atoms_.timestampProp, 4u, 8, 0, &empty);
        api.flush(conn);
        while (std::chrono::steady_clock::now() < deadline) {
            void* raw = waitForNextEvent(deadline);
            if (!raw) break;
            const auto action = classifyTimestampWaitEvent(raw, Id(cookie.sequence));
            if (action == detail::TimestampNotifyAction::NotTimestamp) {
                handleOtherClipboardWaitEvent(raw);
                continue;
            }
            const Id ts = static_cast<const PropertyNotify*>(raw)->time;
            std::free(raw);
            if (action == detail::TimestampNotifyAction::Accept) return ts;
        }
        return std::nullopt;
    }
    Id fetchServerTimestamp(std::chrono::steady_clock::time_point deadline) const {
        if (!conn || !atoms_.timestampProp) return 0u;
        DrainGuard guard{this};
        while (std::chrono::steady_clock::now() < deadline) {
            const auto ts = fetchTimestampOnce(deadline);
            if (!ts) return 0u;
            if (isUniqueServerTimestamp(*ts)) {
                lastServerTime_ = *ts;
                return *ts;
            }
            ::poll(nullptr, 0, 1);
        }
        return 0u;
    }
    bool resolveUnresolvedClipboardProperty(const SelectionNotify& ev) const {
        if (!clipPool_.matchesUnresolvedNotify(ev.property, ev.time, ev.target)) return true;
        const Id actualType = propertyType(ev.property);
        if (clipPool_.quarantineIfUnresolvedIncr(ev.property, isIncrType(actualType))) {
            deleteWindowProperty(ev.property);
            return true;
        }
        if (clipPool_.resolveStale(ev.property, ev.time, ev.target)) {
            deleteWindowProperty(ev.property);
        }
        return true;
    }
    bool consumeStaleClipboardNotify(const SelectionNotify& ev) const {
        if (ev.requestor != id) return false;
        if (ev.selection != xaPrimary && (!atoms_.clipboard || ev.selection != atoms_.clipboard))
            return false;
        return consumeStaleClipboardProperty(ev);
    }
    bool consumeStaleClipboardProperty(const SelectionNotify& ev) const {
        if (ev.property == 0u) {
            clipPool_.resolveStale(0u, ev.time, ev.target);
            return true;
        }
        if (clipPool_.isActive(ev.property) || clipPool_.isIncrQuarantined(ev.property)) {
            return true;
        }
        if (clipPool_.isUnresolved(ev.property)) return resolveUnresolvedClipboardProperty(ev);
        if (clipPool_.contains(ev.property)) deleteWindowProperty(ev.property);
        return true;
    }
    bool isClipboardSelectionNotify(const void* raw, Id reqProp, Id selection) const {
        if ((*static_cast<const Byte*>(raw) & 127) != 31) return false;
        const auto& ev = *static_cast<const SelectionNotify*>(raw);
        return ev.requestor == id && ev.selection == selection &&
               clipPool_.matchesActive(reqProp, ev.property, ev.time, ev.target);
    }
    bool handleSelfWaitPropertyNotify(const PropertyNotify& ev) const {
        if (ev.state == 1) return handleOutgoingIncrDelete(ev.window, ev.atom);
        if (ev.state != 0) return false;
        if (atoms_.timestampProp && ev.atom == atoms_.timestampProp) return true;
        if (clipPool_.isIncrQuarantined(ev.atom)) {
            drainQuarantinedIncrProperty(ev.atom);
            return true;
        }
        return false;
    }
    bool handleWaitPropertyNotify(const PropertyNotify& ev) const {
        switch (detail::classifyWaitPropertyNotify(ev.window, ev.state, id, root_)) {
            case detail::WaitPropertyAction::ForeignDelete:
                return handleOutgoingIncrDelete(ev.window, ev.atom);
            case detail::WaitPropertyAction::ForeignIgnore:
                return true;
            case detail::WaitPropertyAction::Defer:
                return false;
            case detail::WaitPropertyAction::SelfWindow:
                return handleSelfWaitPropertyNotify(ev);
        }
        return false;
    }
    bool handleClipboardWaitEvent(void* raw) const {
        const int type = *static_cast<Byte*>(raw) & 127;
        if (type == 30) {
            const auto& request = *static_cast<SelectionRequest*>(raw);
            if (request.owner != id || request.selection == atoms_.xdndSelection) return false;
            clipboardRequest(request);
            return true;
        }
        if (type == 31) return consumeStaleClipboardNotify(*static_cast<SelectionNotify*>(raw));
        if (type == 28) {
            auto& e = *static_cast<PropertyNotify*>(raw);
            if (e.window != id && session->windows.contains(e.window)) return false;
            return handleWaitPropertyNotify(e);
        }
        return false;
    }
    void handleOtherClipboardWaitEvent(void* raw) const {
        if (handleClipboardWaitEvent(raw)) std::free(raw);
        else session->deferred.push_back(raw);
    }
    std::string readClipboardIncr(Id prop, Id target, bool& completed) const {
        completed = false;
        detail::IncrBuffer incr(ClipboardMimeData::kMaxBytes);
        incr.begin();
        const auto start = std::chrono::steady_clock::now();
        const auto totalDeadline = start + std::chrono::seconds(10);
        auto inactivityDeadline = start + std::chrono::milliseconds(500);
        while (std::chrono::steady_clock::now() < std::min(inactivityDeadline, totalDeadline)) {
            void* raw = waitForNextEvent(std::min(inactivityDeadline, totalDeadline));
            if (!raw) break;
            if (!isTargetPropertyNotify(raw, prop)) {
                handleOtherClipboardWaitEvent(raw);
                continue;
            }
            std::free(raw);
            Id actualType{};
            auto chunk = readProperty(id, prop, 0u, true, actualType, ClipboardMimeData::kMaxBytes);
            detail::ReceivedBytesWipe wipe{chunk};
            if (!chunk) return {};
            if (actualType == 0u) continue;
            if (actualType != target) return {};
            inactivityDeadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
            const auto status = incr.append(*chunk);
            if (status == detail::IncrBuffer::ChunkStatus::Complete) {
                completed = true;
                return incr.take();
            }
            if (status == detail::IncrBuffer::ChunkStatus::Overflow) return {};
        }
        return {};
    }
    std::string finishClipboardNotify(const SelectionNotify& ev, Id target, Id reqProp,
                                      bool& converted) const {
        if (ev.property == 0) {
            clipPool_.markFree(reqProp);
            return {};
        }
        Id actualType{};
        auto bytes = readProperty(id, ev.property, 0u, true, actualType, ClipboardMimeData::kMaxBytes);
        detail::ReceivedBytesWipe wipe{bytes};
        std::string payload;
        bool releaseSlot = true;
        if (bytes && isIncrType(actualType)) {
            bool incrCompleted = false;
            payload = readClipboardIncr(ev.property, target, incrCompleted);
            releaseSlot = converted = incrCompleted;
        } else if (isIncrType(actualType)) {
            releaseSlot = false;
        } else if (bytes && actualType == target) {
            payload = *bytes;
            converted = true;
        }
        if (releaseSlot) clipPool_.markFree(reqProp);
        else clipPool_.markIncrQuarantined(reqProp);
        if (target != 31u) return payload;
        detail::ClipboardWipe wipeLatin{payload};
        return detail::latin1ToUtf8(payload);
    }
    std::string requestClipboardTarget(Id selection, Id target, std::chrono::steady_clock::time_point deadline,
                                       bool& converted) const {
        converted = false;
        const Id reqTime = fetchServerTimestamp(deadline);
        if (!reqTime) return {};
        const Id reqProp = acquireClipProperty(reqTime, target);
        if (!reqProp) return {};
        api.deleteProperty(conn, id, reqProp);
        api.convertSelection(conn, id, selection, target, reqProp, reqTime);
        api.flush(conn);
        while (std::chrono::steady_clock::now() < deadline) {
            void* raw = waitForNextEvent(deadline);
            if (!raw) break;
            if (!isClipboardSelectionNotify(raw, reqProp, selection)) {
                handleOtherClipboardWaitEvent(raw);
                continue;
            }
            const auto ev = *static_cast<SelectionNotify*>(raw);
            std::free(raw);
            return finishClipboardNotify(ev, target, reqProp, converted);
        }
        clipPool_.markUnresolved(reqProp);
        return {};
    }
public:
    XcbWindow(const WindowConfig& c, EventLoop& loop, std::shared_ptr<XcbDisplay> display)
        : MimeWindow(c, &loop), session(std::move(display)), api(session->api),
          conn(session->conn), serverKey_(session->serverKey_) {}
    std::unique_ptr<WindowBase> makePopup(const WindowConfig& c, const PopupConfig& config,
                                              EventLoop& loop) const override {
        auto child = std::make_unique<XcbWindow>(c, loop, session);
        child->owner = id;
        if (!child->init(&config)) return {};
        return child;
    }
    ~XcbWindow() override {
        dismissChildren();
        detachLifetime();
        cancelTimer(dropTimer_);
        pressedButton_ = 0;
        endDrag();
        forgetPrimary();
        forgetClipboard();
        session->windows.erase(id);
        freeCursors();
        if (gc) api.freeGc(conn, gc);
        if (id) api.destroy(conn, id);
        api.flush(conn);
    }
    bool validInitialSize() const noexcept {
        return validDimension(physicalWidth(), physicalHeight());
    }
    void updateDecorationMode() {
        if (!config_.decorated || isToast()) return;
        const auto mode = session->hasWindowManager() ? WindowDecorationMode::System : WindowDecorationMode::Client;
        if (std::exchange(decorationMode_, mode) != mode && id) requestFrame();
    }
    void publishIdentityProperties() const {
        constexpr Id wmClass = 67, wmClientMachine = 36, stringType = 31, cardinal = 6;
        const auto payload = detail::wmClassPayload(config_.appId);
        writePropertyChunks<char>(wmClass, stringType, payload);

        // A PID only identifies a process together with its client machine.
        std::array<char, 256> hostname{};
        if (::gethostname(hostname.data(), hostname.size()) != 0 ||
            hostname.front() == '\0' || hostname.back() != '\0') return;
        api.property(conn, 0, id, wmClientMachine, stringType, 8,
                     Id(std::strlen(hostname.data())), hostname.data());
        if (const auto pid = ::getpid(); atoms_.netWmPid && pid > 0) {
            const Id value = static_cast<Id>(pid);
            api.property(conn, 0, id, atoms_.netWmPid, cardinal, 32, 1, &value);
        }
    }
    void writeToastTypeAndState() const {
        constexpr Id atomType = 4;
        if (atoms_.netWmWindowType && atoms_.netWmWindowTypeNotification) {
            api.property(conn, 0, id, atoms_.netWmWindowType, atomType, 32, 1,
                         &atoms_.netWmWindowTypeNotification);
        }
        const Id states[]{atoms_.netWmStateAbove, atoms_.netWmStateSkipTaskbar,
                          atoms_.netWmStateSkipPager};
        if (atoms_.netWmState && std::all_of(states, states + 3, [](Id value) { return value != 0; })) {
            api.property(conn, 0, id, atoms_.netWmState, atomType, 32, 3, states);
        }
    }
    void writeToastHints() const {
        if (atoms_.motifHints) {
            const Id hints[]{1u << 1, 0, 0, 0, 0}; // MWM_HINTS_DECORATIONS, decorations = 0
            api.property(conn, 0, id, atoms_.motifHints, atoms_.motifHints, 32, 5, hints);
        }
        std::array<Id, 9> inputHints{};
        inputHints[0] = 1u; // InputHint: the WM must not give this toast keyboard focus.
        const Id wmHints = atoms_.wmHints ? atoms_.wmHints : 35u;
        api.property(conn, 0, id, wmHints, wmHints, 32, Id(inputHints.size()), inputHints.data());
        if (atoms_.netWmUserTime) {
            const Id never = 0;
            api.property(conn, 0, id, atoms_.netWmUserTime, 6u, 32, 1, &never);
        }
    }
    void setupToastProperties() const {
        writeToastTypeAndState();
        writeToastHints();
    }
    void setupWindowProperties() {
        // Predefined ICCCM atoms WM_TRANSIENT_FOR (68) and WINDOW (33).
        if (owner) api.property(conn, 0, id, 68, 33, 32, 1, &owner);
        if (isToast()) setupToastProperties();
        else if (!owner && !config_.decorated && atoms_.motifHints) {
            const Id hints[]{1u << 1, 0, 0, 0, 0}; // MWM_HINTS_DECORATIONS, decorations = 0
            api.property(conn, 0, id, atoms_.motifHints, atoms_.motifHints, 32, 5, hints);
        }
        api.property(conn, 0, id, atoms_.protocols, 4, 32, 1, &atoms_.deletion);
        if (atoms_.xdndAware) {
            const Id version = 5u;
            api.property(conn, 0, id, atoms_.xdndAware, 4, 32, 1, &version);
        }
        xdnd_.setAtoms({atoms_.uriList, atoms_.xdndActionCopy, atoms_.xdndProps});
        initCursorFont();
        loadXkbKeymap();
        refreshWorkArea();
        refreshDpiScale();
        publishIdentityProperties();
        setTitle(config_.title);
    }
    bool init(const PopupConfig* popup = nullptr, bool requireWindowManager = false) {
        if (!validInitialSize()) return false;
        updateDecorationMode();
        if (requireWindowManager && decorationMode_ != WindowDecorationMode::System) return false;
        initAtoms();
        if (!atoms_.protocols || !atoms_.deletion) return false;
        if (!create(*session->selected, popup)) return false;
        setupWindowProperties();
        attach(SurfaceKind::Xcb, conn, nullptr, id);
        session->windows.emplace(id, this);
        if (config_.visible) show();
        session->drain();
        return !isClosed();
    }
    void setTitle(std::string_view title) override {
        WindowBase::setTitle(title);
        api.property(conn, 0, id, 39, 31, 8, Id(config_.title.size()), config_.title.data());
        api.property(conn, 0, id, atoms_.titleAtom, atoms_.utf8, 8,
                     Id(config_.title.size()), config_.title.data());
        api.flush(conn);
    }
    static void appendIconWords(std::vector<Id>& words, const gfx::Image& icon) {
        // Allow one full 1024-square image plus its two-word header.
        constexpr std::size_t maxWords = 1024u * 1024u + 2u;
        if (!detail::validIcon(icon)) return;
        const auto& rgba = icon.pixels;
        if (2u + rgba.size() / 4u > maxWords - words.size()) return;
        words.push_back(icon.width);
        words.push_back(icon.height);
        for (std::size_t i = 0; i < rgba.size(); i += 4) {
            words.push_back((Id(rgba[i + 3]) << 24) | (Id(rgba[i]) << 16) |
                            (Id(rgba[i + 1]) << 8) | Id(rgba[i + 2]));
        }
    }
    void setIcon(std::span<const gfx::Image> icons) override {
        if (isClosed() || !atoms_.icon) return;
        std::vector<Id> words;
        for (const auto& icon : icons) appendIconWords(words, icon);
        pendingMapIcon_ = {};
        if (words.empty()) return deleteProperty(id, atoms_.icon);
        writePropertyChunks<Id>(atoms_.icon, 6u, words);
        api.flush(conn);
        if (isVisible() && !mapped_) pendingMapIcon_ = std::move(words);
    }
    void setCursor(CursorShape shape) override {
        WindowBase::setCursor(shape);
        if (!conn || !id) return;
        if (shape == CursorShape::Hidden) {
            ensureHiddenCursor();
            if (!hiddenCursor_) return;
            api.changeAttributes(conn, id, 1u << 14, &hiddenCursor_);
            api.flush(conn);
            return;
        }
        const auto& glyphs = detail::xcbGlyphs;
        const auto index = std::size_t(shape);
        if (!cursorFont_ || index >= cursors_.size()) return;
        if (!cursors_[index]) {
            cursors_[index] = api.generate(conn);
            const Word glyph = glyphs[index];
            api.createGlyphCursor(conn, cursors_[index], cursorFont_, cursorFont_,
                                  glyph, Word(glyph + 1), 0, 0, 0, 0xffff, 0xffff, 0xffff);
        }
        api.changeAttributes(conn, id, 1u << 14, &cursors_[index]);
        api.flush(conn);
    }
    bool isExposed() const noexcept override {
        return WindowBase::isExposed() && mapped_ && !obscured_;
    }
    gfx::RectF availableWorkArea() const noexcept override {
        return {workAreaPx_.x / scale(), workAreaPx_.y / scale(),
                workAreaPx_.width / scale(), workAreaPx_.height / scale()};
    }
    bool interactive(Id direction) {
        if (!isVisible() || !mapped_ || owner || isToast() || !pressedButton_ || isLocalDragActive())
            return false;
        if (!atoms_.moveResize || !session->hasWindowManager()) return false;
        const Id button = std::exchange(pressedButton_, Byte{});
        api.ungrabPointer(conn, 0);
        sendClientMessage(root_, id, atoms_.moveResize, (1u << 20) | (1u << 19),
                          {Id(pointerEvent_.rootX), Id(pointerEvent_.rootY), direction, button, 1});
        return true;
    }
    bool startInteractiveMove() override { return interactive(8); }
    bool startInteractiveResize(Id edge) override {
        const int direction = detail::resizeDirection(edge);
        return direction >= 0 && config_.resizable && interactive(Id(direction));
    }
    void minimize() override {
        if (isClosed()) return;
        sendClientMessage(root_, id, atoms_.wmChangeState, (1u << 20) | (1u << 19), {3u, 0u, 0u, 0u, 0u});
    }
    void requestWmState(bool enabled, Id first, Id second = 0) {
        if (isClosed() || !atoms_.netWmState || !first || owner || isToast()) return;
        if (mapped_ || isVisible()) {
            return sendClientMessage(root_, id, atoms_.netWmState, (1u << 20) | (1u << 19),
                                     {enabled ? 1u : 0u, first, second, 1u, 0u});
        }
        writeInitialState(enabled, first, second);
    }
    void writeInitialState(bool enabled, Id first, Id second) {
        // A withdrawn window has no WM to receive client messages yet.
        auto states = readPropertyAtoms(id, atoms_.netWmState, 4u);
        for (Id atom : {first, second}) {
            if (!atom) continue;
            std::erase(states, atom);
            if (enabled) states.push_back(atom);
        }
        if (states.empty()) return deleteProperty(id, atoms_.netWmState);
        writePropertyChunks<Id>(atoms_.netWmState, 4u, states);
        api.flush(conn);
    }
    void setMaximized(bool maximized) override {
        if (atoms_.netWmMaxHorz) requestWmState(maximized, atoms_.netWmMaxVert, atoms_.netWmMaxHorz);
    }
    void setFullscreen(bool fullscreen) override {
        requestWmState(fullscreen, atoms_.netWmFullscreen);
    }
    bool setAlwaysOnTop(bool enabled) override {
        if (isClosed() || !atoms_.netWmState || !atoms_.netWmStateAbove || owner || isToast())
            return false;
        requestWmState(enabled, atoms_.netWmStateAbove);
        return true;
    }
    bool flushPendingExternalPresent(std::uint32_t w, std::uint32_t h) override {
        return config_.externalPresent && isExposed() &&
               w == physicalWidth() && h == physicalHeight();
    }
    void activate(std::string_view) override {
        if (isToast() || isClosed()) return;
        if (!isVisible()) show();
        sendClientMessage(root_, id, atoms_.activeWindow, (1u << 20) | (1u << 19),
                          {1u, lastInputTime_, 0u, 0u, 0u});
    }
    bool requestSize(std::uint32_t width, std::uint32_t height) override {
        if (owner || isClosed() || !id || !width || !height) return false;
        const float factor = scale();
        const unsigned physW = detail::pixels(width, factor);
        const unsigned physH = detail::pixels(height, factor);
        if (!validDimension(physW, physH)) return false;
        if (!isToast()) return resizeTop(width, height, physW, physH);
        positionToast(physW, physH, factor);
        publishSizeHints(physW, physH, factor);
        const Id values[]{static_cast<Id>(std::int32_t{originX}),
                          static_cast<Id>(std::int32_t{originY}), physW, physH};
        api.configureWindow(conn, id, 0xfu, values);
        if (api.flush(conn) <= 0) return false;
        WeakRef<XcbWindow> self(*this);
        injectEvent(ResizeEvent{width, height, physW, physH, factor});
        if (self.alive()) requestFrame();
        return true;
    }
    bool resizeTop(unsigned width, unsigned height, unsigned physW, unsigned physH) {
        if (!isFloatingNormalState()) return false;
        config_.minWidth = std::min(config_.minWidth, width);
        config_.minHeight = std::min(config_.minHeight, height);
        publishSizeHints(physW, physH, scale());
        const Id values[]{physW, physH};
        api.configureWindow(conn, id, 0xcu, values); // width and height only
        if (api.flush(conn) <= 0) return false;
        // Managed windows must wait for the WM's actual ConfigureNotify.
        if (!isVisible() && !mapped_) injectEvent(ResizeEvent{width, height, physW, physH, scale()});
        return true;
    }
    TransferCapabilities transferCapabilities() const noexcept override {
        const bool clipboard = conn && atoms_.clipboard;
        const bool drag = conn && atoms_.xdndSelection;
        const bool ready = drag && isVisible() && pressedButton_ && !isLocalDragActive();
        return {clipboard, clipboard && !isClosed(), drag, drag, ready, drag};
    }
    void setPrimarySelectionText(std::string_view text) override {
        if (!conn || isClosed()) return;
        auto data = detail::singleMime(detail::plainMime, text);
        if (!data.valid()) return;
        DrainGuard guard{this};
        auto offered = formats(data);
        if (offered.empty()) return;
        const Id ts = fetchServerTimestamp(std::chrono::steady_clock::now() + std::chrono::milliseconds(100));
        api.setSelectionOwner(conn, id, xaPrimary, ts);
        api.flush(conn);
        forgetPrimary();
        if (selectionOwner(xaPrimary) != id) return;
        primaryTime_ = ts;
        primary_ = std::move(data);
        primaryFormats_ = std::move(offered);
        primaryRegistry_->set(serverKey_, id, primary_);
    }
    std::string primarySelectionText() const override {
        auto data = readSelection(xaPrimary, *primaryRegistry_, {&detail::plainMime, 1});
        detail::PayloadWipe wipe{data};
        if (data.entries.empty()) return {};
        return std::string(detail::byteView(data.entries.front()));
    }
    bool setClipboardData(ClipboardMimeData data) override {
        if (!conn || !atoms_.clipboard || isClosed() || !data.valid()) return false;
        DrainGuard guard{this};
        auto offered = formats(data);
        if (offered.empty()) return false;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(100);
        const Id ts = fetchServerTimestamp(deadline);
        api.setSelectionOwner(conn, id, atoms_.clipboard, ts);
        api.flush(conn);
        const Id currentOwner = selectionOwner(atoms_.clipboard);
        forgetClipboard();
        if (currentOwner != id) return false;
        selection_ = std::move(data);
        clipFormats_ = std::move(offered);
        ownsClipboard_ = true;
        detail::advanceClipboardToken(clipboardToken_);
        clipboardOwnerTime_ = ts;
        clipboardOwnerTimeUnknown_ = (ts == 0u);
        clipboardRegistry_->set(serverKey_, id, selection_);
        return true;
    }
    bool ownsClipboard(std::uint64_t expectedToken) const override {
        return WindowBase::ownsClipboard(expectedToken) && selectionOwner(atoms_.clipboard) == id;
    }
    bool clearClipboard(std::uint64_t expectedToken) override {
        if (!ownsClipboard(expectedToken)) return false;
        const Id ownerTime = clipboardOwnerTime_;
        const bool unknownTime = clipboardOwnerTimeUnknown_;
        if (unknownTime || ownerTime == 0u) {
            forgetClipboard();
            detail::advanceClipboardToken(clipboardToken_);
            return false;
        }
        api.setSelectionOwner(conn, 0u, atoms_.clipboard, ownerTime);
        api.flush(conn);
        forgetClipboard();
        detail::advanceClipboardToken(clipboardToken_);
        return selectionOwner(atoms_.clipboard) != id;
    }
    ClipboardMimeData requestMime(Id selection, std::string_view type,
                                  std::chrono::steady_clock::time_point deadline) const {
        std::array<Id, 4> targets{mimeAtom(type)};
        if (detail::sameMime(type, detail::plainMime))
            targets = {atoms_.utf8, atoms_.utf8Plain, atoms_.plain, 31u};
        for (auto target : targets) {
            if (!target || std::chrono::steady_clock::now() >= deadline) continue;
            bool converted = false;
            auto bytes = requestClipboardTarget(selection, target, deadline, converted);
            detail::ClipboardWipe wipe{bytes};
            if (converted) return detail::singleMime(type, bytes);
        }
        return {};
    }
    ClipboardMimeData clipboardData(std::span<const std::string_view> types) const override {
        return readSelection(atoms_.clipboard, *clipboardRegistry_, types);
    }
    ClipboardMimeData readSelection(Id selection, LocalSelections& localSelections,
                                    std::span<const std::string_view> types) const {
        if (!conn || !selection) return {};
        DrainGuard guard{this};
        const Id current = selectionOwner(selection);
        if (!current) return {};
        if (auto local = localSelections.find(serverKey_, current, types)) return std::move(*local);
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
        for (auto type : types) {
            if (std::chrono::steady_clock::now() >= deadline) break;
            auto result = requestMime(selection, type, deadline);
            if (!result.entries.empty()) return result;
        }
        return {};
    }
    void show() override {
        if (isClosed()) return;
        api.map(conn, id);
        api.flush(conn);
        WindowBase::show();
    }
    void hide() override {
        WindowBase::hide();
        pressedButton_ = 0;
        xkb_.resetCompose();
        WeakRef<XcbWindow> self(*this);
        endDrag();
        if (!self.alive() || isVisible()) return;
        api.unmap(conn, id);
        const bool wasManaged = managed_;
        const bool wasMapped = mapped_;
        managed_ = mapped_ = false;
        pendingMapConfigure_.reset();
        if (wasManaged && (!wasMapped || icccmIconic_ || ewmhHidden_)) {
            // Iconification can unmap the window before either state property arrives.
            UnmapNotify event{};
            event.type = 18;
            event.event = root_;
            event.window = id;
            api.sendEvent(conn, 0, root_, (1u << 20) | (1u << 19),
                          reinterpret_cast<const char*>(&event));
        }
        // finishClose hides before delivering CloseEvent. Keep the closing snapshot.
        if (!isClosed()) {
            tiled_ = icccmIconic_ = ewmhHidden_ = false;
            state_ = {};
            restoreMaximized_ = false;
        }
        api.flush(conn);
        cancelIncoming();
    }
    void putBand(std::span<const Byte> bytes, unsigned w, unsigned y0, unsigned y1) {
        // Leave room for the PutImage header within the core request limit.
        const unsigned stride = w * 4;
        const unsigned rows = std::max(1u, (65535 * 4 - 24) / stride);
        for (unsigned y = y0; y < y1; y += rows) {
            const unsigned count = std::min(rows, y1 - y);
            api.put(conn, 2, id, gc, Word(w), Word(count), 0, Coord(y), 0, depth,
                    count * stride, bytes.data() + std::size_t(y) * stride);
        }
    }
    void putMergedBands(std::span<const Byte> bytes, unsigned w,
                        std::vector<std::pair<unsigned, unsigned>>& bands) {
        std::sort(bands.begin(), bands.end());
        unsigned y0 = bands[0].first, y1 = bands[0].second;
        for (std::size_t i = 1; i < bands.size(); ++i) {
            if (bands[i].first <= y1) {
                y1 = std::max(y1, bands[i].second);
            } else {
                putBand(bytes, w, y0, y1);
                y0 = bands[i].first;
                y1 = bands[i].second;
            }
        }
        putBand(bytes, w, y0, y1);
    }
    bool commitSoftwarePixels(std::span<const Byte> bytes, unsigned w, unsigned h) override {
        return commitSoftwarePixels(bytes, w, h, {});
    }
    bool commitSoftwarePixels(std::span<const Byte> bytes, unsigned w, unsigned h,
                              std::span<const gfx::RectF> damage) override {
        if (config_.externalPresent || !validFrame(bytes, w, h) || w > 32767 || h > 32767)
            return false;
        // XCB can read input into its own event queue while a large PutImage
        // waits for socket space. The fd is then quiet. Drain asynchronously
        // after painting so the last click never needs a second event.
        DrainGuard guard{this};
        if (damage.empty()) {
            putBand(bytes, w, 0, h);
            return api.flush(conn) > 0;
        }
        std::vector<std::pair<unsigned, unsigned>> bands;
        bands.reserve(damage.size());
        for (const auto& rect : damage) {
            const auto r = detail::clampDamage(rect, w, h);
            if (!r.empty()) bands.emplace_back(r.y, r.y + r.height);
        }
        if (bands.empty()) return true;
        putMergedBands(bytes, w, bands);
        return api.flush(conn) > 0;
    }
};

std::vector<WeakRef<XcbWindow>> XcbDisplay::snapshotWindows() const {
    std::vector<WeakRef<XcbWindow>> list;
    list.reserve(windows.size());
    for (const auto& entry : windows) {
        if (entry.second) list.emplace_back(*entry.second);
    }
    return list;
}

#if defined(__linux__)
void XcbDisplay::themeChanged(const SystemThemeInfo& info) {
    auto pin = weak_from_this().lock();
    if (!pin) return;
    const ThemeChangedEvent event{info.dark, detail::paletteFromThemeInfo(info)};
    for (const auto& target : snapshotWindows()) {
        target.invoke([&](XcbWindow& w) { w.injectPlatformEvent(event); });
    }
}
#endif

void* XcbDisplay::coalesceConfigure(void* data) {
    const Id win = static_cast<Configure*>(data)->window;
    while (void* next = peekEvent()) {
        if ((*static_cast<Byte*>(next) & 127) != 22 ||
            static_cast<Configure*>(next)->window != win) {
            break;
        }
        std::free(data);
        data = nextEvent();
    }
    return data;
}

bool XcbDisplay::tryConsumeAutoRepeat(void* data) {
    void* next = peekEvent();
    if (!next || (*static_cast<Byte*>(next) & 127) != 2) return false;
    const auto& rel = *static_cast<Event*>(data);
    const auto& press = *static_cast<Event*>(next);
    if (press.window != rel.window || press.time != rel.time || press.detail != rel.detail) {
        return false;
    }
    void* consumed = nextEvent();
    if (auto it = windows.find(press.window); it != windows.end()) {
        it->second->handleKey(*static_cast<Event*>(consumed), true, true);
    }
    std::free(consumed);
    return true;
}

void XcbDisplay::route(void* data) {
    const int type = *static_cast<Byte*>(data) & 127;
    if (!type) return;
    const Id target = destination(data, type);
    // Mapping changes are global. Property deletes can belong to an INCR
    // transfer whose requestor is a different client.
    if (type == 34 || (type == 28 && (target == selected->root ||
                                      static_cast<PropertyNotify*>(data)->state == 1))) {
        for (const auto& winRef : snapshotWindows()) {
            winRef.invoke([data](XcbWindow& w) { w.process(data); });
        }
        return;
    }
    if (auto it = windows.find(target); it != windows.end()) it->second->process(data);
}

void XcbDisplay::dispatchEvent(void* raw) {
    ScopedEvent event(raw);
    const int type = *static_cast<Byte*>(event.get()) & 127;
    if (type == 3 && tryConsumeAutoRepeat(event.get())) return;
    if (type == 22) event.reset(coalesceConfigure(event.release()));
    route(event.get());
}

void XcbDisplay::drain() {
    auto pin = weak_from_this().lock();
    if (!pin || !conn) return;
    while (void* data = nextEvent()) dispatchEvent(data);
    if (!api.error(conn)) return;
    if (watch) loop.removeFdWatch(std::exchange(watch, 0));
    for (const auto& winRef : snapshotWindows()) {
        winRef.invoke([](XcbWindow& w) { w.finishClose(); });
    }
}
} // namespace

namespace detail {
bool xcbNativeRoleSupport(EventLoop& loop, WindowRole role) {
    auto display = sessionFor<XcbDisplay>(loop);
    if (!display) return false;
    if (role == WindowRole::TopLevel) return true;
    return role == WindowRole::NotificationToast && display->supportsNotificationType();
}
} // namespace detail

std::unique_ptr<Window> createXcb(const WindowConfig& config, EventLoop& loop, bool requireWindowManager) {
    auto display = detail::sessionFor<XcbDisplay>(loop);
    if (!display) return {};
    if (config.role == WindowRole::LayerSurface) return {};
    if (config.role == WindowRole::NotificationToast && !display->supportsNotificationType()) return {};
    auto window = std::make_unique<XcbWindow>(config, loop, std::move(display));
    if (window->init(nullptr, requireWindowManager)) return window;
    return {};
}
} // namespace nuski::window
#endif
