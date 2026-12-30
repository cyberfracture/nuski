// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#if defined(__linux__) || defined(__FreeBSD__) || defined(__OpenBSD__)
#include "window_base.h"
#include "wayland_text_input.h"
#include "platform_logic.h"
#include "xkb_helper.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <fcntl.h>
#include <map>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

namespace nuski::window {
using U = std::uint32_t;

static Key evdevMediaKey(U code) noexcept {
    constexpr std::pair<U, Key> media[]{
        {113, Key::VolumeMute}, {114, Key::VolumeDown}, {115, Key::VolumeUp},
        {128, Key::MediaStop}, {163, Key::MediaNext}, {164, Key::MediaPlayPause},
        {165, Key::MediaPrev}, {166, Key::MediaStop}, {200, Key::MediaPlayPause},
        {201, Key::MediaPlayPause}, {207, Key::MediaPlayPause},
    };
    for (auto [scan, key] : media) {
        if (code == scan) return key;
    }
    return Key::Unknown;
}

static Key evdevCode(U code) {
    static constexpr auto keys = [] {
        std::array<Key, 128> result{};
        constexpr U letters[] = {30,48,46,32,18,33,34,35,23,36,37,38,50,
                                 49,24,25,16,19,31,20,22,47,17,45,21,44};
        for (U i = 0; i < 26; ++i) result[letters[i]] = Key(U(Key::A) + i);
        for (U i = 0; i < 10; ++i) {
            result[2 + i] = Key(U(Key::Digit0) + (i + 1) % 10);
            result[59 + i] = Key(U(Key::F1) + i);
        }
        result[87] = Key::F11;
        result[88] = Key::F12;
        result[1] = Key::Escape;
        result[28] = Key::Return;
        result[14] = Key::Backspace;
        result[15] = Key::Tab;
        result[57] = Key::Space;
        result[111] = Key::Delete;
        result[102] = Key::Home;
        result[107] = Key::End;
        result[103] = Key::Up;
        result[108] = Key::Down;
        result[105] = Key::Left;
        result[106] = Key::Right;
        result[104] = Key::PageUp;
        result[109] = Key::PageDown;
        constexpr std::pair<U, Key> extra[]{
            {12, Key::Minus}, {13, Key::Equal}, {26, Key::LeftBracket}, {27, Key::RightBracket},
            {29, Key::LeftCtrl}, {39, Key::Semicolon}, {40, Key::Apostrophe}, {41, Key::Grave},
            {42, Key::LeftShift}, {43, Key::Backslash}, {51, Key::Comma}, {52, Key::Period},
            {53, Key::Slash}, {54, Key::RightShift}, {55, Key::KpMultiply}, {56, Key::LeftAlt},
            {58, Key::CapsLock}, {69, Key::NumLock}, {70, Key::ScrollLock}, {71, Key::Kp7},
            {72, Key::Kp8}, {73, Key::Kp9}, {74, Key::KpSubtract}, {75, Key::Kp4},
            {76, Key::Kp5}, {77, Key::Kp6}, {78, Key::KpAdd}, {79, Key::Kp1},
            {80, Key::Kp2}, {81, Key::Kp3}, {82, Key::Kp0}, {83, Key::KpDecimal},
            {96, Key::KpEnter}, {97, Key::RightCtrl}, {98, Key::KpDivide}, {99, Key::PrintScreen},
            {100, Key::RightAlt}, {110, Key::Insert}, {119, Key::Pause}, {125, Key::LeftSuper},
            {126, Key::RightSuper}, {127, Key::Menu},
        };
        for (auto [scan, key] : extra) result[scan] = key;
        return result;
    }();
    return code < keys.size() && keys[code] != Key::Unknown ? keys[code] : evdevMediaKey(code);
}

KeyEvent evdevKey(U code, bool down, std::uint8_t mods) {
    KeyEvent event{evdevCode(code), code, down, false, mods, {}};
    if (!down || (mods & (ModCtrl | ModAlt | ModSuper))) return event;
    constexpr std::string_view plain = "  1234567890-=  qwertyuiop[]  asdfghjkl;'` \\zxcvbnm,./";
    constexpr std::string_view shift = "  !@#$%^&*()_+  QWERTYUIOP{}  ASDFGHJKL:\"~ |ZXCVBNM<>?";
    if (code == 57) event.text = " ";
    if (code < plain.size() && plain[code] != ' ') event.text = (mods & ModShift ? shift : plain)[code];
    return event;
}

namespace {
// Minimal libwayland ABI. Bind extension version 1 so the request opcodes and
// event tables below need only cover that protocol version.
struct Proxy;
struct Interface;
struct Message {
    const char* name;
    const char* signature;
    const Interface* const* types;
};
struct Interface {
    const char* name;
    int version;
    int count;
    const Message* requests;
    int events;
    const Message* incoming;
};
struct Array { std::size_t size, alloc; void* data; };
union Arg { int i; U u; const char* s; Proxy* object; Array* a; int fd; };
using Dispatcher = int (*)(const void*, void*, U, const Message*, Arg*);
constexpr const Interface* emptyTypes[7]{};
constexpr Message destroy{"destroy", "", emptyTypes};
constexpr Message callbackDone{"done", "u", emptyTypes};
constexpr Interface callbackType{"wl_callback", 1, 0, nullptr, 1, &callbackDone};
constexpr Message configure{"configure", "u", emptyTypes};
constexpr Message shellOps[] = {destroy, {"create_positioner","n",emptyTypes},
    {"get_xdg_surface","no",emptyTypes}, {"pong","u",emptyTypes}};
constexpr Message ping{"ping","u",emptyTypes};
constexpr Interface shell{"xdg_wm_base",6,4,shellOps,1,&ping};
constexpr Message surfaceOps[] = {destroy, {"get_toplevel","n",emptyTypes},
    {"get_popup","n?oo",emptyTypes}, {"set_window_geometry","iiii",emptyTypes},
    {"ack_configure","u",emptyTypes}};
constexpr Interface xdgSurface{"xdg_surface",6,5,surfaceOps,1,&configure};
constexpr Message positionerOps[] = {destroy, {"set_size","ii",emptyTypes},
    {"set_anchor_rect","iiii",emptyTypes}, {"set_anchor","u",emptyTypes},
    {"set_gravity","u",emptyTypes}, {"set_constraint_adjustment","u",emptyTypes},
    {"set_offset","ii",emptyTypes}};
constexpr Interface positionerType{"xdg_positioner",6,7,positionerOps,0,nullptr};
constexpr Message popupOps[] = {destroy, {"grab","ou",emptyTypes}};
constexpr Message popupEvents[] = {{"configure","iiii",emptyTypes}, {"popup_done","",emptyTypes},
    {"repositioned","3u",emptyTypes}};
constexpr Interface popupType{"xdg_popup",6,2,popupOps,3,popupEvents};

constexpr Message topOps[] = {destroy, {"set_parent","?o",emptyTypes},
    {"set_title","s",emptyTypes}, {"set_app_id","s",emptyTypes},
    {"show_window_menu","ouii",emptyTypes}, {"move","ou",emptyTypes},
    {"resize","ouu",emptyTypes}, {"set_max_size","ii",emptyTypes}, {"set_min_size","ii",emptyTypes},
    {"set_maximized","",emptyTypes}, {"unset_maximized","",emptyTypes},
    {"set_fullscreen","?o",emptyTypes}, {"unset_fullscreen","",emptyTypes},
    {"set_minimized","",emptyTypes}};
constexpr Message topEvents[] = {{"configure","iia",emptyTypes}, {"close","",emptyTypes},
    {"configure_bounds","4ii",emptyTypes}, {"wm_capabilities","5a",emptyTypes}};
constexpr Interface toplevel{"xdg_toplevel",6,14,topOps,4,topEvents};

constexpr Message iconManagerOps[] = {destroy, {"create_icon","n",emptyTypes},
    {"set_icon","o?o",emptyTypes}};
constexpr Message iconManagerEvents[] = {{"icon_size","i",emptyTypes}, {"done","",emptyTypes}};
constexpr Interface iconManagerType{"xdg_toplevel_icon_manager_v1",1,3,iconManagerOps,2,iconManagerEvents};
constexpr Message iconOps[] = {destroy, {"set_name","s",emptyTypes}, {"add_buffer","oi",emptyTypes}};
constexpr Interface iconType{"xdg_toplevel_icon_v1",1,3,iconOps,0,nullptr};

// Inline zwlr-layer-shell-unstable-v1 metadata (versions 1..4), avoiding any
// external protocol or generated-code dependency.
constexpr Message layerShellOps[] = {{"get_layer_surface","no?ous",emptyTypes},
    {"destroy","3",emptyTypes}};
constexpr Interface layerShellType{"zwlr_layer_shell_v1",4,2,layerShellOps,0,nullptr};
constexpr Message layerSurfaceOps[] = {{"set_size","uu",emptyTypes},
    {"set_anchor","u",emptyTypes}, {"set_exclusive_zone","i",emptyTypes},
    {"set_margin","iiii",emptyTypes}, {"set_keyboard_interactivity","u",emptyTypes},
    {"get_popup","o",emptyTypes}, {"ack_configure","u",emptyTypes},
    destroy, {"set_layer","2u",emptyTypes}};
constexpr Message layerSurfaceEvents[] = {{"configure","uuu",emptyTypes}, {"closed","",emptyTypes}};
constexpr Interface layerSurfaceType{"zwlr_layer_surface_v1",4,9,layerSurfaceOps,2,layerSurfaceEvents};

constexpr Message primaryManagerOps[] = {{"create_source","n",emptyTypes},
    {"get_device","no",emptyTypes}, destroy};
constexpr Interface primaryManagerType{"zwp_primary_selection_device_manager_v1",1,3,primaryManagerOps,0,nullptr};
constexpr Message primarySourceOps[] = {{"offer","s",emptyTypes}, destroy};
constexpr Message primarySourceEvents[] = {{"send","sh",emptyTypes}, {"cancelled","",emptyTypes}};
constexpr Interface primarySourceType{"zwp_primary_selection_source_v1",1,2,primarySourceOps,2,primarySourceEvents};
constexpr Message primaryOfferOps[] = {{"receive","sh",emptyTypes}, destroy};
constexpr Message primaryOfferEvent{"offer","s",emptyTypes};
constexpr Interface primaryOfferType{"zwp_primary_selection_offer_v1",1,2,primaryOfferOps,1,&primaryOfferEvent};
constexpr const Interface* primaryOfferTypes[]{&primaryOfferType};
constexpr Message primaryDeviceOps[] = {{"set_selection","?ou",emptyTypes}, destroy};
constexpr Message primaryDeviceEvents[] = {{"data_offer","n",primaryOfferTypes},
    {"selection","?o",primaryOfferTypes}};
constexpr Interface primaryDeviceType{"zwp_primary_selection_device_v1",1,2,primaryDeviceOps,2,primaryDeviceEvents};

constexpr Message presentationOps[] = {destroy, {"feedback","on",emptyTypes}};
constexpr Message clockEvent{"clock_id","u",emptyTypes};
constexpr Interface presentationType{"wp_presentation",1,2,presentationOps,1,&clockEvent};

constexpr Message fractionalOps[] = {destroy, {"get_fractional_scale","no",emptyTypes}};
constexpr Interface fractionalManager{"wp_fractional_scale_manager_v1",1,2,fractionalOps,0,nullptr};
constexpr Message preferred{"preferred_scale","u",emptyTypes};
constexpr Interface fractional{"wp_fractional_scale_v1",1,1,&destroy,1,&preferred};
constexpr Message viewOps[] = {destroy, {"get_viewport","no",emptyTypes}};
constexpr Interface viewporter{"wp_viewporter",1,2,viewOps,0,nullptr};
constexpr Message viewportOps[] = {destroy, {"set_source","ffff",emptyTypes},
                                    {"set_destination","ii",emptyTypes}};
constexpr Interface viewport{"wp_viewport",1,3,viewportOps,0,nullptr};

constexpr Message activateOps[] = {destroy, {"get_activation_token","n",emptyTypes},
                                    {"activate","so",emptyTypes}};
constexpr Interface activation{"xdg_activation_v1",1,3,activateOps,0,nullptr};
constexpr Message tokenOps[] = {{"set_serial","uo",emptyTypes}, {"set_app_id","s",emptyTypes},
    {"set_surface","o",emptyTypes}, {"commit","",emptyTypes}, destroy};
constexpr Message tokenEvent{"done","s",emptyTypes};
constexpr Interface tokenType{"xdg_activation_token_v1",1,5,tokenOps,1,&tokenEvent};
constexpr Message decoOps[] = {destroy, {"get_toplevel_decoration","no",emptyTypes}};
constexpr Interface decoManager{"zxdg_decoration_manager_v1",1,2,decoOps,0,nullptr};
constexpr Message modeOps[] = {destroy, {"set_mode","u",emptyTypes}, {"unset_mode","",emptyTypes}};
constexpr Interface decoration{"zxdg_toplevel_decoration_v1",1,3,modeOps,1,&configure};
constexpr Message kdeCreate{"create","no",emptyTypes};
constexpr Message kdeDefaultMode{"default_mode","u",emptyTypes};
constexpr Interface kdeDecorManager{"org_kde_kwin_server_decoration_manager",1,1,&kdeCreate,1,&kdeDefaultMode};
constexpr Message kdeDecorOps[] = {{"release","",emptyTypes}, {"request_mode","u",emptyTypes}};
constexpr Message kdeMode{"mode","u",emptyTypes};
constexpr Interface kdeDecoration{"org_kde_kwin_server_decoration",1,2,kdeDecorOps,1,&kdeMode};

constexpr Message inputOps[] = {destroy, {"get_text_input","no",emptyTypes}};
constexpr Interface inputManager{"zwp_text_input_manager_v3",1,2,inputOps,0,nullptr};
constexpr Message textOps[] = {destroy, {"enable","",emptyTypes}, {"disable","",emptyTypes},
    {"set_surrounding_text","sii",emptyTypes}, {"set_text_change_cause","u",emptyTypes},
    {"set_content_type","uu",emptyTypes}, {"set_cursor_rectangle","iiii",emptyTypes},
    {"commit","",emptyTypes}};
constexpr Message exporterOps[] = {destroy, {"export_toplevel","no",emptyTypes}};
constexpr Interface exporterType{"zxdg_exporter_v2",1,2,exporterOps,0,nullptr};
constexpr Message exportedHandle{"handle","s",emptyTypes};
constexpr Interface exportedType{"zxdg_exported_v2",1,1,&destroy,1,&exportedHandle};
constexpr Message cursorManagerOps[] = {destroy, {"get_pointer","no",emptyTypes}};
constexpr Interface cursorManager{"wp_cursor_shape_manager_v1",1,2,cursorManagerOps,0,nullptr};
constexpr Message cursorOps[] = {destroy, {"set_shape","uu",emptyTypes}};
constexpr Interface cursorType{"wp_cursor_shape_device_v1",1,2,cursorOps,0,nullptr};
constexpr Message idleInhibitManagerOps[] = {destroy, {"create_inhibitor","no",emptyTypes}};
constexpr Interface idleInhibitManagerType{"zwp_idle_inhibit_manager_v1",1,2,idleInhibitManagerOps,0,nullptr};
constexpr Interface idleInhibitorType{"zwp_idle_inhibitor_v1",1,1,&destroy,0,nullptr};

struct Api {
    void* lib{};
    Proxy* (*connect)(const char*){};
    void (*disconnect)(Proxy*){};
    int (*roundtrip)(Proxy*){};
    int (*dispatchPending)(Proxy*){};
    int (*prepareRead)(Proxy*){};
    int (*readEvents)(Proxy*){};
    void (*cancelRead)(Proxy*){};
    int (*flush)(Proxy*){};
    int (*fd)(Proxy*){};
    Proxy* (*marshal)(Proxy*, U, const Interface*, U, U, ...){};
    int (*listen)(Proxy*, Dispatcher, const void*, void*){};
    U (*version)(Proxy*){};
    void (*drop)(Proxy*){};
    const Interface *registry{}, *compositor{}, *surface{}, *shm{}, *pool{}, *buffer{},
                    *output{}, *seat{}, *pointer{}, *keyboard{}, *dataManager{}, *device{}, *source{};

