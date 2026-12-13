#if defined(__linux__) || defined(__FreeBSD__) || defined(__OpenBSD__)
#define NUSKI_WINDOW_BASE_ONLY
#include "headless.cpp"

#include <array>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <fcntl.h>
#include <map>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace nuski::window {
using U = std::uint32_t;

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
        result[28] = result[96] = Key::Return;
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
        return result;
    }();
    return code < keys.size() ? keys[code] : Key::Unknown;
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
struct Symbol { const char* name; void* slot; };
bool load(void* lib, std::initializer_list<Symbol> table) {
    if (!lib) return false;
    for (const auto& item : table) {
        void* address = dlsym(lib, item.name);
        if (!address) return false;
        std::memcpy(item.slot, &address, sizeof address);
    }
    return true;
}

class Keyboard {
    void* lib = nullptr;
    void* context = nullptr;
    void* state = nullptr;
    void* (*newContext)(int){};
    void (*freeContext)(void*){};
    void* (*newMap)(void*, const char*, int, int){};
    void (*freeMap)(void*){};
    void* (*newState)(void*){};
    void (*freeState)(void*){};
    int (*update)(void*, U, U, U, U, U, U){};
    int (*active)(void*, const char*, int){};
    int (*utf8)(void*, U, char*, std::size_t){};
    bool init() {
        if (lib) return context != nullptr;
        lib = dlopen("libxkbcommon.so.0", RTLD_NOW | RTLD_LOCAL);
        if (!load(lib, {{"xkb_context_new",&newContext}, {"xkb_context_unref",&freeContext},
                        {"xkb_keymap_new_from_string",&newMap}, {"xkb_keymap_unref",&freeMap},
                        {"xkb_state_new",&newState}, {"xkb_state_unref",&freeState},
                        {"xkb_state_update_mask",&update}, {"xkb_state_mod_name_is_active",&active},
                        {"xkb_state_key_get_utf8",&utf8}})) return false;
        context = newContext(0);
        return context != nullptr;
    }
public:
    std::uint8_t mods{};
    ~Keyboard() {
        if (state) freeState(state);
        if (context) freeContext(context);
        if (lib) dlclose(lib);
    }

    void keymap(int fd, U length) {
        if (state) freeState(std::exchange(state, nullptr));
        if (!length || length > 16 * 1024 * 1024 || !init()) return;
        struct stat status{};
        if (fstat(fd, &status) != 0 || status.st_size < off_t(length)) return;
        void* data = mmap(nullptr, length, PROT_READ, MAP_PRIVATE, fd, 0);
        if (data == MAP_FAILED) return;
        auto* text = static_cast<const char*>(data);
        void* map = text[length - 1] == 0 ? newMap(context, text, 1, 0) : nullptr;
        munmap(data, length);
        if (!map) return;
        state = newState(map);
        freeMap(map);
    }

    void modifiers(U pressed, U latched, U locked, U group) {
        if (state) update(state, pressed, latched, locked, 0, 0, group);
        constexpr const char* names[] = {"Shift", "Control", "Mod1", "Mod4"};
        constexpr U bits[] = {1, 4, 8, 64};
        mods = 0;
        for (unsigned i = 0; i < 4; ++i) {
            if (state ? active(state, names[i], 8) > 0 : ((pressed | latched) & bits[i]) != 0)
                mods |= 1u << i;
        }
    }

    KeyEvent key(U code, bool down) {
        auto e = evdevKey(code, down, mods);
        if (!state || !down || (mods & (ModCtrl | ModAlt | ModSuper))) return e;
        char bytes[64]{};
        int size = utf8(state, code + 8, bytes, sizeof bytes);
        e.text.clear();
        if (size > 0 && size < int(sizeof bytes) && std::uint8_t(bytes[0]) >= 32 && bytes[0] != 127)
            e.text.assign(bytes, size);
        return e;
    }
};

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
union Arg { int i; U u; const char* s; Proxy* object; int fd; };
using Dispatcher = int (*)(const void*, void*, U, const Message*, Arg*);
constexpr const Interface* emptyTypes[6]{};
constexpr Message destroy{"destroy", "", emptyTypes};
constexpr Message configure{"configure", "u", emptyTypes};
constexpr Message shellOps[] = {destroy, {"create_positioner","n",emptyTypes},
    {"get_xdg_surface","no",emptyTypes}, {"pong","u",emptyTypes}};
