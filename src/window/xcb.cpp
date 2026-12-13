#if defined(__linux__) || defined(__FreeBSD__) || defined(__OpenBSD__)
#define NUSKI_WINDOW_BASE_ONLY
#include "headless.cpp"

#include <cstdlib>
#include <cstring>
#include <dlfcn.h>

namespace nuski::window {
KeyEvent evdevKey(std::uint32_t, bool, std::uint8_t);
namespace {
using Byte = std::uint8_t;
using Word = std::uint16_t;
using Id = std::uint32_t;
using Coord = std::int16_t;

// Core XCB ABI. No xcb-util or Xlib dependency.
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
struct AtomReply { Byte response, pad; Word sequence; Id length, atom; };
struct Event {
    Byte type, detail;
    Word sequence;
    Id time, root, window, child;
    Coord rootX, rootY, x, y;
    Word state;
};
struct Configure {
    Byte type, pad;
    Word sequence;
    Id event, window, above;
    Coord x, y;
    Word width, height;
};
struct ClientMessage {
    Byte type, format;
    Word sequence;
    Id window, atom, data[5];
};
static_assert(sizeof(Screen) == 40 && offsetof(Event, state) == 28 && sizeof(ClientMessage) == 32);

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
    Cookie (*map)(Connection*, Id){};
    Cookie (*unmap)(Connection*, Id){};
    Cookie (*property)(Connection*, Byte, Id, Id, Id, Byte, Id, const void*){};
    Cookie (*intern)(Connection*, Byte, Word, const char*){};
    AtomReply* (*reply)(Connection*, Cookie, void**){};
    Cookie (*put)(Connection*, Byte, Id, Id, Word, Word, Coord, Coord, Byte, Byte, Id, const Byte*){};
    void* (*poll)(Connection*){};
    void* (*check)(Connection*, Cookie){};
    int (*flush)(Connection*){};

    ~Api() { if (lib) dlclose(lib); }
    bool init() {
        lib = dlopen("libxcb.so.1", RTLD_NOW | RTLD_LOCAL);
        if (!lib) return false;
        struct Entry { const char* name; void* address; };
        const Entry symbols[] = {
            {"xcb_connect",&connect}, {"xcb_disconnect",&disconnect},
            {"xcb_connection_has_error",&error}, {"xcb_get_file_descriptor",&fd},
            {"xcb_get_setup",&setup}, {"xcb_setup_roots_iterator",&roots},
            {"xcb_screen_next",&next}, {"xcb_generate_id",&generate},
            {"xcb_create_window_checked",&create}, {"xcb_create_gc_checked",&gc},
            {"xcb_map_window",&map}, {"xcb_unmap_window",&unmap},
            {"xcb_change_property",&property}, {"xcb_intern_atom",&intern},
            {"xcb_intern_atom_reply",&reply}, {"xcb_put_image",&put},
            {"xcb_poll_for_event",&poll}, {"xcb_request_check",&check}, {"xcb_flush",&flush}};
        for (auto [name, slot] : symbols) {
            auto symbol = dlsym(lib, name);
            if (!symbol) return false;
            std::memcpy(slot, &symbol, sizeof symbol);
        }
        return true;
    }
};

class XcbWindow final : public detail::HeadlessWindow {
    Api api;
    Connection* conn{};
    EventLoop::FdWatchId watch{};
    Id id{}, gc{}, protocols{}, deletion{}, titleAtom{}, utf8{};
    Byte depth{};