    ~Api() { if (lib) dlclose(lib); }
    bool init() {
        lib = dlopen("libwayland-client.so.0", RTLD_NOW | RTLD_LOCAL);
        return detail::loadDlSymbols(lib, {{"wl_display_connect",&connect}, {"wl_display_disconnect",&disconnect},
            {"wl_display_roundtrip",&roundtrip}, {"wl_display_dispatch_pending",&dispatchPending},
            {"wl_display_prepare_read",&prepareRead}, {"wl_display_read_events",&readEvents},
            {"wl_display_cancel_read",&cancelRead}, {"wl_display_flush",&flush}, {"wl_display_get_fd",&fd},
            {"wl_proxy_marshal_flags",&marshal}, {"wl_proxy_add_dispatcher",&listen},
            {"wl_proxy_get_version",&version}, {"wl_proxy_destroy",&drop},
            {"wl_registry_interface",&registry}, {"wl_compositor_interface",&compositor},
            {"wl_surface_interface",&surface}, {"wl_shm_interface",&shm},
            {"wl_shm_pool_interface",&pool}, {"wl_buffer_interface",&buffer},
            {"wl_output_interface",&output}, {"wl_seat_interface",&seat}, {"wl_pointer_interface",&pointer},
            {"wl_keyboard_interface",&keyboard}, {"wl_data_device_manager_interface",&dataManager},
            {"wl_data_device_interface",&device}, {"wl_data_source_interface",&source}});
    }

    template<class... Args>
    Proxy* make(Proxy* p, U op, const Interface* type, Args... args) {
        if (!p) return nullptr;
        return marshal(p, op, type, version(p), 0, nullptr, args...);
    }
    template<class... Args>
    void send(Proxy* p, U op, Args... args) {
        if (p) marshal(p, op, nullptr, version(p), 0, args...);
    }
    void release(Proxy*& p, U op = 0) {
        if (p) marshal(p, op, nullptr, version(p), 1);
        p = nullptr;
    }
    void forget(Proxy*& p) {
        if (p) drop(p);
        p = nullptr;
    }
};

int shmFile() {
#if defined(__OpenBSD__)
    char path[] = "/tmp/nuski-shm-XXXXXXXX";
    int fd = mkstemp(path);
    if (fd >= 0) {
        unlink(path);
        fcntl(fd, F_SETFD, FD_CLOEXEC);
    }
    return fd;
#else
    return memfd_create("nuski", MFD_CLOEXEC);
#endif
}

struct Buffer {
    Proxy* proxy{};
    void* bytes = MAP_FAILED;
    U width{}, height{};
    bool busy{};
    bool fullDamage = true;
    std::vector<detail::PixelRect> pendingDamage;

    void reset(Api& api) {
        api.release(proxy);
        if (bytes != MAP_FAILED) munmap(bytes, std::size_t(width) * height * 4);
        *this = {};
    }
    bool allocate(Api& api, Proxy* shm, U w, U h) {
        if (proxy && width == w && height == h) return true;
        reset(api);
        width = w;
        height = h;
        int size = int(w * h * 4);
        int fd = shmFile();
        if (fd < 0) return false;
        if (ftruncate(fd, size) == 0)
            bytes = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        auto pool = bytes == MAP_FAILED ? nullptr : api.make(shm, 0, api.pool, fd, size);
        ::close(fd);
        if (!pool) return false;
        proxy = api.make(pool, 0, api.buffer, 0, int(w), int(h), int(w * 4), 0u);
        api.release(pool, 1);
        return proxy != nullptr;
    }
};

// wl_shm ARGB8888 uses native-endian words and premultiplied components.
static void copyIconPixels(void* bytes, const gfx::Image& image) {
    auto* dst = static_cast<U*>(bytes);
    for (std::size_t i = 0; i < image.pixels.size(); i += 4) {
        const auto* src = image.pixels.data() + i;
        const U alpha = src[3];
        const auto premul = [alpha](U channel) { return (channel * alpha + 127) / 255; };
        *dst++ = (alpha << 24) | (premul(src[0]) << 16) | (premul(src[1]) << 8) | premul(src[2]);
    }
}

static void assignIcon(Api& api, Proxy* manager, Proxy* top, Proxy* shm, std::span<const gfx::Image> images) {
    std::vector<Buffer> storage(images.size());
    Proxy* icon = nullptr;
    for (std::size_t i = 0; i < images.size(); ++i) {
        const auto& image = images[i];
        if (image.width != image.height || !detail::validIcon(image)) continue;
        auto& buffer = storage[i];
        if (!buffer.allocate(api, shm, image.width, image.height)) continue;
        if (!icon) icon = api.make(manager, 1, &iconType);
        if (!icon) break;
        copyIconPixels(buffer.bytes, image);
        api.send(icon, 2, buffer.proxy, 1);
    }
    // A null icon restores the compositor default. The icon becomes immutable
    // on assignment and must be destroyed before any of its wl_buffers.
    api.send(manager, 2, top, icon);
    api.release(icon);
    for (auto& buffer : storage) buffer.reset(api);
}

bool isFullRect(detail::PixelRect r, U w, U h) {
    return r.x == 0 && r.y == 0 && r.width == w && r.height == h;
}

std::pair<std::vector<detail::PixelRect>, bool>
clampDamageList(std::span<const gfx::RectF> damage, U w, U h) {
    std::vector<detail::PixelRect> rects;
    if (damage.empty() || damage.size() > 16) return {rects, true};
    rects.reserve(damage.size());
    for (const auto& rect : damage) {
        const auto r = detail::clampDamage(rect, w, h);
        if (r.empty()) continue;
        if (isFullRect(r, w, h)) return {{}, true};
        rects.push_back(r);
    }
    return {rects, rects.empty()};
}

void recordBufferDamage(Buffer& buf, std::span<const detail::PixelRect> rects, bool full) {
    if (buf.fullDamage || full || rects.empty() || buf.pendingDamage.size() + rects.size() > 16) {
        buf.fullDamage = true;
        buf.pendingDamage.clear();
        return;
    }
    buf.pendingDamage.insert(buf.pendingDamage.end(), rects.begin(), rects.end());
}

bool isModifierCode(U code) {
    constexpr U mods[]{29, 42, 54, 56, 58, 69, 70, 97, 100, 125, 126};
    for (U m : mods) {
        if (code == m) return true;
    }
    return false;
}

// A clipboard recipient can close its pipe at any point. Block SIGPIPE only on
// this thread and consume just the signal generated by our failed write.
ssize_t pipeWrite(int fd, std::string_view bytes) {
    sigset_t set, old, pending;
    sigemptyset(&set);
    sigaddset(&set, SIGPIPE);
    pthread_sigmask(SIG_BLOCK, &set, &old);
    sigpending(&pending);
    bool alreadyPending = sigismember(&pending, SIGPIPE);
    auto n = ::write(fd, bytes.data(), bytes.size());
    int error = errno;
    if (n < 0 && error == EPIPE && !alreadyPending) {
        sigpending(&pending);
        int signalNumber;
        if (sigismember(&pending, SIGPIPE)) sigwait(&set, &signalNumber);
    }
    pthread_sigmask(SIG_SETMASK, &old, nullptr);
    errno = error;
    return n;
}

enum class ClipReadStep { More, Done, Abort };

int pollUntil(int fd, std::chrono::steady_clock::time_point end, short events = POLLIN) {
    const auto now = std::chrono::steady_clock::now();
    if (now >= end) return 0;
    const auto remainMs =
        std::chrono::duration_cast<std::chrono::milliseconds>(end - now).count();
    const int waitMs = int(std::min<long long>(250, std::max<long long>(1, remainMs)));
    pollfd p{fd, events, 0};
    return ::poll(&p, 1, waitMs);
}

ClipReadStep readSelectionChunk(int fd, std::string& result) {
    char bytes[8192];
    const ssize_t n = ::read(fd, bytes, sizeof bytes);
    if (n == 0) return ClipReadStep::Done;
    if (n < 0) {
        return (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)
            ? ClipReadStep::More : ClipReadStep::Abort;
    }
    std::span chunk(bytes, std::size_t(n));
    detail::ClipboardWipe wipe{chunk};
    if (chunk.size() > ClipboardMimeData::kMaxBytes - result.size()) return ClipReadStep::Abort;
    result.append(bytes, std::size_t(n));
    return ClipReadStep::More;
}

} // namespace

std::optional<std::string> detail::readSelection(int fd, std::chrono::steady_clock::time_point end) {
    std::string result;
    ClipboardWipe wipe{result};
    while (std::chrono::steady_clock::now() < end) {
        const int ready = pollUntil(fd, end);
        if (ready == 0 || (ready < 0 && errno == EINTR)) continue;
        if (ready < 0) return {};
        const auto step = readSelectionChunk(fd, result);
        if (step == ClipReadStep::Done) return result;
        if (step == ClipReadStep::Abort) return {};
    }
    return {};
}

namespace {
template<class Owner>
using WaylandHandler = void (Owner::*)(Proxy*, Arg*);

template<class Owner, WaylandHandler<Owner>... handlers>
int dispatchWaylandEvent(const void* data, void* target, U op, const Message*, Arg* args) {
    static constexpr WaylandHandler<Owner> table[] = {handlers...};
    if (op >= std::size(table)) return 0;
    const auto handler = table[op];
    if (!handler) return 0;
    auto& self = *static_cast<Owner*>(const_cast<void*>(data));
    (self.*handler)(static_cast<Proxy*>(target), args);
    return 0;
}

struct WaylandTarget : detail::MimeWindow {
    using MimeWindow::MimeWindow;
    MultiClickTracker clicks;
    void restoreCursor() { setCursor(cursor_); }
    gfx::RectF imeRect() const { return ime_; }
    virtual void layerShellRemoved() {}
    virtual void idleInhibitRemoved() {}
};

struct WaylandDisplay : WeakAnchor, std::enable_shared_from_this<WaylandDisplay> {
    EventLoop* loop_;
    std::map<Proxy*, WaylandTarget*> windows;
    WaylandTarget *pointerFocus{}, *keyboardFocus{}, *textFocus{}, *dragFocus{};
    ClipboardMimeData clipboard_;
    OutboundDragRequest drag_;
    detail::DeferredSends deferred_{*loop_};
    bool dropPerformed_{}, localDrop_{};
    Proxy *dragSource_{}, *dragOrigin_{}, *exporter{};
    detail::DragChoice choice_;
    U pointerPress_{};
    std::uint64_t clipboardToken_{};
    U grabSerial{};
    Api api;
    // libwayland checks incoming object arguments against the loaded core
    // interface. Keep this metadata alive as long as the text input proxy.
    const Message textEvents[6] = {
        {"enter","o",&api.surface}, {"leave","o",&api.surface},
        {"preedit_string","?sii",emptyTypes}, {"commit_string","?s",emptyTypes},
        {"delete_surrounding_text","uu",emptyTypes}, {"done","u",emptyTypes}};
    const Interface textType{"zwp_text_input_v3",1,8,textOps,6,textEvents};
    const Message feedbackEvents[3] = {
        {"sync_output","o",&api.output}, {"presented","uuuuuuu",emptyTypes},
        {"discarded","",emptyTypes}};
    const Interface feedbackType{"wp_presentation_feedback",1,0,nullptr,3,feedbackEvents};
    bool monotonicPresentation{};
    Proxy *presentation{}, *primaryMgr{}, *primaryDevice{}, *primarySource{}, *primarySelection{};
    std::map<Proxy*, detail::WaylandOffer> primaryOffers;
    ClipboardMimeData primaryData;
    detail::XkbHelper keys;
    Proxy *display{}, *registry{}, *compositor{}, *shm{}, *wm{}, *iconMgr{};
    Proxy *fractionMgr{}, *views{}, *activationMgr{}, *decorMgr{}, *kdeDecorMgr{}, *layerShell{};
    Proxy *idleInhibitMgr{};
    Proxy *seat{}, *pointer{}, *keyboard{}, *inputMgr{}, *input{}, *cursorMgr{}, *cursor{};
    Proxy *dataMgr{}, *device{}, *source{}, *selection{}, *dragOffer_{};
    std::map<Proxy*, detail::WaylandOffer> offers;
    struct Transfer {
        EventLoop::FdWatchId watch;
        std::string bytes;
        std::size_t offset{};
        Proxy* owner{};
        EventLoop::TimerId timeout{};
    };
    struct DropRead {
        EventLoop::FdWatchId watch{};
        EventLoop::TimerId timeout{};
        WeakRef<WaylandTarget> target;
        Proxy* offer{};
        detail::DragChoice choice;
        DragAction allowed{};
        float x{};
        float y{};
        std::string bytes;
    };
    struct Global {
        U name;
        Proxy** slot;
        const Interface* type;
        U version;
        bool bound{};
    };
    std::vector<Global> globals_;
    std::map<int, Transfer> transfers;
    std::map<int, DropRead> dropReads_;
    EventLoop::FdWatchId watch{}, writable{};
    EventLoop::TimerId repeatTimer_{};
    U serial{}, enterSerial{}, dragSerial_{}, scrollSource_{}, repeatCode_{};
    int repeatRate_{}, repeatDelay_{};
    float x{}, y{}, dragX_{}, dragY_{}, scrollX_{}, scrollY_{};
    std::uint8_t pressedButtons_{};
    bool repeatActive_{}, destroying_{false};
    detail::WaylandTextInput text;
    bool textUpdatePending{};
#if defined(__linux__)
    detail::LinuxThemeWatcher themeWatcher_;
#endif