constexpr Message ping{"ping","u",emptyTypes};
constexpr Interface shell{"xdg_wm_base",1,4,shellOps,1,&ping};
constexpr Message surfaceOps[] = {destroy, {"get_toplevel","n",emptyTypes},
    {"get_popup","n?oo",emptyTypes}, {"set_window_geometry","iiii",emptyTypes},
    {"ack_configure","u",emptyTypes}};
constexpr Interface xdgSurface{"xdg_surface",1,5,surfaceOps,1,&configure};
constexpr Message topOps[] = {destroy, {"set_parent","?o",emptyTypes},
    {"set_title","s",emptyTypes}, {"set_app_id","s",emptyTypes},
    {"show_window_menu","ouii",emptyTypes}, {"move","ou",emptyTypes},
    {"resize","ouu",emptyTypes}, {"set_max_size","ii",emptyTypes}, {"set_min_size","ii",emptyTypes}};
constexpr Message topEvents[] = {{"configure","iia",emptyTypes}, {"close","",emptyTypes}};
constexpr Interface toplevel{"xdg_toplevel",1,9,topOps,2,topEvents};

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

constexpr Message inputOps[] = {destroy, {"get_text_input","no",emptyTypes}};
constexpr Interface inputManager{"zwp_text_input_manager_v3",1,2,inputOps,0,nullptr};
constexpr Message textOps[] = {destroy, {"enable","",emptyTypes}, {"disable","",emptyTypes},
    {"set_surrounding_text","sii",emptyTypes}, {"set_text_change_cause","u",emptyTypes},
    {"set_content_type","uu",emptyTypes}, {"set_cursor_rectangle","iiii",emptyTypes},
    {"commit","",emptyTypes}};
constexpr Message cursorManagerOps[] = {destroy, {"get_pointer","no",emptyTypes}};
constexpr Interface cursorManager{"wp_cursor_shape_manager_v1",1,2,cursorManagerOps,0,nullptr};
constexpr Message cursorOps[] = {destroy, {"set_shape","uu",emptyTypes}};
constexpr Interface cursorType{"wp_cursor_shape_device_v1",1,2,cursorOps,0,nullptr};

struct Api {
    void* lib{};
    Proxy* (*connect)(const char*){};
    void (*disconnect)(Proxy*){};
    int (*roundtrip)(Proxy*){};
    int (*dispatch)(Proxy*){};
    int (*flush)(Proxy*){};
    int (*fd)(Proxy*){};
    Proxy* (*marshal)(Proxy*, U, const Interface*, U, U, ...){};
    int (*listen)(Proxy*, Dispatcher, const void*, void*){};
    U (*version)(Proxy*){};
    void (*drop)(Proxy*){};
    const Interface *registry{}, *compositor{}, *surface{}, *shm{}, *pool{}, *buffer{},
                    *seat{}, *pointer{}, *keyboard{}, *dataManager{}, *device{}, *source{};