    Id atom(const char* name) {
        auto reply = api.reply(conn, api.intern(conn, 0, Word(std::strlen(name)), name), nullptr);
        if (!reply) return 0;
        auto value = reply->atom;
        std::free(reply);
        return value;
    }
    bool checked(Cookie cookie) {
        void* error = api.check(conn, cookie);
        if (!error) return true;
        std::free(error);
        return false;
    }
    bool create(Screen& screen) {
        id = api.generate(conn);
        gc = api.generate(conn);
        depth = screen.depth;
        if (depth != 24 && depth != 32) return false;
        constexpr Id events = 0xf | (1 << 5) | (1 << 6) | (1 << 15) | (1 << 17) | (1 << 21);
        if (!checked(api.create(conn, depth, id, screen.root, 0, 0, physicalWidth(), physicalHeight(),
                                0, 1, screen.visual, 1 << 11, &events))) return false;
        return checked(api.gc(conn, gc, id, 0, nullptr));
    }
    static Byte modifiers(Word state) {
        return Byte((state & 1) | ((state & 12) >> 1) | ((state & 64) >> 3));
    }
    void pointer(const Event& e, int type) {
        float x = e.x / scale(), y = e.y / scale();
        auto mods = modifiers(e.state);
        if (type == 6) return injectEvent(PointerMoveEvent{x,y,mods});
        constexpr MouseButton buttons[]{MouseButton::None, MouseButton::Left,
                                        MouseButton::Middle, MouseButton::Right};
        if (e.detail < 4) return injectEvent(PointerButtonEvent{x,y,buttons[e.detail],type == 4,mods});
        if (type != 4 || e.detail > 7) return;
        float delta = e.detail % 2 ? 48.f : -48.f;
        injectEvent(ScrollEvent{x,y,e.detail >= 6 ? delta : 0,e.detail < 6 ? delta : 0,mods});
    }
    void configure(const Configure& e) {
        if (e.width == physicalWidth() && e.height == physicalHeight()) return;
        injectEvent(ResizeEvent{detail::pixels(e.width, 1 / scale()), detail::pixels(e.height, 1 / scale()),
                                e.width, e.height, scale()});
        requestFrame();
    }
    void client(const ClientMessage& e) {
        if (e.format == 32 && e.atom == protocols && e.data[0] == deletion) close();
    }
    void input(const Event& e, int type) {
        if (type == 2 || type == 3) injectEvent(evdevKey(e.detail - 8, type == 2, modifiers(e.state)));
        else if (type >= 4 && type <= 6) pointer(e, type);
        else if (type == 8) injectEvent(PointerMoveEvent{-1e9f, -1e9f, modifiers(e.state)});
        else if (type == 9 || type == 10) injectEvent(FocusEvent{type == 9});
    }
    void process(void* data) {
        int type = *static_cast<Byte*>(data) & 127;
        if (type <= 10) input(*static_cast<Event*>(data), type);
        else if (type == 12) requestFrame();
        else if (type == 22) configure(*static_cast<Configure*>(data));
        else if (type == 33) client(*static_cast<ClientMessage*>(data));
    }
    void drain() {
        while (auto* data = api.poll(conn)) {
            process(data);
            std::free(data);
        }
        if (api.error(conn)) {
            loop_->removeFdWatch(std::exchange(watch, 0));
            close();
        }
    }
    bool connect() {
        int screen = 0;
        if (!api.init()) return false;
        conn = api.connect(nullptr, &screen);
        if (!conn || api.error(conn)) return false;
        auto roots = api.roots(api.setup(conn));
        while (roots.remaining && screen-- > 0) api.next(&roots);
        return roots.remaining && create(*roots.screen);
    }
public:
    XcbWindow(const WindowConfig& c, EventLoop& loop) : HeadlessWindow(c, &loop) {}
    ~XcbWindow() override {
        detachLifetime();
        if (watch) loop_->removeFdWatch(watch);
        if (conn) api.disconnect(conn);
    }
    bool init() {
        if (!physicalWidth() || !physicalHeight() || physicalWidth() > 32767 || physicalHeight() > 32767)
            return false;
        if (!connect()) return false;
        protocols = atom("WM_PROTOCOLS");
        deletion = atom("WM_DELETE_WINDOW");
        titleAtom = atom("_NET_WM_NAME");
        utf8 = atom("UTF8_STRING");
        if (!protocols || !deletion) return false;
        api.property(conn, 0, id, protocols, 4, 32, 1, &deletion);
        setTitle(config_.title);
        attach(SurfaceKind::Xcb, conn, nullptr, id);
        watch = loop_->addFdWatch(api.fd(conn), true, [this] { drain(); });
        if (config_.visible) show();
        drain();
        return !isClosed();
    }
    void setTitle(std::string_view title) override {
        HeadlessWindow::setTitle(title);
        api.property(conn, 0, id, 39, 31, 8, config_.title.size(), config_.title.data());
        api.property(conn, 0, id, titleAtom, utf8, 8, config_.title.size(), config_.title.data());
        api.flush(conn);
    }
    void show() override {
        if (isClosed()) return;
        api.map(conn, id);
        api.flush(conn);
        HeadlessWindow::show();
    }
    void hide() override {
        HeadlessWindow::hide();
        api.unmap(conn, id);
        api.flush(conn);
    }
    bool commitSoftwarePixels(std::span<const Byte> bytes, unsigned w, unsigned h) override {
        if (!validFrame(bytes, w, h) || w > 32767 || h > 32767) return false;
        // Leave room for the PutImage header within the core request limit.
        unsigned stride = w * 4, rows = (65535 * 4 - 24) / stride;
        for (unsigned y = 0; y < h; y += rows) {
            unsigned count = std::min(rows, h - y);
            api.put(conn, 2, id, gc, w, count, 0, y, 0, depth, count * stride, bytes.data() + y * stride);
        }
        return api.flush(conn) > 0;
    }
};
} // namespace

std::unique_ptr<Window> createXcb(const WindowConfig& config, EventLoop& loop) {
    auto window = std::make_unique<XcbWindow>(config, loop);
    if (window->init()) return window;
    return {};
}
} // namespace nuski::window
#endif