    template<WaylandHandler<WaylandDisplay>... handlers>
    void listen(Proxy* object) {
        if (object) api.listen(object, dispatchWaylandEvent<WaylandDisplay, handlers...>, this, nullptr);
    }

    void global(Proxy*, Arg* args) {
        struct Binding { const Interface* type; Proxy** slot; U version = 1; };
        const Binding bindings[] = {
            {api.compositor,&compositor,4}, {api.shm,&shm}, {&shell,&wm,6},
            {&fractionalManager,&fractionMgr}, {&viewporter,&views}, {&activation,&activationMgr},
            {&presentationType,&presentation}, {&primaryManagerType,&primaryMgr},
            {&exporterType,&exporter}, {&layerShellType,&layerShell,4},
            {&idleInhibitManagerType,&idleInhibitMgr},
            {&decoManager,&decorMgr}, {&kdeDecorManager,&kdeDecorMgr}, {&iconManagerType,&iconMgr},
            {api.seat,&seat,5}, {&inputManager,&inputMgr},
            {api.dataManager,&dataMgr,3}, {&cursorManager,&cursorMgr}};
        for (auto [type, slot, maxVersion] : bindings) {
            if (std::strcmp(type->name, args[1].s) != 0) continue;
            globals_.push_back({args[0].u, slot, type, std::min(args[2].u, maxVersion)});
            bindGlobal(globals_.back());
            break;
        }
    }

    void bindGlobal(Global& entry) {
        Proxy** slot = entry.slot;
        if (*slot) return;
        *slot = api.marshal(registry, 0, entry.type, entry.version, 0, entry.name,
                            entry.type->name, entry.version, nullptr);
        if (!*slot) return;
        entry.bound = true;
        if (slot == &presentation) {
            monotonicPresentation = false;
            listen<&WaylandDisplay::presentationClock>(presentation);
        }
        // The caller provides a fixed set of rasters, so size hints are advisory.
        if (slot == &iconMgr) listen<nullptr, nullptr>(iconMgr);
        if (slot == &wm) listen<&WaylandDisplay::pong>(wm);
        if (slot == &seat) listen<&WaylandDisplay::capabilities, nullptr>(seat);
        setupInput();
    }

    void releaseDataDevice() {
        while (!dropReads_.empty()) finishDropRead(dropReads_.begin()->first, false);
        dndLeave(nullptr, nullptr);
        releaseDrag();
        releaseClipboard();
        discard(std::exchange(selection, nullptr));
        while (!offers.empty()) discard(offers.begin()->first);
        releaseInput(device, 2, 2);
    }

    void releaseTextInput() {
        textLeave(nullptr, nullptr);
        api.release(input);
        text = {};
    }

    void releasePointer() {
        pressedButtons_ = 0;
        leave(nullptr, nullptr);
        api.release(cursor);
        releaseInput(pointer, 1, 3);
    }

    void releaseKeyboard() {
        unfocus(nullptr, nullptr);
        repeatRate_ = repeatDelay_ = 0;
        releaseInput(keyboard, 0, 3);
    }

    void releaseSeat() {
        releasePointer();
        releaseKeyboard();
        releaseTextInput();
        releaseDataDevice();
        releasePrimaryDevice();
        serial = 0;
        releaseInput(seat, 3, 5);
    }

    void notifyGlobalRemoved(void (WaylandTarget::*fn)()) {
        for (const auto& target : snapshotTargets()) {
            target.invoke([fn](WaylandTarget& w) { (w.*fn)(); });
        }
    }

    bool handleExtensionGlobalRemoved(Proxy** slot) {
        if (slot == &idleInhibitMgr) {
            notifyGlobalRemoved(&WaylandTarget::idleInhibitRemoved);
            api.release(idleInhibitMgr);
            return true;
        }
        if (slot == &layerShell) {
            notifyGlobalRemoved(&WaylandTarget::layerShellRemoved);
            releaseInput(layerShell, 1, 3);
            return true;
        }
        if (slot == &primaryMgr) {
            releasePrimaryDevice();
            api.release(primaryMgr, 2);
            return true;
        }
        if (slot == &presentation) {
            api.release(presentation);
            return true;
        }
        if (slot == &iconMgr) {
            api.release(iconMgr);
            return true;
        }
        return false;
    }

    void handleGlobalRemoved(Proxy** slot) {
        if (handleExtensionGlobalRemoved(slot)) return;
        if (slot == &seat) return releaseSeat();
        if (slot == &cursorMgr) {
            api.release(cursor);
            return api.release(cursorMgr);
        }
        if (slot == &inputMgr) {
            releaseTextInput();
            return api.release(inputMgr);
        }
        if (slot == &dataMgr) releaseDataDevice();
        api.forget(*slot);
    }

    void globalRemove(Proxy*, Arg* args) {
        const auto it = std::ranges::find(globals_, args[0].u, &Global::name);
        if (it == globals_.end()) return;
        const auto removed = *it;
        globals_.erase(it);
        if (!removed.bound) return;
        handleGlobalRemoved(removed.slot);
        // A different seat may have been advertised while this one was in use.
        const auto next = std::ranges::find(globals_, removed.slot, &Global::slot);
        if (next != globals_.end()) bindGlobal(*next);
    }

    void presentationClock(Proxy*, Arg* args) {
        monotonicPresentation = args[0].u == static_cast<U>(CLOCK_MONOTONIC);
    }
    void pong(Proxy* object, Arg* args) { api.send(object, 3, args[0].u); }

    WaylandTarget* find(Proxy* surface) const {
        auto it = windows.find(surface);
        return it == windows.end() ? nullptr : it->second;
    }
    void remove(Proxy* surface) {
        auto* target = find(surface);
        if (!target) return;
        if (target == keyboardFocus) {
            keys.resetCompose();
            stopKeyRepeat();
            keyboardFocus = nullptr;
            grabSerial = 0;
        }
        if (target == pointerFocus) {
            pointerFocus = nullptr;
            enterSerial = 0;
            pointerPress_ = 0;
            grabSerial = 0;
        }
        forgetDrag(target, surface);
        if (target == textFocus) textLeave(nullptr, nullptr);
        windows.erase(surface);
    }

    bool forgetDrag(WaylandTarget* target, Proxy* surface) {
        bool notify = target == dragFocus;
        if (target == pointerFocus) pointerPress_ = 0;
        if (notify) {
            dragFocus = nullptr;
            dndLeave(nullptr, nullptr);
        }
        for (auto it = dropReads_.begin(); it != dropReads_.end();) {
            auto& [fd, read] = *it++;
            bool cancel = !read.target.alive();
            read.target.invoke([&](WaylandTarget& w) {
                cancel = &w == target;
                if (cancel) notify = true;
            });
            if (cancel) {
                read.target = {};
                finishDropRead(fd, false);
            }
        }
        if (dragOrigin_ == surface) releaseDrag();
        return notify;
    }

    void capabilities(Proxy*, Arg* args) {
        const bool hasPointer = args[0].u & 1;
        const bool hasKeyboard = args[0].u & 2;
        if (pointer && !hasPointer) releasePointer();
        if (keyboard && !hasKeyboard) releaseKeyboard();
        if (hasPointer && !pointer) {
            pointer = api.make(seat, 0, api.pointer);
            listen<&WaylandDisplay::enter, &WaylandDisplay::leave, &WaylandDisplay::motion,
                   &WaylandDisplay::button, &WaylandDisplay::axis, &WaylandDisplay::pointerFrame,
                   &WaylandDisplay::axisSource, nullptr, nullptr>(pointer);
            setupCursor();
        }
        if (hasKeyboard && !keyboard) {
            keyboard = api.make(seat, 1, api.keyboard);
            listen<&WaylandDisplay::keymap, &WaylandDisplay::focus, &WaylandDisplay::unfocus,
                   &WaylandDisplay::key, &WaylandDisplay::modifiers, &WaylandDisplay::repeatInfo>(keyboard);
        }
    }
    void releaseInput(Proxy*& p, U op, U since) {
        if (p && api.version(p) >= since) api.release(p, op);
        else api.forget(p);
    }
    void position(Arg* coords) {
        x = coords[0].i / 256.f;
        y = coords[1].i / 256.f;
        if (pointerFocus) pointerFocus->injectEvent(PointerMoveEvent{x, y, keys.mods});
    }
    void enter(Proxy*, Arg* args) {
        enterSerial = args[0].u;
        pointerFocus = find(args[1].object);
        if (pointerFocus) pointerFocus->restoreCursor();
        position(args + 2);
    }
    void leave(Proxy*, Arg*) {
        enterSerial = 0;
        pointerPress_ = 0;
        grabSerial = 0;
        auto* prev = std::exchange(pointerFocus, nullptr);
        if (prev) {
            prev->clicks.reset();
            if (pressedButtons_ == 0) {
                prev->injectEvent(PointerMoveEvent{-1e9f, -1e9f, keys.mods});
            }
            prev->injectPlatformEvent(PointerLeaveEvent{});
        }
        scrollX_ = scrollY_ = 0;
        scrollSource_ = 0;
    }
    void motion(Proxy*, Arg* args) { position(args + 1); }
    void button(Proxy*, Arg* args) {
        serial = args[0].u;
        constexpr MouseButton buttons[]{
            MouseButton::Left, MouseButton::Right, MouseButton::Middle,
            MouseButton::X1, MouseButton::X2};
        U index = args[2].u - 0x110;
        if (index >= std::size(buttons)) return;
        const bool down = args[3].u != 0;
        pointerPress_ = down ? serial : 0;
        const auto bit = static_cast<std::uint8_t>(1u << index);
        if (down) {
            pressedButtons_ |= bit;
            grabSerial = serial;
        } else {
            pressedButtons_ &= static_cast<std::uint8_t>(~bit);
            grabSerial = 0;
        }
        if (!pointerFocus) return;
        const std::uint8_t count =
            down ? pointerFocus->clicks.recordPress(buttons[index], x, y, loop_->now().count()) : std::uint8_t{1};
        pointerFocus->injectEvent(PointerButtonEvent{x, y, buttons[index], down, keys.mods, count});
    }
    void axis(Proxy*, Arg* args) {
        const float delta = args[2].i / 256.f;
        if (!pointerFocus) return;
        if (api.version(pointer) < 5) {
            const float scaled = delta * 3.f;
            pointerFocus->injectEvent(ScrollEvent{x, y, args[1].u ? scaled : 0,
                                                  args[1].u ? 0 : scaled, keys.mods});
            return;
        }
        if (args[1].u) scrollX_ += delta;
        else scrollY_ += delta;
    }
    void axisSource(Proxy*, Arg* args) { scrollSource_ = args[0].u; }
    void pointerFrame(Proxy*, Arg*) {
        if (scrollX_ == 0.f && scrollY_ == 0.f) return;
        const float mult = scrollSource_ == 0 ? 3.f : 1.f;
        if (pointerFocus) pointerFocus->injectEvent(ScrollEvent{x, y, scrollX_ * mult, scrollY_ * mult, keys.mods});
        scrollX_ = scrollY_ = 0.f;
        scrollSource_ = 0;
    }
    void keymap(Proxy*, Arg* args) {
        keys.keymap(args[1].fd, args[0].u == 1 ? args[2].u : 0);
        ::close(args[1].fd);
    }
    void focus(Proxy*, Arg* args) {
        serial = args[0].u;
        stopKeyRepeat();
        keyboardFocus = find(args[1].object);
        if (keyboardFocus) keyboardFocus->injectEvent(FocusEvent{true});
    }
    bool keyboardIdle() const { return !keyboardFocus || keyboardFocus->isClosed(); }
    void stopKeyRepeat() {
        if (repeatTimer_) loop_->cancelTimer(std::exchange(repeatTimer_, 0));
        repeatActive_ = false;
        repeatCode_ = 0;
    }
    void emitKeyRepeat() {
        if (keyboardIdle() || repeatRate_ <= 0 || !repeatActive_) return stopKeyRepeat();
        auto event = keys.key(repeatCode_, true);
        event.repeat = true;
        keyboardFocus->injectEvent(event);
    }
    void startKeyRepeat(U code) {
        stopKeyRepeat();
        if (keyboardIdle() || repeatRate_ <= 0 || isModifierCode(code)) return;
        repeatActive_ = true;
        repeatCode_ = code;
        const int delay = std::max(0, repeatDelay_);
        const int interval = std::max(1, 1000 / repeatRate_);
        repeatTimer_ = loop_->addTimer(delay, false, [this, interval] {
            repeatTimer_ = 0;
            emitKeyRepeat();
            if (!keyboardIdle() && repeatRate_ > 0 && repeatActive_)
                repeatTimer_ = loop_->addTimer(interval, true, [this] { emitKeyRepeat(); });
        });
    }
    void repeatInfo(Proxy*, Arg* args) {
        repeatRate_ = args[0].i;
        repeatDelay_ = args[1].i;
        if (repeatRate_ <= 0) stopKeyRepeat();
    }
    void unfocus(Proxy*, Arg*) {
        stopKeyRepeat();
        keys.resetCompose();
        keys.mods = 0;
        grabSerial = 0;
        auto* prev = std::exchange(keyboardFocus, nullptr);
        if (prev) {
            prev->clicks.reset();
            prev->injectEvent(FocusEvent{false});
        }
    }
    void key(Proxy*, Arg* args) {
        serial = args[0].u;
        const U code = args[2].u;
        const bool down = args[3].u != 0;
        if (down) grabSerial = serial;
        else grabSerial = 0;
        if (keyboardIdle()) return;
        keyboardFocus->injectEvent(keys.key(code, down));
        if (down) startKeyRepeat(code);
        else if (repeatActive_ && code == repeatCode_) stopKeyRepeat();
    }
    void modifiers(Proxy*, Arg* args) {
        keys.modifiers(args[1].u, args[2].u, args[3].u, args[4].u);
    }
    void updateTextInput() {
        if (!textFocus || !input) return;
        text.update(*textFocus, textFocus->imeRect(), [this](U op, auto... values) {
            api.send(input, op, values...);
        });
        flush();
    }
    void scheduleTextInput() {
        if (textUpdatePending || !textFocus) return;
        textUpdatePending = loop_->post(WeakRef<WaylandDisplay>(*this), [](WaylandDisplay& self) {
            self.textUpdatePending = false;
            self.updateTextInput();
        });
    }
    void textEnter(Proxy*, Arg* args) {
        if (textFocus) textLeave(nullptr, nullptr);
        textFocus = find(args[0].object);
        updateTextInput();
    }
    void textLeave(Proxy*, Arg*) {
        text.leave(std::exchange(textFocus, nullptr));
    }
    void textPreedit(Proxy*, Arg* args) {
        if (textFocus) text.preedit(args[0].s, args[1].i, args[2].i);
    }
    void textCommit(Proxy*, Arg* args) {
        if (textFocus) text.commitString(args[0].s);
    }
    void textDelete(Proxy*, Arg* args) {
        if (textFocus) text.deleteSurrounding(args[0].u, args[1].u);
    }
    void textDone(Proxy*, Arg* args) {
        if (!textFocus) return;
        text.done(*textFocus, args[0].u);
        scheduleTextInput();
    }