    ~Api() { if (lib) dlclose(lib); }
    bool init() {
        lib = dlopen("libwayland-client.so.0", RTLD_NOW | RTLD_LOCAL);
        return load(lib, {{"wl_display_connect",&connect}, {"wl_display_disconnect",&disconnect},
            {"wl_display_roundtrip",&roundtrip}, {"wl_display_dispatch",&dispatch},
            {"wl_display_flush",&flush}, {"wl_display_get_fd",&fd},
            {"wl_proxy_marshal_flags",&marshal}, {"wl_proxy_add_dispatcher",&listen},
            {"wl_proxy_get_version",&version}, {"wl_proxy_destroy",&drop},
            {"wl_registry_interface",&registry}, {"wl_compositor_interface",&compositor},
            {"wl_surface_interface",&surface}, {"wl_shm_interface",&shm},
            {"wl_shm_pool_interface",&pool}, {"wl_buffer_interface",&buffer},
            {"wl_seat_interface",&seat}, {"wl_pointer_interface",&pointer},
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

std::string readSelection(int fd) {
    std::string result;
    pollfd p{fd, POLLIN, 0};
    auto end = std::chrono::steady_clock::now() + std::chrono::seconds(1);
    while (std::chrono::steady_clock::now() < end && poll(&p, 1, 250) > 0) {
        char bytes[8192];
        auto n = read(fd, bytes, sizeof bytes);
        if (n == 0) return result;
        if (n < 0 || result.size() + n > 16 * 1024 * 1024) break;
        result.append(bytes, n);
    }
    return {};
}

class WaylandWindow final : public detail::HeadlessWindow {
    Api api;
    // libwayland checks incoming object arguments against the loaded core
    // interface. Keep this metadata alive as long as the text input proxy.
    const Message textEvents[6] = {
        {"enter","o",&api.surface}, {"leave","o",&api.surface},
        {"preedit_string","?sii",emptyTypes}, {"commit_string","?s",emptyTypes},
        {"delete_surrounding_text","uu",emptyTypes}, {"done","u",emptyTypes}};
    const Interface textType{"zwp_text_input_v3",1,8,textOps,6,textEvents};
    Keyboard keys;
    Proxy *display{}, *registry{}, *compositor{}, *shm{}, *wm{}, *surface{}, *xdg{}, *top{};
    Proxy *fractionMgr{}, *fraction{}, *views{}, *view{}, *activationMgr{}, *decorMgr{}, *decor{};
    Proxy *seat{}, *pointer{}, *keyboard{}, *inputMgr{}, *input{}, *cursorMgr{}, *cursor{};
    Proxy *dataMgr{}, *device{}, *source{}, *selection{};
    std::map<Proxy*, std::string> offers;
    std::map<Proxy*, std::function<void(std::string)>> tokens;
    struct Transfer {
        EventLoop::FdWatchId watch;
        std::string bytes;
        std::size_t offset{};
    };
    std::map<int, Transfer> transfers;
    EventLoop::FdWatchId watch{}, writable{};
    Buffer buffers[2];
    std::vector<std::uint8_t> pending;
    U serial{}, enterSerial{}, nextWidth{}, nextHeight{}, scrollSource_{};
    float x{}, y{}, scrollX_{}, scrollY_{};
    bool configured{}, editing{}, mapped{};
    std::optional<ImePreeditEvent> preedit;
    std::string committed;

    using Handler = void (WaylandWindow::*)(Proxy*, Arg*);
    template<Handler... handlers>
    void listen(Proxy* object) {
        if (!object) return;
        api.listen(object, [](const void* data, void* target, U op, const Message*, Arg* args) {
            static constexpr Handler table[] = {handlers...};
            auto& self = *static_cast<WaylandWindow*>(const_cast<void*>(data));
            if (op < std::size(table) && table[op])
                (self.*table[op])(static_cast<Proxy*>(target), args);
            return 0;
        }, this, nullptr);
    }

    void global(Proxy*, Arg* args) {
        struct Binding { const Interface* type; Proxy** slot; U version = 1; };
        const Binding bindings[] = {
            {api.compositor,&compositor,4}, {api.shm,&shm}, {&shell,&wm},
            {&fractionalManager,&fractionMgr}, {&viewporter,&views}, {&activation,&activationMgr},
            {&decoManager,&decorMgr}, {api.seat,&seat,5}, {&inputManager,&inputMgr},
            {api.dataManager,&dataMgr}, {&cursorManager,&cursorMgr}};
        for (auto [type, slot, maxVersion] : bindings) {
            if (*slot || std::strcmp(type->name, args[1].s) != 0) continue;
            U version = std::min(args[2].u, maxVersion);
            *slot = api.marshal(registry, 0, type, version, 0, args[0].u, type->name, version, nullptr);
            break;
        }
    }

    void pong(Proxy* object, Arg* args) { api.send(object, 3, args[0].u); }
    void sizeHint(Proxy*, Arg* args) {
        nextWidth = args[0].i > 0 ? U(args[0].i) : logicalWidth();
        nextHeight = args[1].i > 0 ? U(args[1].i) : logicalHeight();
    }
    void updateSize(U w, U h, float factor) {
        if (view) api.send(view, 2, int(w), int(h));
        if (w == logicalWidth() && h == logicalHeight() && factor == scale()) return;
        pending.clear();
        injectEvent(ResizeEvent{w, h, 0, 0, factor});
        requestFrame();
    }
    void acknowledge(Proxy*, Arg* args) {
        api.send(xdg, 4, args[0].u);
        configured = true;
        if (nextWidth && nextHeight) updateSize(nextWidth, nextHeight, scale());
        if (config_.visible) submitPending();
    }
    void preferredScale(Proxy*, Arg* args) {
        if (args[0].u) updateSize(logicalWidth(), logicalHeight(), args[0].u / 120.f);
    }
    void closing(Proxy*, Arg*) { close(); }
    void tokenDone(Proxy* token, Arg* args) {
        auto node = tokens.extract(token);
        api.release(token, 4);
        if (node.empty()) return;
        loop_->post([fn = std::move(node.mapped()), value = std::string(args[0].s)] { fn(value); });
    }

    void capabilities(Proxy*, Arg* args) {
        if (!(args[0].u & 1)) {
            api.release(cursor);
            releaseInput(pointer, 1);
        } else if (!pointer) {
            pointer = api.make(seat, 0, api.pointer);
            listen<&WaylandWindow::enter, &WaylandWindow::leave, &WaylandWindow::motion,
                   &WaylandWindow::button, &WaylandWindow::axis, &WaylandWindow::pointerFrame,
                   &WaylandWindow::axisSource, nullptr, nullptr>(pointer);
            if (pointer) cursor = api.make(cursorMgr, 1, &cursorType, pointer);
        }
        if (!(args[0].u & 2)) releaseInput(keyboard, 0);
        else if (!keyboard) {
            keyboard = api.make(seat, 1, api.keyboard);
            listen<&WaylandWindow::keymap, &WaylandWindow::focus, &WaylandWindow::unfocus,
                   &WaylandWindow::key, &WaylandWindow::modifiers, nullptr>(keyboard);
        }
    }
    void releaseInput(Proxy*& p, U op) {
        if (p && api.version(p) >= 3) api.release(p, op);
        else api.forget(p);
    }
    void position(Arg* coords) {
        x = coords[0].i / 256.f;
        y = coords[1].i / 256.f;
        injectEvent(PointerMoveEvent{x, y, keys.mods});
    }
    void enter(Proxy*, Arg* args) {
        enterSerial = args[0].u;
        setCursor(cursor_);
        position(args + 2);
    }
    void leave(Proxy*, Arg*) {
        enterSerial = 0;
        injectEvent(PointerMoveEvent{-1e9f, -1e9f, keys.mods});
    }
    void motion(Proxy*, Arg* args) { position(args + 1); }
    void button(Proxy*, Arg* args) {
        serial = args[0].u;
        constexpr MouseButton buttons[]{MouseButton::Left, MouseButton::Right, MouseButton::Middle};
        U index = args[2].u - 0x110;
        if (index < std::size(buttons))
            injectEvent(PointerButtonEvent{x, y, buttons[index], args[3].u != 0, keys.mods});
    }
    void axis(Proxy*, Arg* args) {
        const float delta = args[2].i / 256.f;
        if (api.version(pointer) < 5) {
            const float scaled = delta * 3.f;
            injectEvent(ScrollEvent{x, y, args[1].u ? scaled : 0, args[1].u ? 0 : scaled, keys.mods});
            return;
        }
        if (args[1].u) scrollX_ += delta;
        else scrollY_ += delta;
    }
    void axisSource(Proxy*, Arg* args) { scrollSource_ = args[0].u; }
    void pointerFrame(Proxy*, Arg*) {
        if (scrollX_ == 0.f && scrollY_ == 0.f) return;
        const float mult = scrollSource_ == 0 ? 3.f : 1.f;
        injectEvent(ScrollEvent{x, y, scrollX_ * mult, scrollY_ * mult, keys.mods});
        scrollX_ = scrollY_ = 0.f;
        scrollSource_ = 0;
    }
    void keymap(Proxy*, Arg* args) {
        keys.keymap(args[1].fd, args[0].u == 1 ? args[2].u : 0);
        ::close(args[1].fd);
    }
    void focus(Proxy*, Arg* args) {
        serial = args[0].u;
        injectEvent(FocusEvent{true});
    }
    void unfocus(Proxy*, Arg*) {
        keys.mods = 0;
        injectEvent(FocusEvent{false});
    }
    void key(Proxy*, Arg* args) {
        serial = args[0].u;
        injectEvent(keys.key(args[2].u, args[3].u != 0));
    }
    void modifiers(Proxy*, Arg* args) {
        keys.modifiers(args[1].u, args[2].u, args[3].u, args[4].u);
    }
    void textEnter(Proxy*, Arg*) {
        editing = true;
        api.send(input, 1);
        setImeCursorRect(ime_);
    }
    void textLeave(Proxy*, Arg*) {
        editing = false;
        committed.clear();
        preedit.reset();
        injectEvent(ImePreeditEvent{});
    }
    void textPreedit(Proxy*, Arg* args) {
        preedit = ImePreeditEvent{args[0].s ? args[0].s : "", U(std::max(0, args[1].i)),
                                  U(std::max(0, args[2].i))};
    }
    void textCommit(Proxy*, Arg* args) {
        if (args[0].s) committed += args[0].s;
    }
    void textDone(Proxy*, Arg*) {
        if (!committed.empty()) injectEvent(TextInputEvent{std::exchange(committed, {})});
        if (preedit) injectEvent(*preedit);
        preedit.reset();
    }

    static constexpr const char* mime = "text/plain;charset=utf-8";
    void offer(Proxy*, Arg* args) {
        offers.emplace(args[0].object, "");
        listen<&WaylandWindow::format>(args[0].object);
    }
    void format(Proxy* object, Arg* args) {
        std::string_view type(args[0].s);
        auto& chosen = offers[object];
        if (type == mime || (chosen.empty() && type == "text/plain")) chosen = type;
    }
    void discard(Proxy* object) {
        if (offers.erase(object)) api.release(object, 2);
    }
    void drag(Proxy*, Arg* args) { discard(args[4].object); }
    void selected(Proxy*, Arg* args) {
        discard(selection);
        selection = args[0].object;
        if (!source) clipboard_.clear();
    }
    void cancelled(Proxy* object, Arg*) {
        if (source == object) {
            api.release(source, 1);
            clipboard_.clear();
        }
    }
    void finishTransfer(int fd) {
        loop_->removeFdWatch(transfers.at(fd).watch);
        transfers.erase(fd);
        ::close(fd);
    }
    void writeTransfer(int fd) {
        auto& t = transfers.at(fd);
        auto n = pipeWrite(fd, std::string_view(t.bytes).substr(t.offset));
        if (n < 0 && (errno == EAGAIN || errno == EINTR)) return;
        if (n > 0) t.offset += n;
        if (n <= 0 || t.offset == t.bytes.size()) finishTransfer(fd);
    }
    void sendSelection(Proxy*, Arg* args) {
        int fd = args[1].fd;
        if (fcntl(fd, F_SETFL, O_NONBLOCK) < 0) return void(::close(fd));
        auto id = loop_->addFdWatch(fd, false, [this, fd] { writeTransfer(fd); });
        transfers.emplace(fd, Transfer{id, clipboard_});
        writeTransfer(fd);
    }

    void released(Proxy* object, Arg*) {
        for (auto& b : buffers) {
            if (object == b.proxy) b.busy = false;
        }
        submitPending();
    }
    void submitPending() {
        if (pending.empty() || !configured || !config_.visible) return;
        auto frame = std::move(pending);
        pending.clear();
        commitSoftwarePixels(frame, physicalWidth(), physicalHeight());
    }
    bool prepare(Buffer& buf, U w, U h) {
        if (buf.proxy && buf.width == w && buf.height == h) return true;
        if (!buf.allocate(api, shm, w, h)) return false;
        listen<&WaylandWindow::released>(buf.proxy);
        return true;
    }

    bool flush() {
        int result = api.flush(display);
        if (result < 0 && errno == EAGAIN) {
            if (!writable) writable = loop_->addFdWatch(api.fd(display), false, [this] { flush(); });
            return true;
        }
        if (writable) loop_->removeFdWatch(std::exchange(writable, 0));
        return result >= 0;
    }
    void dispatch() {
        if (api.dispatch(display) >= 0 && flush()) return;
        loop_->removeFdWatch(std::exchange(watch, 0));
        close();
    }
    void setupInput() {
        if (!seat) return;
        listen<&WaylandWindow::capabilities, nullptr>(seat);
        input = api.make(inputMgr, 1, &textType, seat);
        listen<&WaylandWindow::textEnter, &WaylandWindow::textLeave, &WaylandWindow::textPreedit,
               &WaylandWindow::textCommit, nullptr, &WaylandWindow::textDone>(input);
        device = api.make(dataMgr, 1, api.device, seat);
        listen<&WaylandWindow::offer, &WaylandWindow::drag, nullptr, nullptr,
               nullptr, &WaylandWindow::selected>(device);
    }
    void setupRemap() {
        api.send(top, 2, config_.title.c_str());
        api.send(top, 3, config_.appId.c_str());
        if (config_.resizable) api.send(top, 8, int(config_.minWidth), int(config_.minHeight));
        else {
            api.send(top, 7, int(logicalWidth()), int(logicalHeight()));
            api.send(top, 8, int(logicalWidth()), int(logicalHeight()));
        }
    }
    void setupRole() {
        setupRemap();
        decor = api.make(decorMgr, 1, &decoration, top);
        api.send(decor, 1, config_.decorated ? 2u : 1u);
        view = api.make(views, 1, &viewport, surface);
        if (view) {
            fraction = api.make(fractionMgr, 1, &fractional, surface);
            listen<&WaylandWindow::preferredScale>(fraction);
            api.send(view, 2, int(logicalWidth()), int(logicalHeight()));
        } else {
            updateSize(logicalWidth(), logicalHeight(), 1);
        }
    }
    bool connect() {
        if (!api.init()) return false;
        display = api.connect(nullptr);
        if (!display) return false;
        registry = api.marshal(display, 1, api.registry, 1, 0, nullptr);
        listen<&WaylandWindow::global, nullptr>(registry);
        return registry && api.roundtrip(display) >= 0 && compositor && shm && wm;
    }
    void cleanupInput() {
        while (!transfers.empty()) finishTransfer(transfers.begin()->first);
        while (!offers.empty()) discard(offers.begin()->first);
        api.release(source, 1);
        api.forget(device);
        api.release(input);
        api.release(cursor);
        api.forget(pointer);
        api.forget(keyboard);
        api.forget(seat);
    }

public:
    WaylandWindow(const WindowConfig& c, EventLoop& loop) : HeadlessWindow(c, &loop) {}
    ~WaylandWindow() override {
        detachLifetime();
        if (watch) loop_->removeFdWatch(watch);
        if (writable) loop_->removeFdWatch(writable);
        if (!display) return;
        cleanupInput();
        for (auto& [proxy, fn] : tokens) api.drop(proxy);
        for (auto& buf : buffers) buf.reset(api);
        for (auto p : {decor, fraction, view, top, xdg, surface, cursorMgr, inputMgr,
                       decorMgr, activationMgr, fractionMgr, views, wm, dataMgr, shm, compositor, registry})
            if (p) api.drop(p);
        api.disconnect(display);
    }

    bool init() {
        if (!connect()) return false;
        listen<&WaylandWindow::pong>(wm);
        surface = api.make(compositor, 0, api.surface);
        if (!surface) return false;
        xdg = api.make(wm, 2, &xdgSurface, surface);
        top = api.make(xdg, 1, &toplevel);
        if (!top) return false;
        listen<&WaylandWindow::acknowledge>(xdg);
        listen<&WaylandWindow::sizeHint, &WaylandWindow::closing>(top);
        setupRole();
        setupInput();
        api.send(surface, 6);
        while (!configured && !isClosed()) {
            if (api.dispatch(display) < 0) return false;
        }
        if (isClosed() || !flush()) return false;
        attach(SurfaceKind::Wayland, display, surface);
        watch = loop_->addFdWatch(api.fd(display), true, [this] { dispatch(); });
        requestFrame();
        return true;
    }

    void show() override {
        if (!configured && !isClosed()) {
            setupRemap();
            api.send(surface, 6);
            flush();
        }
        HeadlessWindow::show();
        submitPending();
    }
    void hide() override {
        HeadlessWindow::hide();
        pending.clear();
        if (!mapped) return;
        api.send(surface, 1, nullptr, 0, 0);
        api.send(surface, 6);
        mapped = configured = false;
        flush();
    }
    void setTitle(std::string_view title) override {
        HeadlessWindow::setTitle(title);
        api.send(top, 2, config_.title.c_str());
        flush();
    }
    void setCursor(CursorShape shape) override {
        cursor_ = shape;
        constexpr U shapes[]{1, 4, 9, 16, 17, 26, 27};
        if (!cursor || !enterSerial || U(shape) >= std::size(shapes)) return;
        api.send(cursor, 1, enterSerial, shapes[U(shape)]);
        flush();
    }
    void setImeCursorRect(gfx::RectF rect) override {
        ime_ = rect;
        if (!editing) return;
        api.send(input, 6, int(rect.x), int(rect.y), int(rect.width), int(rect.height));
        api.send(input, 7);
        flush();
    }
    void activate(std::string_view token) override {
        if (token.empty()) return;
        api.send(activationMgr, 2, std::string(token).c_str(), surface);
        flush();
    }
    void requestActivationToken(std::string_view id, std::function<void(std::string)> cb) override {
        if (!cb) return;
        auto token = api.make(activationMgr, 1, &tokenType);
        if (!token) return cb({});
        tokens.emplace(token, std::move(cb));
        listen<&WaylandWindow::tokenDone>(token);
        if (serial && seat) api.send(token, 0, serial, seat);
        if (!id.empty()) api.send(token, 1, std::string(id).c_str());
        api.send(token, 2, surface);
        api.send(token, 3);
        flush();
    }
    void setClipboardText(std::string_view text) override {
        clipboard_ = text;
        if (!device || !serial) return;
        api.release(source, 1);
        source = api.make(dataMgr, 0, api.source);
        listen<nullptr, &WaylandWindow::sendSelection, &WaylandWindow::cancelled>(source);
        api.send(source, 0, mime);
        api.send(source, 0, "text/plain");
        api.send(device, 1, source, serial);
        flush();
    }
    std::string clipboardText() const override {
        if (source || !selection) return clipboard_;
        auto it = offers.find(selection);
        if (it == offers.end() || it->second.empty()) return {};
        int fds[2];
        if (pipe2(fds, O_CLOEXEC) != 0) return {};
        api.marshal(selection, 1, nullptr, api.version(selection), 0, it->second.c_str(), fds[1]);
        ::close(fds[1]);
        api.flush(display);
        auto result = readSelection(fds[0]);
        ::close(fds[0]);
        return result;
    }

    bool commitSoftwarePixels(std::span<const std::uint8_t> bytes, U w, U h) override {
        if (!validFrame(bytes, w, h)) return false;
        for (auto& buffer : buffers) {
            if (buffer.busy || !configured || !config_.visible) continue;
            if (!prepare(buffer, w, h)) return false;
            std::memcpy(buffer.bytes, bytes.data(), bytes.size());
            buffer.busy = mapped = true;
            api.send(surface, 1, buffer.proxy, 0, 0);
            api.send(surface, 2, 0, 0, int(logicalWidth()), int(logicalHeight()));
            api.send(surface, 6);
            return flush();
        }
        // Never overwrite an in-flight buffer. Coalesce frames until release.
        pending.assign(bytes.begin(), bytes.end());
        return true;
    }
};
} // namespace

std::unique_ptr<Window> createXcb(const WindowConfig&, EventLoop&);

std::unique_ptr<Window> Window::createNative(const WindowConfig& config, EventLoop& loop) {
    auto* wayland = std::getenv("WAYLAND_DISPLAY");
    auto* x11 = std::getenv("DISPLAY");
    if (wayland && *wayland) {
        auto window = std::make_unique<WaylandWindow>(config, loop);
        if (window->init()) return window;
        return {};
    }
    if (x11 && *x11) return createXcb(config, loop);
    return {};
}
} // namespace nuski::window
#endif