    void offer(Proxy*, Arg* args) {
        if (!args[0].object || !offers.try_emplace(args[0].object).second) return;
        listen<&WaylandDisplay::format, &WaylandDisplay::sourceActions,
               &WaylandDisplay::offerAction>(args[0].object);
    }
    void format(Proxy* object, Arg* args) {
        if (!args[0].s || !detail::validMime(args[0].s)) return;
        auto& table = primaryOffers.contains(object) ? primaryOffers : offers;
        auto it = table.find(object);
        if (it == table.end()) return;
        auto& types = it->second.types;
        if (types.size() < ClipboardMimeData::kMaxFormats &&
            std::ranges::find(types, args[0].s) == types.end()) types.emplace_back(args[0].s);
    }
    void sourceActions(Proxy* object, Arg* args) {
        if (detail::updateWaylandActions(offers, object, dragOffer_, DragAction(args[0].u)))
            negotiate<DragMoveEvent>();
    }
    void offerAction(Proxy* object, Arg* args) {
        if (auto it = offers.find(object); it != offers.end())
            it->second.selected = detail::waylandActions(DragAction(args[0].u));
    }
    void discard(Proxy* object) {
        if (object && offers.erase(object)) api.release(object, 2);
    }
    bool localTarget() const {
        return drag_.localPointerEvents && dragFocus && dragFocus == find(dragOrigin_);
    }
    void acceptOffer(const char* mime, U action) {
        api.send(dragOffer_, 0, dragSerial_, mime);
        if (api.version(dragOffer_) >= 3) api.send(dragOffer_, 4, action, action);
        flush();
    }
    void negotiateLocal(const detail::WaylandOffer& info) {
        // During a Wayland grab only the data device gets motion and release.
        // Accept the offer for routing, but never request our own public bytes.
        dragFocus->injectEvent(PointerMoveEvent{dragX_, dragY_, keys.mods});
        if (info.types.empty()) return;
        const U action = U(detail::firstAction(info.allowed & drag_.allowedActions));
        acceptOffer(info.types.front().c_str(), action);
    }
    template<class Event>
    void negotiate() {
        auto* offerProxy = dragOffer_;
        const auto it = offers.find(offerProxy);
        if (it == offers.end() || !dragFocus) return;
        const auto& info = it->second;
        if (localTarget()) return negotiateLocal(info);
        const auto serialAtDispatch = dragSerial_;
        const auto allowed = info.allowed;
        auto choice = detail::negotiateDrag<Event>(*dragFocus, dragX_, dragY_, info.types,
                                                    info.allowed, choice_);
        if (dragOffer_ != offerProxy || !dragFocus || dragSerial_ != serialAtDispatch) return;
        const auto current = offers.find(offerProxy);
        if (current == offers.end() || current->second.allowed != allowed) return;
        choice_ = std::move(choice);
        const U action = U(choice_.action);
        acceptOffer(action ? choice_.mime.c_str() : nullptr, action);
    }
    void dndEnter(Proxy*, Arg* args) {
        dndLeave(nullptr, nullptr);
        const auto it = offers.find(args[4].object);
        if (it == offers.end()) return;
        dragFocus = find(args[1].object);
        if (!dragFocus || !dragFocus->isVisible()) {
            dragFocus = nullptr;
            return discard(args[4].object);
        }
        dragSerial_ = args[0].u;
        dragX_ = args[2].i / 256.f;
        dragY_ = args[3].i / 256.f;
        dragOffer_ = args[4].object;
        const auto& info = it->second;
        choice_ = detail::initialChoice(info.types, info.allowed);
        negotiate<DragEnterEvent>();
    }
    void dndLeave(Proxy*, Arg*) {
        if (localTarget() && !localDrop_) dragFocus->injectPlatformEvent(PointerLeaveEvent{});
        discard(std::exchange(dragOffer_, nullptr));
        dragSerial_ = 0;
        choice_ = {};
        if (auto* target = std::exchange(dragFocus, nullptr))
            target->injectPlatformEvent(DragLeaveEvent{});
    }
    void dndMotion(Proxy*, Arg* args) {
        dragX_ = args[1].i / 256.f;
        dragY_ = args[2].i / 256.f;
        negotiate<DragMoveEvent>();
    }
    static constexpr std::size_t kDropReadBudgetBytes = 64u * 1024u;
    static constexpr int kDropInactivityTimeoutMs = 5000;
    enum class DropStep { More, Yield, Complete, Abort };

    static bool appendDropChunk(DropRead& dr, const char* buf, std::size_t n) {
        if (n > ClipboardMimeData::kMaxBytes - dr.bytes.size()) return false;
        dr.bytes.append(buf, n);
        return true;
    }
    void releaseDropOffer(Proxy* offerProxy, bool ok) {
        if (!offerProxy) return;
        if (ok && api.version(offerProxy) >= 3) api.send(offerProxy, 3);
        discard(offerProxy);
        flush();
    }
    void resetDropTimeout(int fd, DropRead& dr) {
        if (dr.timeout) loop_->cancelTimer(std::exchange(dr.timeout, 0));
        auto selfRef = WeakRef<WaylandDisplay>(*this, *this);
        dr.timeout = loop_->addTimer(kDropInactivityTimeoutMs, false, [selfRef, fd] {
            selfRef.invoke([fd](WaylandDisplay& self) {
                auto pin = self.weak_from_this().lock();
                if (!pin) return;
                auto it = self.dropReads_.find(fd);
                if (it != self.dropReads_.end()) it->second.timeout = 0;
                self.finishDropRead(fd, false);
            });
        });
    }
    void finishDropRead(int fd, bool ok) {
        auto node = dropReads_.extract(fd);
        if (node.empty()) return;
        auto& dr = node.mapped();
        detail::ClipboardWipe wipe{dr.bytes};
        if (dr.timeout) loop_->cancelTimer(dr.timeout);
        if (dr.watch) loop_->removeFdWatch(dr.watch);
        ::close(fd);
        bool accepted = false;
        dr.target.invoke([&](WaylandTarget& target) {
            if (ok) accepted = detail::deliverDrop(target, dr.x, dr.y, dr.allowed, dr.choice, dr.bytes);
            else target.injectPlatformEvent(DragLeaveEvent{});
        });
        if (offers.contains(dr.offer)) releaseDropOffer(dr.offer, accepted);
    }
    static DropStep readDropOnce(DropRead& dr, int fd, std::size_t& budget, bool& progress) {
        char buf[4096];
        const ssize_t n = ::read(fd, buf, std::min(sizeof buf, budget));
        if (n > 0) {
            std::span chunk(buf, std::size_t(n));
            detail::ClipboardWipe wipe{chunk};
            progress = true;
            budget -= std::size_t(n);
            return appendDropChunk(dr, buf, std::size_t(n)) ? DropStep::More : DropStep::Abort;
        }
        if (n == 0) return DropStep::Complete;
        if (errno == EINTR) return DropStep::More;
        return (errno == EAGAIN || errno == EWOULDBLOCK) ? DropStep::Yield : DropStep::Abort;
    }
    void readDrop(int fd) {
        auto it = dropReads_.find(fd);
        if (it == dropReads_.end()) return;
        std::size_t budget = kDropReadBudgetBytes;
        bool progress = false;
        while (budget > 0) {
            const DropStep step = readDropOnce(it->second, fd, budget, progress);
            if (step == DropStep::More) continue;
            if (step == DropStep::Yield) break;
            return finishDropRead(fd, step == DropStep::Complete);
        }
        if (progress) resetDropTimeout(fd, it->second);
    }
    void dndDrop(Proxy*, Arg*) {
        if (localTarget()) {
            localDrop_ = true;
            dragFocus->injectEvent(PointerButtonEvent{dragX_, dragY_, MouseButton::Left, false, keys.mods});
            return;
        }
        receiveDrop();
    }
    void receiveDrop() {
        if (!dragFocus || choice_.action == DragAction::None || dropReads_.size() >= 8)
            return dndLeave(nullptr, nullptr);
        const auto it = offers.find(dragOffer_);
        if (it == offers.end()) return dndLeave(nullptr, nullptr);
        const auto& info = it->second;
        if (info.selected && *info.selected != choice_.action) return dndLeave(nullptr, nullptr);
        int fds[2]{-1, -1};
        if (!detail::createNonBlockingReadPipe(fds)) return dndLeave(nullptr, nullptr);
        auto* offerProxy = std::exchange(dragOffer_, nullptr);
        auto* target = std::exchange(dragFocus, nullptr);
        api.send(offerProxy, 1, choice_.mime.c_str(), fds[1]);
        ::close(fds[1]);
        flush();
        const int readFd = fds[0];
        auto watchId = loop_->addFdWatch(readFd, true, [this, readFd] {
            if (auto pin = weak_from_this().lock()) readDrop(readFd);
        });
        auto& dr = dropReads_[readFd];
        dr = DropRead{watchId, 0, WeakRef<WaylandTarget>(*target), offerProxy, std::move(choice_),
                      info.allowed, dragX_, dragY_, {}};
        if (!watchId) return finishDropRead(readFd, false);
        resetDropTimeout(readFd, dr);
    }
    void cancelTransfers(Proxy* owner) {
        // Removing a timer can run host code that changes the other transfers.
        for (;;) {
            const auto it = std::ranges::find_if(transfers, [owner](const auto& item) {
                return item.second.owner == owner;
            });
            if (it == transfers.end()) return;
            finishTransfer(it->first);
        }
    }
    void releaseDrag(DragOutcome outcome = DragOutcome::Cancelled) {
        if (!dragOrigin_) return;
        if (localTarget()) {
            dragFocus = nullptr;
            dndLeave(nullptr, nullptr);
        }
        // Mark the origin inactive before timer hooks can re-enter cancelDrag.
        // Keep the proxy reserved until all of its pending sends are retired.
        dragOrigin_ = nullptr;
        auto callback = std::move(drag_.onFinished);
        deferred_.cancel();
        if (outcome == DragOutcome::Finished) {
            // A receiver may finish before draining the pipe.
            for (auto& [fd, transfer] : transfers)
                if (transfer.owner == dragSource_) transfer.owner = nullptr;
        } else {
            cancelTransfers(dragSource_);
        }
        detail::wipeData(drag_.immediate);
        drag_ = {};
        api.release(dragSource_, 1);
        dropPerformed_ = localDrop_ = false;
        flush();
        detail::notifyDrag(std::move(callback), outcome);
    }
    void dropPerformed(Proxy* object, Arg*) {
        if (object != dragSource_ || localTarget() || localDrop_ || std::exchange(dropPerformed_, true))
            return;
        detail::notifyDrag(drag_.onFinished, DragOutcome::DropPerformed);
    }
    void dragFinished(Proxy* object, Arg*) {
        if (object == dragSource_) releaseDrag(DragOutcome::Finished);
    }
    void retirePrimary(Proxy* previous) {
        if (!previous) return;
        // Timer cancellation may re-enter setPrimary. Retire only the old source.
        cancelTransfers(previous);
        api.release(previous, 1);
    }
    void releasePrimary() {
        detail::wipeData(primaryData);
        retirePrimary(std::exchange(primarySource, nullptr));
    }
    void discardPrimary(Proxy* offerProxy) {
        if (offerProxy && primaryOffers.erase(offerProxy)) api.release(offerProxy, 1);
    }
    void releasePrimaryDevice() {
        primarySelection = nullptr;
        while (!primaryOffers.empty()) discardPrimary(primaryOffers.begin()->first);
        api.release(primaryDevice, 1);
        releasePrimary();
    }
    void primaryOffer(Proxy*, Arg* args) {
        auto* proxy = args[0].object;
        if (!proxy || !primaryOffers.try_emplace(proxy).second) return;
        listen<&WaylandDisplay::format>(proxy);
    }
    void primarySelected(Proxy*, Arg* args) {
        if (primarySelection != args[0].object)
            discardPrimary(std::exchange(primarySelection, args[0].object));
    }
    void setPrimary(std::string_view textValue) {
        if (!primaryDevice || !serial || keyboardIdle()) return;
        auto data = detail::singleMime(detail::plainMime, textValue);
        if (!data.valid()) return;
        auto* proxy = api.make(primaryMgr, 0, &primarySourceType);
        if (!proxy) return;
        listen<&WaylandDisplay::sendSelection, &WaylandDisplay::cancelled>(proxy);
        api.send(proxy, 0, detail::utf8Mime.data());
        api.send(proxy, 0, detail::plainMime.data());
        auto* previous = std::exchange(primarySource, proxy);
        detail::wipeData(primaryData);
        primaryData = std::move(data);
        api.send(primaryDevice, 0, primarySource, serial);
        retirePrimary(previous);
        if (!flush()) releasePrimary();
    }
    static bool isFallbackTextMime(std::string_view type) noexcept {
        return type.starts_with("text/") && type != detail::utf8Mime && type != detail::plainMime;
    }
    std::string primaryText() const {
        if (primarySource) return std::string(detail::byteView(primaryData.entries.front()));
        auto it = primaryOffers.find(primarySelection);
        if (it == primaryOffers.end()) return {};
        const auto& offered = it->second.types;
        constexpr std::string_view preferred[] = {
            detail::utf8Mime, detail::plainMime, "UTF8_STRING", "TEXT", "STRING"};
        for (auto type : preferred) {
            if (std::ranges::find(offered, type) == offered.end()) continue;
            if (auto bytes = receiveSelection(primarySelection, 0, type.data()))
                return std::move(*bytes);
        }
        for (const auto& type : offered) {
            if (!isFallbackTextMime(type)) continue;
            if (auto bytes = receiveSelection(primarySelection, 0, type.c_str()))
                return std::move(*bytes);
        }
        return {};
    }
    void releaseClipboard() {
        if (source) cancelTransfers(source);
        detail::wipeData(clipboard_);
        api.release(source, 1);
    }
    void selected(Proxy*, Arg* args) {
        discard(selection);
        selection = args[0].object;
    }
    void cancelled(Proxy* object, Arg*) {
        if (primarySource == object) releasePrimary();
        if (source == object) releaseClipboard();
        if (dragSource_ == object) releaseDrag();
    }
    void finishTransfer(int fd) {
        auto entry = transfers.extract(fd);
        if (entry.empty()) return;
        auto& transfer = entry.mapped();
        loop_->removeFdWatch(transfer.watch);
        detail::wipeString(transfer.bytes);
        ::close(fd);
        if (transfer.timeout) loop_->cancelTimer(transfer.timeout);
    }
    void writeTransfer(int fd) {
        if (!transfers.contains(fd)) return;
        auto& t = transfers.at(fd);
        auto n = pipeWrite(fd, std::string_view(t.bytes).substr(t.offset));
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) return;
        if (n > 0) t.offset += n;
        if (n <= 0 || t.offset == t.bytes.size()) finishTransfer(fd);
    }
    struct SendFd {
        explicit SendFd(int value) : fd(value) {}
        SendFd(const SendFd&) = delete;
        SendFd& operator=(const SendFd&) = delete;
        ~SendFd() { if (fd >= 0) ::close(fd); }
        int fd;
    };

    const ClipboardMimeData* sourceData(Proxy* object) const {
        if (object == primarySource) return &primaryData;
        if (object == source) return &clipboard_;
        if (object == dragSource_ && dragOrigin_) return &drag_.immediate;
        return nullptr;
    }
    void sendSelection(Proxy* object, Arg* args) {
        const int fd = args[1].fd;
        if (fd < 0) return;
        auto pending = std::make_shared<SendFd>(fd);
        const auto* data = sourceData(object);
        if (!data) return;
        if (!args[0].s || transfers.size() + deferred_.size() >= 8) return;
        if (auto* entry = detail::findMime(*data, args[0].s))
            return startTransfer(object, *pending, detail::byteView(*entry));
        if (object == dragSource_) sendDeferred(object, args[0].s, std::move(pending));
    }
    void sendDeferred(Proxy* object, const char* mime, std::shared_ptr<SendFd> pending) {
        const auto& types = drag_.deferredFormats;
        if (std::ranges::find(types, mime) == types.end()) return;
        deferred_.request(drag_.provideDeferred, mime,
            [weak = weak_from_this(), object, pending = std::move(pending)](OutboundDragRequest::Result bytes) {
                auto display = weak.lock();
                if (!bytes || bytes->empty() || !display || object != display->dragSource_) return;
                detail::ClipboardWipe wipe{*bytes};
                display->startTransfer(object, *pending,
                    {reinterpret_cast<const char*>(bytes->data()), bytes->size()});
            });
    }
    void startTransfer(Proxy* object, SendFd& pending, std::string_view bytes) {
        if (bytes.empty()) return;
        const int fd = pending.fd;
        const int flags = fcntl(fd, F_GETFL, 0);
        if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) return;
        std::string payload(bytes);
        const auto weak = weak_from_this();
        const auto id = loop_->addFdWatch(fd, false, [weak, fd] {
            if (auto display = weak.lock()) display->writeTransfer(fd);
        });
        if (!id) return;
        struct WatchGuard {
            EventLoop* loop;
            EventLoop::FdWatchId watch;
            ~WatchGuard() { if (loop && watch) loop->removeFdWatch(watch); }
        } guard{loop_, id};
        transfers.emplace(fd, Transfer{id, std::move(payload), 0, object, 0});
        guard.loop = nullptr;
        pending.fd = -1;
        armTransfer(fd, id);
    }
    void armTransfer(int fd, EventLoop::FdWatchId id) {
        // The timer hook can synchronously cancel this transfer and reuse its fd.
        const auto timer = loop_->addTimer(10000, false, [weak = weak_from_this(), fd, id] {
            if (auto display = weak.lock()) display->expireTransfer(fd, id);
        });
        const auto it = transfers.find(fd);
        if (it == transfers.end() || it->second.watch != id) {
            if (timer) loop_->cancelTimer(timer);
            return;
        }
        if (!timer) return finishTransfer(fd);
        it->second.timeout = timer;
        writeTransfer(fd);
    }
    void expireTransfer(int fd, EventLoop::FdWatchId watchId) {
        const auto it = transfers.find(fd);
        if (it != transfers.end() && it->second.watch == watchId) finishTransfer(fd);
    }

    std::vector<WeakRef<WaylandTarget>> snapshotTargets() const {
        std::vector<WeakRef<WaylandTarget>> list;
        list.reserve(windows.size());
        for (const auto& entry : windows) {
            if (entry.second) list.emplace_back(*entry.second);
        }
        return list;
    }
    void armWritableWatch() {
        if (destroying_ || writable || !loop_ || !display) return;
        writable = loop_->addFdWatch(api.fd(display), false, [this] {
            auto pin = weak_from_this().lock();
            if (pin) flush();
        });
    }
    void removeDisplayWatches() {
        if (!loop_) return;
        if (watch) loop_->removeFdWatch(std::exchange(watch, 0));
        if (writable) loop_->removeFdWatch(std::exchange(writable, 0));
    }
    bool flush() {
        if (!display) return false;
        int result = api.flush(display);
        if (result < 0 && errno == EAGAIN) {
            armWritableWatch();
            return true;
        }
        if (writable) loop_->removeFdWatch(std::exchange(writable, 0));
        return result >= 0;
    }
    bool pumpReadIfReady() {
        pollfd p{api.fd(display), POLLIN, 0};
        const int ready = ::poll(&p, 1, 0);
        if (ready > 0 && (p.revents & (POLLIN | POLLHUP | POLLERR))) {
            return api.readEvents(display) >= 0;
        }
        api.cancelRead(display);
        return ready >= 0 || errno == EINTR;
    }
    bool pumpEvents() {
        while (api.prepareRead(display) != 0) {
            if (api.dispatchPending(display) < 0) return false;
        }
        if (!flush()) {
            api.cancelRead(display);
            return false;
        }
        if (!pumpReadIfReady()) return false;
        return api.dispatchPending(display) >= 0 && flush();
    }
    void dispatch() {
        auto pin = weak_from_this().lock();
        if (!pin || !display) return;
        if (pumpEvents()) return;
        removeDisplayWatches();
        for (const auto& target : snapshotTargets()) {
            target.invoke([](WaylandTarget& w) { w.finishClose(); });
        }
    }
    void setupCursor() {
        if (!pointer || !cursorMgr || cursor) return;
        cursor = api.make(cursorMgr, 1, &cursorType, pointer);
        if (cursor && pointerFocus) pointerFocus->restoreCursor();
    }

    // A seat and its independent managers can arrive in either order, and
    // any one can disappear and be replaced after the initial round trip.
    void setupInput() {
        if (!seat) return;
        if (primaryMgr && !primaryDevice) {
            primaryDevice = api.make(primaryMgr, 1, &primaryDeviceType, seat);
            listen<&WaylandDisplay::primaryOffer, &WaylandDisplay::primarySelected>(primaryDevice);
        }
        if (inputMgr && !input) {
            input = api.make(inputMgr, 1, &textType, seat);
            listen<&WaylandDisplay::textEnter, &WaylandDisplay::textLeave, &WaylandDisplay::textPreedit,
                   &WaylandDisplay::textCommit, &WaylandDisplay::textDelete, &WaylandDisplay::textDone>(input);
        }
        if (dataMgr && !device) {
            device = api.make(dataMgr, 1, api.device, seat);
            listen<&WaylandDisplay::offer, &WaylandDisplay::dndEnter, &WaylandDisplay::dndLeave,
                   &WaylandDisplay::dndMotion, &WaylandDisplay::dndDrop, &WaylandDisplay::selected>(device);
        }
        setupCursor();
    }
    bool connect() {
        if (!api.init()) return false;
        display = api.connect(nullptr);
        if (!display) return false;
        registry = api.marshal(display, 1, api.registry, 1, 0, nullptr);
        listen<&WaylandDisplay::global, &WaylandDisplay::globalRemove>(registry);
        return registry && api.roundtrip(display) >= 0 && compositor && shm;
    }

    bool flushSelectionRequest() const {
        const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(250);
        while (std::chrono::steady_clock::now() < end) {
            if (api.flush(display) >= 0) return true;
            if (errno == EINTR) continue;
            if (errno != EAGAIN) return false;
            pollfd p{api.fd(display), POLLOUT, 0};
            const int ready = ::poll(&p, 1, 50);
            if (ready < 0 && errno != EINTR) return false;
        }
        return false;
    }
    bool canSetClipboard() const noexcept {
        return device && dataMgr && serial && !keyboardIdle();
    }
    Proxy* makeSource(const ClipboardMimeData& data) {
        auto* next = api.make(dataMgr, 0, api.source);
        if (!next) return nullptr;
        listen<nullptr, &WaylandDisplay::sendSelection, &WaylandDisplay::cancelled,
               &WaylandDisplay::dropPerformed, &WaylandDisplay::dragFinished, nullptr>(next);
        for (const auto& entry : data.entries) {
            api.send(next, 0, entry.mimeType.c_str());
            if (entry.mimeType == detail::plainMime) api.send(next, 0, detail::utf8Mime.data());
            if (entry.mimeType == detail::utf8Mime) api.send(next, 0, detail::plainMime.data());
        }
        return next;
    }
    bool canStartDrag(const WaylandTarget& origin) const {
        return device && dataMgr && !dragSource_ && pointerFocus == &origin && pointerPress_ &&
               api.version(dataMgr) >= 3;
    }
    bool startDrag(WaylandTarget& origin, Proxy* surface, OutboundDragRequest request) {
        if (!canStartDrag(origin) || !detail::validOutbound(request)) return false;
        const auto allowed = detail::waylandActions(request.allowedActions);
        if (allowed == DragAction::None) return false;
        dragSource_ = makeSource(request.immediate);
        if (!dragSource_) return false;
        for (const auto& type : request.deferredFormats) api.send(dragSource_, 0, type.c_str());
        drag_ = std::move(request);
        dragOrigin_ = surface;
        api.send(dragSource_, 2, U(allowed));
        api.send(device, 0, dragSource_, surface, static_cast<Proxy*>(nullptr),
                 std::exchange(pointerPress_, 0));
        // The data device takes the grab, so wl_pointer may never send a release.
        pressedButtons_ = 0;
        grabSerial = 0;
        if (flush()) return true;
        drag_.onFinished = {};
        releaseDrag();
        return false;
    }
    bool setClipboard(ClipboardMimeData data) {
        if (!canSetClipboard() || !data.valid()) return false;
        auto* next = makeSource(data);
        if (!next) return false;
        releaseClipboard();
        source = next;
        clipboard_ = std::move(data);
        api.send(device, 1, source, serial);
        if (!flush()) {
            releaseClipboard();
            return false;
        }
        detail::advanceClipboardToken(clipboardToken_);
        return true;
    }
    bool ownsClipboard(std::uint64_t expectedToken) const {
        return expectedToken != 0 && source && expectedToken == clipboardToken_;
    }
    bool clearClipboard(std::uint64_t expectedToken) {
        if (!ownsClipboard(expectedToken)) return false;
        // Destroying the source relinquishes selection even without keyboard focus.
        releaseClipboard();
        discard(std::exchange(selection, nullptr));
        flush();
        detail::advanceClipboardToken(clipboardToken_);
        return true;
    }
    ClipboardMimeData clipboardData(std::span<const std::string_view> preferred) const {
        if (source) return detail::preferredData(clipboard_, preferred);
        auto it = offers.find(selection);
        if (it == offers.end()) return {};
        return detail::receivePreferred(preferred, it->second.types,
            [this](const char* type) { return receiveSelection(selection, 1, type); });
    }
    std::optional<std::string> receiveSelection(Proxy* proxy, U opcode, const char* type) const {
        int fds[2];
        if (!detail::createNonBlockingReadPipe(fds)) return {};
        api.marshal(proxy, opcode, nullptr, api.version(proxy), 0, type, fds[1]);
        ::close(fds[1]);
        std::optional<std::string> result;
        if (flushSelectionRequest())
            result = detail::readSelection(fds[0], std::chrono::steady_clock::now() + std::chrono::seconds(1));
        ::close(fds[0]);
        return result;
    }

    explicit WaylandDisplay(EventLoop& loop) : loop_(&loop) {}
    bool init() {
        if (!connect()) return false;
        watch = loop_->addFdWatch(api.fd(display), true, [this] { dispatch(); });
#if defined(__linux__)
        themeWatcher_.start(*loop_, [this](const SystemThemeInfo& info) {
            auto pin = weak_from_this().lock();
            if (!pin) return;
            const ThemeChangedEvent event{info.dark, detail::paletteFromThemeInfo(info)};
            for (const auto& target : snapshotTargets()) {
                target.invoke([&](WaylandTarget& w) { w.injectPlatformEvent(event); });
            }
        });
#endif
        return watch && flush();
    }
    ~WaylandDisplay() {
        destroying_ = true;
        detachLifetime();
#if defined(__linux__)
        themeWatcher_.stop();
#endif
        removeDisplayWatches();
        if (!display) return;
        releaseSeat();
        cancelTransfers(nullptr);
        api.release(primaryMgr, 2);
        api.release(presentation);
        api.release(idleInhibitMgr);
        api.release(iconMgr);
        releaseInput(layerShell, 1, 3);
        for (auto p : {exporter, cursorMgr, inputMgr, decorMgr, kdeDecorMgr, activationMgr, fractionMgr,
                       views, wm, dataMgr, shm, compositor, registry})
            if (p) api.drop(p);
        api.disconnect(display);
    }
};

class WaylandWindow final : public WaylandTarget {
    std::shared_ptr<WaylandDisplay> session;
    Api& api;
    Proxy *surface{}, *xdg{}, *top{}, *popup{}, *decor{}, *fraction{}, *view{}, *layerSurface{};
    Proxy *idleInhibitor_{};
    U nextWidth{}, nextHeight{}, scale120_{};
    U layerWidth_{}, layerHeight_{};
    std::optional<U> pendingSerial_;
    std::map<Proxy*, std::function<void(std::uint64_t)>> feedback_;
    U refreshNs_{};
    Proxy* remapSync_{};
    bool unmapped_{};
    bool customLayer() const { return config_.role == WindowRole::LayerSurface; }
    bool layerActive() const { return customLayer() && layerSurface && !isClosed(); }
    bool ignoringConfigure() const noexcept { return unmapped_ || remapSync_ != nullptr; }
    void remapSynced(Proxy* object, Arg*) {
        if (object != remapSync_) return;
        api.forget(remapSync_);
    }
    void startRemapSync() {
        api.forget(remapSync_);
        remapSync_ = api.marshal(session->display, 0, &callbackType, 1, 0, nullptr);
        listen<&WaylandWindow::remapSynced>(remapSync_);
    }

    void finishFeedback(Proxy* proxy, std::uint64_t timestamp) {
        auto entry = feedback_.extract(proxy);
        api.forget(proxy); // Both terminal events are protocol destructors.
        if (entry.empty() || isClosed()) return;
        try {
            entry.mapped()(timestamp);
        } catch (...) {
            // User callbacks cannot unwind through libwayland.
        }
    }
    void presented(Proxy* proxy, Arg* args) {
        const auto seconds = (std::uint64_t(args[0].u) << 32) | args[1].u;
        const auto ns = args[2].u;
        constexpr auto billion = 1'000'000'000ull;
        if (ns >= billion || seconds > (UINT64_MAX - ns) / billion)
            return finishFeedback(proxy, 0);
        refreshNs_ = args[3].u;
        finishFeedback(proxy, seconds * billion + ns);
    }
    void discarded(Proxy* proxy, Arg*) { finishFeedback(proxy, 0); }

    void configureSerial(Proxy* role, U opcode, U serial) {
        if (config_.externalPresent) pendingSerial_ = serial;
        else api.send(role, opcode, serial);
    }
    void setDestination(U w, U h) {
        if (view && w && h && w <= INT32_MAX && h <= INT32_MAX)
            api.send(view, 2, int(w), int(h));
    }
    bool canInteract() const {
        return top && isVisible() && session->seat && session->pointerPress_ &&
               session->pointerFocus == this && !isLocalDragActive();
    }
    bool mapped{}, grabbed{}, pendingResize_{};
    bool suspended_{};
    bool hasPendingTopConfigure_{}, nextTiled_{}, nextSuspended_{};
    WindowStateEvent nextState_{};
    bool usingKdeDecoration_{};
    WindowDecorationMode nextDecorationMode_;
    gfx::RectF bounds_{};
    bool flush() { return session->flush(); }
    std::map<Proxy*, std::function<void(std::string)>> tokens;
    Buffer buffers[2];
    std::vector<std::uint8_t> pending;
    template<WaylandHandler<WaylandWindow>... handlers>
    void listen(Proxy* object) {
        if (object) api.listen(object, dispatchWaylandEvent<WaylandWindow, handlers...>, this, nullptr);
    }

    bool isToast() const noexcept { return config_.role == WindowRole::NotificationToast; }
    static U toastAnchorMask(ToastAnchor anchor) noexcept {
        switch (anchor) {
        case ToastAnchor::TopRight: return 1u | 8u;
        case ToastAnchor::BottomLeft: return 2u | 4u;
        case ToastAnchor::TopLeft: return 1u | 4u;
        case ToastAnchor::BottomRight: return 2u | 8u;
        }
        return 2u | 8u;
    }
    static int toastMargin(U margin) noexcept {
        return int(std::min(margin, U(INT32_MAX)));
    }
    void finishConfigure(bool first, bool repaint) {
        const WeakRef<WaylandWindow> self(*this);
        if (first && onConfigured) onConfigured();
        if (!self.alive() || isClosed()) return;
        if (config_.visible) submitPending();
        if (repaint && self.alive()) requestFrame();
    }
    void layerConfigure(Proxy*, Arg* args) {
        if (isClosed() || !layerSurface || ignoringConfigure()) return;
        configureSerial(layerSurface, 6, args[0].u);
        const bool first = !ready_;
        const U w = args[1].u ? args[1].u : layerWidth_;
        const U h = args[2].u ? args[2].u : layerHeight_;
        pendingResize_ = false;
        ready_ = true;
        const WeakRef<WaylandWindow> self(*this);
        updateSize(w, h, scale());
        if (self.alive()) finishConfigure(first, true);
    }
    void layerClosed(Proxy*, Arg*) { layerShellRemoved(); }
    void layerShellRemoved() override {
        if (!layerSurface) return;
        const WeakRef<WaylandWindow> self(*this);
        auto display = session;
        api.release(layerSurface, 7);
        mapped = ready_ = pendingResize_ = false;
        display->remove(surface);
        if (self.alive()) finishClose();
    }
    void idleInhibitRemoved() override {
        api.release(idleInhibitor_);
    }

    void configureBounds(Proxy*, Arg* args) {
        bounds_ = {0, 0, float(args[0].i), float(args[1].i)};
    }
    void decorationConfigure(Proxy*, Arg* args) {
        // Both protocols use 2 for server, 1 for client. KDE also permits 0 for none.
        if (args[0].u == 2u) nextDecorationMode_ = WindowDecorationMode::System;
        else if (args[0].u == 1u && config_.decorated) nextDecorationMode_ = WindowDecorationMode::Client;
        else nextDecorationMode_ = WindowDecorationMode::None;
        if (usingKdeDecoration_) applyDecoration();
    }
    void applyDecoration() {
        if (std::exchange(decorationMode_, nextDecorationMode_) != nextDecorationMode_) requestFrame();
    }
    void recordTopStates(const Array* states) noexcept {
        if (!states || !states->data) return;
        const auto* begin = static_cast<const U*>(states->data);
        const auto* end = begin + states->size / sizeof(U);
        for (const U* it = begin; it != end; ++it) {
            if (*it == 1) nextState_.maximized = true;
            else if (*it == 2) nextState_.fullscreen = true;
            else if (*it >= 5 && *it <= 8) nextTiled_ = true;
            else if (*it == 9) nextSuspended_ = true;
        }
    }
    void sizeHint(Proxy*, Arg* args) {
        if (ignoringConfigure()) return;
        hasPendingTopConfigure_ = true;
        nextWidth = U(std::max(0, args[0].i));
        nextHeight = U(std::max(0, args[1].i));
        nextState_ = {};
        nextTiled_ = nextSuspended_ = false;
        recordTopStates(args[2].a);
    }
    bool applyTopConfigure(U w, U h) {
        tiled_ = nextTiled_;
        const bool resume = std::exchange(suspended_, nextSuspended_) && !nextSuspended_;
        // Some compositors report fullscreen alone while covering a maximized window.
        if (nextState_.fullscreen && state_.maximized) nextState_.maximized = true;
        const WeakRef<WaylandWindow> self(*this);
        emitWindowState(nextState_);
        if (!self.alive() || isClosed()) return false;
        applyTopSize(w, h);
        return resume && self.alive();
    }
    bool applyConfigureSize(U w, U h) {
        if (std::exchange(hasPendingTopConfigure_, false)) return applyTopConfigure(w, h);
        if (w && h) updateSize(w, h, scale()); // popup
        return false;
    }
    void applyTopSize(U w, U h) {
        const bool floating = isFloatingNormalState();
        if (!w) w = floating ? normalWidth_ : logicalWidth();
        if (!h) h = floating ? normalHeight_ : logicalHeight();
        // A transition to floating need not change the surface dimensions.
        rememberNormalSize(w, h);
        updateSize(w, h, scale());
    }
    static U scaledPixels120(U logical, U scale120) noexcept {
        if (logical == 0u) return 0u;
        const std::uint64_t num = std::uint64_t(logical) * std::uint64_t(scale120) + 60ull;
        const std::uint64_t px = num / 120ull;
        if (px < 1ull) return 1u;
        return px > UINT32_MAX ? UINT32_MAX : U(px);
    }
    bool sameGeometry(U w, U h, U physW, U physH, float factor) const noexcept {
        return w == logicalWidth() && h == logicalHeight() &&
               physW == physicalWidth() && physH == physicalHeight() &&
               factor == scale();
    }
    void updateSize(U w, U h, float factor) {
        const float nextScale = detail::validScale(factor);
        const U physW = scale120_ ? scaledPixels120(w, scale120_) : detail::pixels(w, nextScale);
        const U physH = scale120_ ? scaledPixels120(h, scale120_) : detail::pixels(h, nextScale);
        if (!config_.externalPresent) setDestination(w, h);
        if (sameGeometry(w, h, physW, physH, nextScale)) return;
        pending.clear();
        for (auto& b : buffers) {
            b.fullDamage = true;
            b.pendingDamage.clear();
        }
        const WeakRef<WaylandWindow> self(*this);
        injectEvent(ResizeEvent{w, h, physW, physH, nextScale});
        if (self.alive()) requestFrame();
    }
    void acknowledge(Proxy*, Arg* args) {
        if (isClosed() || ignoringConfigure()) return;
        configureSerial(xdg, 4, args[0].u);
        const WeakRef<WaylandWindow> self(*this);
        const bool first = !ready_;
        ready_ = true;
        // Latch decoration and geometry together before requesting a presentation.
        const bool changed = std::exchange(decorationMode_, nextDecorationMode_) != nextDecorationMode_;
        const U w = std::exchange(nextWidth, 0u);
        const U h = std::exchange(nextHeight, 0u);
        const bool resume = applyConfigureSize(w, h);
        if (self.alive() && !isClosed())
            finishConfigure(first, first || changed || resume || config_.externalPresent);
    }
    void preferredScale(Proxy*, Arg* args) {
        if (!args[0].u) return;
        scale120_ = std::clamp(args[0].u, 30u, 1920u);
        updateSize(logicalWidth(), logicalHeight(), float(scale120_) / 120.f);
    }
    void closing(Proxy* object, Arg*) {
        if (object == popup) return finishClose(); // popup_done is a dismissal
        queueNativeClose();
    }
    void tokenDone(Proxy* token, Arg* args) {
        auto node = tokens.extract(token);
        api.release(token, 4);
        if (node.empty()) return;
        loop_->post(WeakRef<WaylandWindow>(*this),
                    [fn = std::move(node.mapped()), value = std::string(args[0].s)](WaylandWindow& w) {
                        if (!w.isClosed()) fn(value);
                    });
    }

    void released(Proxy* object, Arg*) {
        for (auto& b : buffers) {
            if (object == b.proxy) b.busy = false;
        }
        submitPending();
    }
    enum class CommitState { Committed, Deferred, Failed };

    void sendLogicalDamage(detail::PixelRect r) {
        const float s = scale();
        const int x0 = int(std::floor(r.x / s));
        const int y0 = int(std::floor(r.y / s));
        const int x1 = int(std::ceil((r.x + r.width) / s));
        const int y1 = int(std::ceil((r.y + r.height) / s));
        api.send(surface, 2, x0, y0, std::max(1, x1 - x0), std::max(1, y1 - y0));
    }
    void sendSurfaceDamage(const Buffer& buffer, U w, U h) {
        const bool useBufferDamage = api.version(surface) >= 4;
        if (buffer.fullDamage || buffer.pendingDamage.empty()) {
            if (useBufferDamage) api.send(surface, 9, 0, 0, int(w), int(h));
            else api.send(surface, 2, 0, 0, int(logicalWidth()), int(logicalHeight()));
            return;
        }
        for (const auto& r : buffer.pendingDamage) {
            if (useBufferDamage) api.send(surface, 9, int(r.x), int(r.y), int(r.width), int(r.height));
            else sendLogicalDamage(r);
        }
    }
    void copyBufferPixels(Buffer& buffer, std::span<const std::uint8_t> bytes, U w) {
        if (buffer.fullDamage || buffer.pendingDamage.empty()) {
            std::memcpy(buffer.bytes, bytes.data(), bytes.size());
            return;
        }
        auto* dst = static_cast<std::uint8_t*>(buffer.bytes);
        for (const auto& r : buffer.pendingDamage) detail::copyPixelRect(dst, bytes.data(), w * 4, r);
    }
    CommitState commitToFreeBuffer(std::span<const std::uint8_t> bytes, U w, U h) {
        if (!ready_ || !config_.visible || pendingResize_) return CommitState::Deferred;
        for (auto& buffer : buffers) {
            if (buffer.busy) continue;
            if (!prepare(buffer, w, h)) return CommitState::Failed;
            copyBufferPixels(buffer, bytes, w);
            buffer.busy = mapped = true;
            api.send(surface, 1, buffer.proxy, 0, 0);
            sendSurfaceDamage(buffer, w, h);
            buffer.fullDamage = false;
            buffer.pendingDamage.clear();
            api.send(surface, 6);
            return flush() ? CommitState::Committed : CommitState::Failed;
        }
        return CommitState::Deferred;
    }
    void submitPending() {
        if (pending.empty() || !ready_ || !config_.visible) return;
        if (!validFrame(pending, physicalWidth(), physicalHeight())) {
            pending.clear();
            return;
        }
        if (commitToFreeBuffer(pending, physicalWidth(), physicalHeight()) != CommitState::Deferred)
            pending.clear();
    }
    bool prepare(Buffer& buf, U w, U h) {
        if (buf.proxy && buf.width == w && buf.height == h) return true;
        if (!buf.allocate(api, session->shm, w, h)) return false;
        listen<&WaylandWindow::released>(buf.proxy);
        return true;
    }

    void setupRemap() {
        if (decor) api.send(decor, 1, config_.decorated ? 2u : (usingKdeDecoration_ ? 0u : 1u));
        api.send(top, 2, config_.title.c_str());
        api.send(top, 3, config_.appId.c_str());
        if (config_.resizable) api.send(top, 8, int(config_.minWidth), int(config_.minHeight));
        else {
            api.send(top, 7, int(logicalWidth()), int(logicalHeight()));
            api.send(top, 8, int(logicalWidth()), int(logicalHeight()));
        }
    }

    void popupSize(Proxy*, Arg* args) {
        nextWidth = args[2].i > 0 ? U(args[2].i) : logicalWidth();
        nextHeight = args[3].i > 0 ? U(args[3].i) : logicalHeight();
        popupRect_ = gfx::RectF{float(args[0].i), float(args[1].i),
                                float(nextWidth), float(nextHeight)};
    }

    void setAnchor(Proxy* positioner, const WaylandWindow& parent, const PopupConfig& config) {
        // xdg_positioner requires a positive rectangle inside the parent.
        auto anchor = detail::popupAnchor(config);
        const int w = int(std::min(parent.logicalWidth(), U(INT32_MAX)));
        const int h = int(std::min(parent.logicalHeight(), U(INT32_MAX)));
        const int x = int(std::clamp(double(anchor.x), 0., double(w - 1)));
        const int y = int(std::clamp(double(anchor.y), 0., double(h - 1)));
        const int width = int(std::clamp(double(anchor.width), 1., double(w - x)));
        const int height = int(std::clamp(double(anchor.height), 1., double(h - y)));
        api.send(positioner, 2, x, y, width, height);
        api.send(positioner, 3, 6u); // bottom left
        api.send(positioner, 4, 8u); // grow down and right
        constexpr U slide = 1u | 2u;
        api.send(positioner, 5, slide | (config.flipX ? 4u : 0u) | (config.flipY ? 8u : 0u));
        if (anchor.empty()) api.send(positioner, 6, 0, -1);
    }

    bool setupPopup(const WaylandWindow& parent, const PopupConfig& config) {
        auto positioner = api.make(session->wm, 1, &positionerType);
        if (!positioner) return false;
        api.send(positioner, 1, int(logicalWidth()), int(logicalHeight()));
        setAnchor(positioner, parent, config);
        popup = api.make(xdg, 2, &popupType, parent.xdg, positioner);
        api.release(positioner);
        if (!popup) return false;
        listen<&WaylandWindow::popupSize, &WaylandWindow::closing>(popup);
        grabbed = config.grabInput && session->seat && session->grabSerial &&
                  (parent.top || parent.grabbed);
        if (grabbed) api.send(popup, 1, session->seat, session->grabSerial);
        return true;
    }

    void setupDecoration() {
        if (session->decorMgr) {
            decor = api.make(session->decorMgr, 1, &decoration, top);
        } else if (session->kdeDecorMgr) {
            usingKdeDecoration_ = true;
            decor = api.make(session->kdeDecorMgr, 0, &kdeDecoration, surface);
        }
        if (!decor) return;
        decorationMode_ = nextDecorationMode_ = WindowDecorationMode::None;
        listen<&WaylandWindow::decorationConfigure>(decor);
    }

    Proxy* exported_{};
    std::string parentHandle_;
    void handleExport(Proxy*, Arg* args) { parentHandle_ = detail::waylandParent(args[0].s); }

    void configureToast() {
        auto& options = config_.layerShell;
        options = {};
        options.namespaceName = config_.appId + ".notification";
        options.anchor = LayerAnchor(toastAnchorMask(config_.toastAnchor));
        options.marginTop = options.marginBottom = toastMargin(config_.toastMarginY);
        options.marginLeft = options.marginRight = toastMargin(config_.toastMarginX);
    }
    bool validLayerSize(U w, U h) const {
        const U anchors = U(config_.layerShell.anchor);
        if (w > INT32_MAX || h > INT32_MAX) return false;
        return (w || (anchors & 12) == 12) && (h || (anchors & 3) == 3);
    }
    bool validKeyboardMode(LayerKeyboardMode mode) const {
        return U(mode) < 2 || (mode == LayerKeyboardMode::OnDemand &&
                               api.version(session->layerShell) >= 4);
    }
    void applyLayerState() {
        const auto& options = config_.layerShell;
        api.send(layerSurface, 0, layerWidth_, layerHeight_);
        api.send(layerSurface, 1, U(options.anchor));
        api.send(layerSurface, 2, options.exclusiveZone);
        api.send(layerSurface, 3, options.marginTop, options.marginRight,
                 options.marginBottom, options.marginLeft);
        api.send(layerSurface, 4, U(options.keyboardMode));
    }
    bool setupLayer() {
        if (!session->layerShell) return false;
        if (isToast()) configureToast();
        const auto& options = config_.layerShell;
        if (U(options.layer) > 3 || U(options.anchor) > 15 || !validKeyboardMode(options.keyboardMode))
            return false;
        if (!validLayerSize(layerWidth_, layerHeight_)) return false;
        const auto& ns = options.namespaceName.empty() ? config_.appId : options.namespaceName;
        layerSurface = api.make(session->layerShell, 0, &layerSurfaceType, surface,
                                static_cast<Proxy*>(nullptr), U(options.layer), ns.c_str());
        if (!layerSurface) return false;
        listen<&WaylandWindow::layerConfigure, &WaylandWindow::layerClosed>(layerSurface);
        applyLayerState();
        return true;
    }
    bool commitLayerState() {
        if (unmapped_) return true;
        applyLayerState();
        if (!config_.externalPresent) api.send(surface, 6);
        const bool sent = flush();
        if (config_.externalPresent) requestFrame();
        return sent;
    }

    bool setupTop() {
        top = api.make(xdg, 1, &toplevel);
        if (!top) return false;
        listen<&WaylandWindow::sizeHint, &WaylandWindow::closing,
               &WaylandWindow::configureBounds, nullptr>(top);
        exported_ = api.make(session->exporter, 1, &exportedType, surface);
        listen<&WaylandWindow::handleExport>(exported_);
        setupDecoration();
        setupRemap();
        return true;
    }

    void setupScale() {
        view = api.make(session->views, 1, &viewport, surface);
        if (view) {
            fraction = api.make(session->fractionMgr, 1, &fractional, surface);
            listen<&WaylandWindow::preferredScale>(fraction);
            if (!config_.externalPresent) setDestination(logicalWidth(), logicalHeight());
        } else {
            scale120_ = 0u;
            updateSize(logicalWidth(), logicalHeight(), 1.f);
        }
    }

    std::unique_ptr<WindowBase> makePopup(const WindowConfig& c, const PopupConfig& config,
                                              EventLoop& loop) const override {
        if (layerSurface || !logicalWidth() || !logicalHeight()) return {};
        auto child = std::make_unique<WaylandWindow>(c, loop, session);
        if (!child->init(this, &config)) return {};
        return child;
    }

public:
    WaylandWindow(const WindowConfig& c, EventLoop& loop, std::shared_ptr<WaylandDisplay> display)
        : WaylandTarget(c, &loop), session(std::move(display)), api(session->api),
          nextDecorationMode_(decorationMode_) {
        ready_ = false;
        layerWidth_ = c.width;
        layerHeight_ = c.height;
    }
    ~WaylandWindow() override {
        dismissChildren();
        detachLifetime();
        session->remove(surface);
        for (auto& entry : feedback_) api.drop(entry.first);
        api.forget(remapSync_);
        for (auto& entry : tokens) {
            auto proxy = entry.first;
            api.release(proxy, 4);
        }
        for (auto& buf : buffers) buf.reset(api);
        api.release(exported_);
        api.release(decor);
        api.release(fraction);
        api.release(view);
        api.release(popup);
        api.release(top);
        api.release(layerSurface, 7);
        api.release(idleInhibitor_);
        api.release(xdg);
        api.release(surface);
        flush();
    }

    bool init(const WaylandWindow* parent = nullptr, const PopupConfig* config = nullptr) {
        surface = api.make(session->compositor, 0, api.surface);
        if (!surface) return false;
        if (isToast() || customLayer()) {
            if (parent || !setupLayer()) return false;
        } else {
            xdg = api.make(session->wm, 2, &xdgSurface, surface);
            if (!xdg) return false;
            listen<&WaylandWindow::acknowledge>(xdg);
            if (!(parent ? setupPopup(*parent, *config) : setupTop())) return false;
        }
        setupScale();
        session->windows.emplace(surface, this);
        attach(SurfaceKind::Wayland, session->display, surface);
        api.send(surface, 6);
        return flush();
    }

    // With both displays available, choose the backend before the caller receives a
    // surface or creates a swapchain. A slow compositor must not stall window creation.
    bool negotiateSystemDecoration() {
        if (!decor) return false;
        detail::waitWayland(*session, [this] { return !ready_ && !isClosed(); },
            [this](auto deadline, short events) { return pollUntil(api.fd(session->display), deadline, events); });
        return decorationMode_ == WindowDecorationMode::System;
    }

    bool isExposed() const noexcept override {
        // Wait for the compositor configure on initial map and after hide()/show() remap.
        return WindowBase::isExposed() && ready_ && !suspended_;
    }
    gfx::RectF availableWorkArea() const noexcept override {
        // Wayland reports recommended bounds but no global screen origin.
        return bounds_.empty() ? Window::availableWorkArea() : bounds_;
    }
    void show() override {
        if (!ready_ && !isClosed()) {
            const bool remapping = std::exchange(unmapped_, false);
            if (remapping) startRemapSync();
            if (top) setupRemap();
            if (layerSurface && remapping) applyLayerState();
            // Solicit initial/remap configure via bufferless commit (safe even in
            // externalPresent mode because no swapchain buffer is attached yet).
            api.send(surface, 6);
            flush();
            // A Vulkan swapchain init on a separate Wayland event queue may have
            // already read the initial configure into the default queue before poll().
            if (loop_) {
                loop_->post(WeakRef<WaylandDisplay>(*session),
                            [](WaylandDisplay& d) { d.dispatch(); });
            }
        }
        WeakRef<WaylandWindow> self(*this);
        WindowBase::show();
        if (self.alive()) submitPending();
    }
    void hide() override {
        WindowBase::hide();
        WeakRef<WaylandWindow> self(*this);
        auto display = session;
        const bool leave = display->forgetDrag(this, surface);
        if (!self.alive()) return;
        if (!isVisible()) unmap();
        // Finish teardown first. The leave callback may destroy or re-show us.
        if (leave) injectPlatformEvent(DragLeaveEvent{});
    }
    void resetPendingSurfaceState() {
        pending.clear();
        unmapped_ = true;
        api.forget(remapSync_);
        pendingSerial_.reset();
        mapped = ready_ = false;
        nextWidth = nextHeight = 0;
        hasPendingTopConfigure_ = false;
        for (auto& b : buffers) {
            b.fullDamage = true;
            b.pendingDamage.clear();
        }
    }
    void unmapClosed() {
        api.release(idleInhibitor_);
        if (popup) {
            resetPendingSurfaceState();
            api.release(popup);
            flush();
            return;
        }
        if (layerSurface) {
            resetPendingSurfaceState();
            api.release(layerSurface, 7);
            pendingResize_ = false;
            flush();
            return;
        }
        // Leave wl_surface untouched during toplevel close so an attached Vulkan
        // swapchain (wp_fifo_v1 / wp_linux_drm_syncobj_surface_v1) tears down
        // cleanly before ~WaylandWindow() destroys the xdg_toplevel and wl_surface.
        if (mapped || ready_) resetPendingSurfaceState();
        else pending.clear();
    }
    void unmap() {
        if (isClosed()) return unmapClosed();
        const bool wasShmMapped = mapped;
        // Preserve an in-flight initial configure when no protocol unmap occurs.
        if (!mapped && !ready_) {
            pending.clear();
            return;
        }
        resetPendingSurfaceState();
        // Only detach via wl_surface.attach(NULL) when this window owns SHM
        // commits; never commit a null buffer underneath an active Vulkan WSI surface.
        if (config_.externalPresent || !wasShmMapped) return;
        api.send(surface, 1, nullptr, 0, 0);
        api.send(surface, 6);
        flush();
    }
    bool setLayerKeyboardInteractivity(LayerKeyboardMode mode) override {
        if (!layerActive() || !validKeyboardMode(mode)) return false;
        config_.layerShell.keyboardMode = mode;
        return commitLayerState();
    }
    bool setLayerSize(U w, U h) override {
        if (!layerActive() || !validLayerSize(w, h)) return false;
        layerWidth_ = w;
        layerHeight_ = h;
        return commitLayerState();
    }
    bool setLayerMargins(int t, int r, int b, int l) override {
        if (!layerActive()) return false;
        auto& options = config_.layerShell;
        options.marginTop = t;
        options.marginRight = r;
        options.marginBottom = b;
        options.marginLeft = l;
        return commitLayerState();
    }
    bool unmapLayerSurface() override {
        if (!layerActive()) return false;
        if (!unmapped_) hide();
        return true;
    }
    bool remapLayerSurface() override {
        if (!layerActive()) return false;
        if (!isVisible()) show();
        return true;
    }
    U pendingConfigureSerial() const noexcept override { return pendingSerial_.value_or(0); }
    bool flushPendingExternalPresent(U w, U h) override {
        if (!config_.externalPresent || !isExposed()) return false;
        if (w != physicalWidth() || h != physicalHeight()) return false;
        if (pendingSerial_) {
            if (layerSurface) api.send(layerSurface, 6, *pendingSerial_);
            else api.send(xdg, 4, *pendingSerial_);
            pendingSerial_.reset();
        }
        setDestination(logicalWidth(), logicalHeight());
        return flush();
    }
    void setPrimarySelectionText(std::string_view text) override {
        auto display = session;
        if (!isClosed()) display->setPrimary(text);
    }
    std::string primarySelectionText() const override { return session->primaryText(); }
    U takePointerPress() {
        // During a compositor grab the client may never see the release.
        session->grabSerial = 0;
        session->pressedButtons_ = 0;
        return std::exchange(session->pointerPress_, 0);
    }
    bool startInteractiveMove() override {
        if (!canInteract()) return false;
        api.send(top, 5, session->seat, takePointerPress());
        return flush();
    }
    bool startInteractiveResize(U edge) override {
        if (!canInteract() || !config_.resizable || detail::resizeDirection(edge) < 0) return false;
        api.send(top, 6, session->seat, takePointerPress(), edge);
        return flush();
    }
    std::uint32_t presentationRefreshNs() const override { return refreshNs_; }
    bool presentationClockIsMonotonic() const override {
        return session->presentation && session->monotonicPresentation;
    }
    bool requestPresentationFeedback(std::function<void(std::uint64_t)> callback) override {
        if (!callback || isClosed() || !session->presentation) return false;
        // Unlike most factory requests, feedback places the new id last.
        auto* proxy = api.marshal(session->presentation, 1, &session->feedbackType, 1, 0, surface, nullptr);
        if (!proxy) return false;
        listen<nullptr, &WaylandWindow::presented, &WaylandWindow::discarded>(proxy);
        feedback_.emplace(proxy, std::move(callback));
        return true;
    }
    void minimize() override {
        if (isClosed() || !top) return;
        api.send(top, 13);
        flush();
    }
    void setMaximized(bool maximized) override {
        if (isClosed() || !top) return;
        api.send(top, maximized ? 9u : 10u);
        flush();
    }
    void setFullscreen(bool fullscreen) override {
        if (isClosed() || !top) return;
        if (fullscreen) api.send(top, 11, static_cast<Proxy*>(nullptr));
        else api.send(top, 12);
        flush();
    }
    bool disableIdleInhibit() {
        if (!idleInhibitor_) return true;
        api.release(idleInhibitor_);
        return flush();
    }
    bool setIdleInhibit(bool enabled) override {
        if (isClosed() || !surface) return false;
        if (!enabled) return disableIdleInhibit();
        if (idleInhibitor_) return true;
        if (!session->idleInhibitMgr) return false;
        idleInhibitor_ = api.make(session->idleInhibitMgr, 1, &idleInhibitorType, surface);
        return idleInhibitor_ && flush();
    }
    void setTitle(std::string_view title) override {
        WindowBase::setTitle(title);
        api.send(top, 2, config_.title.c_str());
        flush();
    }
    void setCursor(CursorShape shape) override {
        cursor_ = shape;
        if (session->pointerFocus != this || !session->enterSerial) return;
        if (shape == CursorShape::Hidden) {
            if (!session->pointer) return;
            api.send(session->pointer, 0, session->enterSerial, static_cast<Proxy*>(nullptr), 0, 0);
            flush();
            return;
        }
        const auto& shapes = detail::waylandShapes;
        if (!session->cursor || U(shape) >= std::size(shapes)) return;
        api.send(session->cursor, 1, session->enterSerial, shapes[U(shape)]);
        flush();
    }
    void setImeCursorRect(gfx::RectF rect) override {
        ime_ = rect;
        textInputChanged();
    }
    void textInputChanged() override {
        if (session->textFocus != this) return;
        session->text.changed(*this);
        session->scheduleTextInput();
    }
    void activate(std::string_view token) override {
        if (!top || token.empty()) return;
        api.send(session->activationMgr, 2, std::string(token).c_str(), surface);
        flush();
    }
    bool resizeTop(U width, U height) {
        if (!top || !isFloatingNormalState()) return false;
        if (!config_.resizable || width < config_.minWidth || height < config_.minHeight) {
            config_.minWidth = std::min(config_.minWidth, width);
            config_.minHeight = std::min(config_.minHeight, height);
            if (!config_.resizable) api.send(top, 7, int(width), int(height));
            api.send(top, 8, int(config_.resizable ? config_.minWidth : width),
                     int(config_.resizable ? config_.minHeight : height));
        }
        auto display = session;
        updateSize(width, height, scale());
        return display->flush();
    }
    bool requestSize(U width, U height) override {
        if (isClosed() || !width || !height || width > U(INT32_MAX) || height > U(INT32_MAX)) return false;
        if (!isToast()) return resizeTop(width, height);
        return resizeToast(width, height);
    }
    bool resizeToast(U width, U height) {
        if (!layerSurface) return false;
        if (!pendingResize_ && width == logicalWidth() && height == logicalHeight()) return true;
        layerWidth_ = width;
        layerHeight_ = height;
        pendingResize_ = true;
        return commitLayerState();
    }
    void requestActivationToken(std::string_view id, std::function<void(std::string)> cb) override {
        if (!cb) return;
        auto token = api.make(session->activationMgr, 1, &tokenType);
        if (!token) return cb({});
        tokens.emplace(token, std::move(cb));
        listen<&WaylandWindow::tokenDone>(token);
        if (session->serial && session->seat) api.send(token, 0, session->serial, session->seat);
        if (!id.empty()) api.send(token, 1, std::string(id).c_str());
        api.send(token, 2, surface);
        api.send(token, 3);
        flush();
    }
    void setIcon(std::span<const gfx::Image> images) override {
        if (isClosed() || !top || !session->iconMgr || !session->shm) return;
        assignIcon(api, session->iconMgr, top, session->shm, images);
        // A first frame or pending configure already has a commit coming.
        if (isExposed() && !pendingSerial_) api.send(surface, 6);
        flush();
    }
    std::uint64_t clipboardChangeToken() const override { return session->clipboardToken_; }
    bool ownsClipboard(std::uint64_t expectedToken) const override {
        return session->ownsClipboard(expectedToken);
    }
    bool clearClipboard(std::uint64_t expectedToken) override {
        return session->clearClipboard(expectedToken);
    }
    void exportPortalParentHandle(std::function<void(std::string)> cb) const override {
        if (!cb) return;
        // Usually cached by the first configure. Bound the wait for early dialogs.
        const auto pin = session;
        const WeakRef<const WaylandWindow> self(*this);
        const auto pending = [&] {
            return self.alive() && exported_ && parentHandle_.empty() && !isClosed();
        };
        const auto poll = [&](auto deadline, short events) {
            return pollUntil(pin->api.fd(pin->display), deadline, events);
        };
        if (!detail::waitWayland(*pin, pending, poll) || !self.alive()) return cb({});
        cb(isClosed() ? std::string{} : parentHandle_);
    }
    TransferCapabilities transferCapabilities() const noexcept override {
        const bool clipboard = session->device && session->dataMgr;
        const bool drag = clipboard && session->api.version(session->dataMgr) >= 3;
        return {clipboard, !isClosed() && session->canSetClipboard(), clipboard, drag,
                isVisible() && session->canStartDrag(*this), drag};
    }
    bool setClipboardData(ClipboardMimeData data) override {
        return !isClosed() && session->setClipboard(std::move(data));
    }
    ClipboardMimeData clipboardData(std::span<const std::string_view> types) const override {
        return session->clipboardData(types);
    }
    bool startDrag(ClipboardMimeData data, DragAction allowed) override {
        return startDrag(OutboundDragRequest{std::move(data), {}, allowed});
    }
    bool startDrag(OutboundDragRequest request) override {
        return isVisible() && session->startDrag(*this, surface, std::move(request));
    }
    bool isLocalDragActive() const noexcept override {
        return surface && session->dragOrigin_ == surface;
    }
    void cancelDrag() override {
        auto display = session;
        if (isLocalDragActive()) display->releaseDrag();
    }

    bool commitSoftwarePixels(std::span<const std::uint8_t> bytes, U w, U h) override {
        return commitSoftwarePixels(bytes, w, h, {});
    }
    bool commitSoftwarePixels(std::span<const std::uint8_t> bytes, U w, U h,
                              std::span<const gfx::RectF> damage) override {
        if (config_.externalPresent || !validFrame(bytes, w, h)) return false;
        const auto [rects, full] = clampDamageList(damage, w, h);
        for (auto& buffer : buffers) recordBufferDamage(buffer, rects, full);
        const auto state = commitToFreeBuffer(bytes, w, h);
        if (state == CommitState::Failed) return false;
        if (state == CommitState::Deferred) pending.assign(bytes.begin(), bytes.end());
        return true;
    }
    void discardPendingSoftwarePixels() override { pending.clear(); }
};
} // namespace

namespace detail {
bool xcbNativeRoleSupport(EventLoop& loop, WindowRole role);

static bool envNonEmpty(const char* name) noexcept {
    const char* value = std::getenv(name);
    return value && *value;
}

static bool waylandRoleSupport(EventLoop& loop, WindowRole role) {
    auto session = sessionFor<WaylandDisplay>(loop);
    if (!session) return false;
    return role != WindowRole::TopLevel ? (session->layerShell != nullptr)
                                                 : (session->wm != nullptr);
}

std::optional<bool> nativeBackendRoleSupport(EventLoop& loop, WindowRole role) {
    const bool hasWayland = envNonEmpty("WAYLAND_DISPLAY");
    const bool hasX11 = envNonEmpty("DISPLAY");
    if (hasWayland) {
        if (waylandRoleSupport(loop, role)) return true;
        if (role != WindowRole::TopLevel || !hasX11) return false;
    }
    if (hasX11) return xcbNativeRoleSupport(loop, role);
    return std::nullopt;
}
} // namespace detail

std::unique_ptr<Window> createXcb(const WindowConfig&, EventLoop&, bool requireWindowManager);

static std::unique_ptr<Window> createWayland(const WindowConfig& config, EventLoop& loop, bool hasX11) {
    auto session = detail::sessionFor<WaylandDisplay>(loop);
    if (!session) return {};
    auto window = std::make_unique<WaylandWindow>(config, loop, std::move(session));
    if (!window->init()) return {};
    if (!config.externalPresent && config.role == WindowRole::TopLevel && config.decorated && hasX11 &&
        !window->negotiateSystemDecoration()) {
        if (auto managed = createXcb(config, loop, true)) return managed;
    }
    return window;
}

std::unique_ptr<Window> Window::createNative(const WindowConfig& config, EventLoop& loop) {
    const bool hasWayland = detail::envNonEmpty("WAYLAND_DISPLAY");
    const bool hasX11 = detail::envNonEmpty("DISPLAY");
    if (hasWayland) {
        if (auto window = createWayland(config, loop, hasX11)) return window;
        if (config.role != WindowRole::TopLevel) return {};
    }
    if (hasX11) return createXcb(config, loop, false);
    return {};
}
} // namespace nuski::window
#endif
