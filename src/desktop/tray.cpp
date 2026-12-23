// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/desktop/tray.h>
#include <utility>
#ifdef __linux__
#include <nuski/core/unicode_norm.h>
#include <nuski/desktop/dbus_session.h>
#include <stdexcept>
#elif defined(_WIN32)
#define NOMINMAX
#include <windows.h>
#include <shellapi.h>
#include <algorithm>
#endif

#ifndef __APPLE__
namespace nuski::desktop {
#ifdef __linux__
using namespace core::dbus;
namespace {
constexpr auto watcher = "org.kde.StatusNotifierWatcher";
constexpr auto item = "org.kde.StatusNotifierItem";
constexpr auto itemPath = "/StatusNotifierItem";
constexpr auto menu = "com.canonical.dbusmenu";
constexpr auto menuPath = "/Menu";
constexpr auto properties = "org.freedesktop.DBus.Properties";
using V = Value;
using Values = std::vector<Value>;

bool validText(std::string_view text) {
    return text.size() < maxMessageSize && text.find('\0') == text.npos && core::isValidUtf8(text);
}

V pixmap(const gfx::Image& icon) {
    auto result = V::array("(iiay)");
    if (icon.pixels.empty())
        return result;
    auto bytes = V::array("y");
    bytes.items.reserve(icon.pixels.size());
    for (std::size_t i = 0; i < icon.pixels.size(); i += 4)
        for (auto channel : {3, 0, 1, 2})
            bytes.items.push_back(V::number('y', icon.pixels[i + channel]));
    result.items.push_back(V::structure({V::integer(static_cast<int>(icon.width)),
                                        V::integer(static_cast<int>(icon.height)), std::move(bytes)}));
    return result;
}

V itemProperties(const TrayOptions& options) {
    auto iconName = options.icon.pixels.empty() ? options.iconName : std::string{};
    return V::array("{sv}", {
        V::entry("Category", V::text("ApplicationStatus")),
        V::entry("Id", V::text(options.title)), V::entry("Title", V::text(options.title)),
        V::entry("Status", V::text("Active")), V::entry("WindowId", V::number('u', 0)),
        V::entry("IconName", V::text(iconName)), V::entry("IconPixmap", pixmap(options.icon)),
        V::entry("ToolTip", V::structure({V::text(iconName), V::array("(iiay)"),
                                         V::text(options.title), V::text("")})),
        V::entry("ItemIsMenu", V::boolean(false)),
        V::entry("Menu", V::text(options.menu.empty() ? "/NO_DBUSMENU" : menuPath, 'o'))});
}

Message error(const Message& request, const char* reason = "UnknownMethod") {
    auto reply = request.reply();
    reply.type = Type::Error;
    reply.error = std::string("org.freedesktop.DBus.Error.") + reason;
    return reply;
}

Message getProperties(const Message& m, const V& dict, std::string_view interface) {
    if (m.body.empty() || (!m.body[0].string.empty() && m.body[0].string != interface))
        return error(m, "UnknownInterface");
    if (m.member == "GetAll" && m.signature() == "s")
        return m.reply({dict});
    if (m.member != "Get" || m.signature() != "ss")
        return error(m);
    for (auto& entry : dict.items)
        if (entry.items[0].string == m.body[1].string)
            return m.reply({entry.items[1]});
    return error(m, "UnknownProperty");
}

V menuNode(int id, Values fields, Values children = {}) {
    return V::structure({V::integer(id), V::array("{sv}", std::move(fields)),
                         V::array("v", std::move(children))});
}

struct MenuModel {
    std::vector<TrayAction> actions;
    std::uint32_t revision{1};
    std::uint32_t firstId{1};
};

Message layout(const Message& m, const MenuModel& model) {
    Values children;
    auto next = model.firstId;
    for (const auto& action : model.actions) {
        auto id = static_cast<std::int32_t>(next++);
        auto node = menuNode(id, {V::entry("label", V::text(action.label))});
        if (m.body[0].asInt() == id)
            return m.reply({V::number('u', model.revision), std::move(node)});
        children.push_back(V::variant(std::move(node)));
    }
    if (m.body[0].asInt() != 0)
        return error(m, "InvalidArgs");
    auto root = menuNode(0, {V::entry("children-display", V::text("submenu"))}, std::move(children));
    return m.reply({V::number('u', model.revision), std::move(root)});
}
} // namespace

struct SystemTrayIcon::Impl : WeakAnchor {
    SystemTrayIcon& icon;
    // The watcher unregisters the item when this dedicated connection closes.
    std::unique_ptr<DbusSession> session;
    V fields;
    std::string fallbackName;
    bool customTooltip{};
    MenuModel model;
    ScopedConnection signals, calls;
    std::uint64_t generation{};
    bool registered{};

    Impl(std::unique_ptr<DbusSession> bus, SystemTrayIcon& icon, TrayOptions options)
        : icon(icon), session(std::move(bus)), fields(itemProperties(options)),
          fallbackName(std::move(options.iconName)), model{std::move(options.menu)} {
        if (!session)
            return;
        signals = session->signalReceived.connect(WeakRef(*this), &Impl::changed);
        calls = session->methodReceived.connect(WeakRef(*this), &Impl::method);
        if (!session->watchName(watcher))
            return;
        auto query = Message::call("org.freedesktop.DBus", "/org/freedesktop/DBus",
                                   "org.freedesktop.DBus", "GetNameOwner", {V::text(watcher)});
        session->call(std::move(query), [weak = WeakRef(*this)](const Message& m) {
            if (m.type == Type::Return && m.signature() == "s")
                weak.invoke([&](Impl& self) {
                    if (!self.generation)
                        self.registerItem(m.body[0].string);
                });
        });
    }

    bool available() const { return registered && session->ready(); }

    V& property(std::string_view name) {
        for (auto& entry : fields.items)
            if (entry.items[0].string == name)
                return entry.items[1].items[0];
        throw std::logic_error("Missing StatusNotifierItem property");
    }

    void emitSignal(const char* path, const char* interface, const char* member, Values args = {}) {
        if (!session)
            return;
        auto signal = Message::call("", path, interface, member, std::move(args));
        signal.type = Type::Signal;
        session->send(std::move(signal));
    }

    void updateMenu(std::vector<TrayAction> actions) {
        bool changedPath = actions.empty() != model.actions.empty();
        // A late click on an obsolete layout must not activate a different action.
        model.firstId += static_cast<std::uint32_t>(model.actions.size());
        model.actions = std::move(actions);
        auto& path = property("Menu");
        path = V::text(model.actions.empty() ? "/NO_DBUSMENU" : menuPath, 'o');
        emitSignal(menuPath, menu, "LayoutUpdated", {V::number('u', ++model.revision), V::integer(0)});
        if (changedPath)
            emitSignal(itemPath, properties, "PropertiesChanged",
                       {V::text(item), V::array("{sv}", {V::entry("Menu", path)}), V::array("s")});
    }

    void changed(const Message& m) {
        if (!DbusSession::isNameOwnerChanged(m, watcher))
            return;
        ++generation;
        registered = false;
        if (!m.body[2].string.empty())
            registerItem(m.body[2].string);
    }

    void registerItem(const std::string& owner) {
        auto request = Message::call(owner, "/StatusNotifierWatcher", watcher,
                                     "RegisterStatusNotifierItem", {V::text(itemPath)});
        session->call(std::move(request), [weak = WeakRef(*this), owner, epoch = generation](const Message& m) {
            weak.invoke([&](Impl& self) {
                if (self.generation == epoch && m.sender == owner)
                    self.registered = m.type == Type::Return;
            });
        });
    }

    void reply(const Message& m, Message result) {
        if (!(m.flags & 1))
            session->send(std::move(result));
    }

    void menuMethod(const Message& m) {
        if (m.interface == properties) {
            auto props = V::array("{sv}", {V::entry("Version", V::number('u', 3)),
                                           V::entry("Status", V::text("normal")),
                                           V::entry("TextDirection", V::text("ltr"))});
            return reply(m, getProperties(m, props, menu));
        }
        if (m.interface != menu)
            return reply(m, error(m));
        if (m.member == "GetLayout" && m.signature() == "iias")
            return reply(m, layout(m, model));
        if (m.member == "AboutToShow")
            return reply(m, m.reply({V::boolean(false)}));
        if (m.member != "Event" || m.signature() != "isvu")
            return reply(m, error(m));
        menuEvent(m);
    }

    void menuEvent(const Message& m) {
        reply(m, m.reply());
        auto id = m.body[0].bits;
        auto index = id - model.firstId;
        if (m.body[1].string == "clicked" && index < model.actions.size())
            icon.menuActionTriggered.emit(model.actions[index].id);
    }

    void method(const Message& m) {
        if (m.path == menuPath)
            return menuMethod(m);
        if (m.path != itemPath)
            return reply(m, error(m, "UnknownObject"));
        if (m.interface == properties)
            return reply(m, getProperties(m, fields, item));
        if (m.interface != item || m.signature() != "ii")
            return reply(m, error(m));
        if (m.member != "Activate" && m.member != "SecondaryActivate")
            return reply(m, error(m));
        reply(m, m.reply());
        icon.activated.emit();
    }
};
#elif defined(_WIN32)
namespace {
std::wstring wide(const std::string& text) {
    std::wstring result(text.size() + 1, L'\0');
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.c_str(), -1,
                                result.data(), static_cast<int>(result.size()));
    result.resize(n ? n - 1 : 0);
    return result;
}

HICON makeIcon(const gfx::Image& image) {
    if (image.pixels.empty())
        return nullptr;
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = static_cast<LONG>(image.width);
    info.bmiHeader.biHeight = -static_cast<LONG>(image.height);
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    void* data{};
    ICONINFO icon{};
    icon.fIcon = TRUE;
    icon.hbmColor = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &data, nullptr, 0);
    if (!icon.hbmColor)
        return nullptr;
    auto bytes = static_cast<std::uint8_t*>(data);
    for (std::size_t i = 0; i < image.pixels.size(); i += 4) {
        auto alpha = image.pixels[i + 3];
        for (unsigned c = 0; c < 3; ++c)
            bytes[i + c] = static_cast<std::uint8_t>(image.pixels[i + 2 - c] * alpha / 255);
        bytes[i + 3] = alpha;
    }
    const auto maskStride = ((image.width + 15u) / 16u) * 2u;
    std::vector<std::uint8_t> maskBits(maskStride * image.height, 0);
    icon.hbmMask = CreateBitmap(static_cast<int>(image.width), static_cast<int>(image.height),
                                1, 1, maskBits.data());
    auto result = CreateIconIndirect(&icon);
    DeleteObject(icon.hbmMask);
    DeleteObject(icon.hbmColor);
    return result;
}
} // namespace

struct SystemTrayIcon::Impl {
    SystemTrayIcon& icon;
    std::vector<TrayAction> actions;
    NOTIFYICONDATAW data{};
    HICON custom{};
    bool registered{};
    static constexpr UINT callback = WM_APP + 1;

    Impl(EventLoop&, SystemTrayIcon& icon, TrayOptions options)
        : icon(icon), actions(std::move(options.menu)) {
        data.cbSize = sizeof data;
        data.hWnd = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE,
                                    nullptr, GetModuleHandleW(nullptr), nullptr);
        if (!data.hWnd)
            return;
        SetWindowLongPtrW(data.hWnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
        SetWindowLongPtrW(data.hWnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&procedure));
        data.uID = 1;
        data.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
        data.uCallbackMessage = callback;
        custom = makeIcon(options.icon);
        data.hIcon = custom ? custom : LoadIconW(nullptr, MAKEINTRESOURCEW(32512));
        auto title = wide(options.title);
        std::copy_n(title.begin(), std::min(title.size(), std::size(data.szTip) - 1), data.szTip);
        registered = Shell_NotifyIconW(NIM_ADD, &data) != FALSE;
    }

    ~Impl() {
        if (registered)
            Shell_NotifyIconW(NIM_DELETE, &data);
        if (data.hWnd)
            DestroyWindow(data.hWnd);
        if (custom)
            DestroyIcon(custom);
    }
    bool available() const { return registered; }

    void popup() {
        HMENU popupMenu = CreatePopupMenu();
        if (!popupMenu)
            return;
        UINT id{};
        for (const auto& action : actions)
            AppendMenuW(popupMenu, MF_STRING, ++id, wide(action.label).c_str());
        POINT p{};
        GetCursorPos(&p);
        SetForegroundWindow(data.hWnd);
        auto selected = static_cast<UINT>(TrackPopupMenu(popupMenu, TPM_RETURNCMD | TPM_RIGHTBUTTON,
                                                         p.x, p.y, 0, data.hWnd, nullptr));
        PostMessageW(data.hWnd, WM_NULL, 0, 0);
        DestroyMenu(popupMenu);
        if (selected && selected <= actions.size())
            icon.menuActionTriggered.emit(actions[selected - 1].id);
    }

    static LRESULT CALLBACK procedure(HWND window, UINT msg, WPARAM w, LPARAM l) {
        if (msg != callback)
            return DefWindowProcW(window, msg, w, l);
        auto self = reinterpret_cast<Impl*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (l == WM_LBUTTONUP)
            self->icon.activated.emit();
        else if (l == WM_RBUTTONUP && !self->actions.empty())
            self->popup();
        return 0;
    }
};
#else
struct SystemTrayIcon::Impl {
    Impl(EventLoop&, SystemTrayIcon&, TrayOptions) {}
    bool available() const { return false; }
};
#endif

namespace {
bool validIcon(const gfx::Image& image) {
    return image.width <= 128 && image.height <= 128 && image.pixels.size() == image.width * image.height * 4;
}

TrayOptions validated(TrayOptions options) {
    if (!validIcon(options.icon))
        options.icon = {};
    return options;
}
} // namespace

#ifdef __linux__
SystemTrayIcon::SystemTrayIcon(EventLoop& loop, TrayOptions options)
    : SystemTrayIcon(std::make_unique<DbusSession>(loop), std::move(options)) {}

SystemTrayIcon::SystemTrayIcon(std::unique_ptr<DbusSession> bus, TrayOptions options)
    : impl_(std::make_unique<Impl>(std::move(bus), *this, validated(std::move(options)))) {}

void SystemTrayIcon::setIcon(gfx::Image image) {
    if (!validIcon(image))
        return;
    auto name = V::text(image.pixels.empty() ? impl_->fallbackName : std::string{});
    impl_->property("IconName") = name;
    impl_->property("IconPixmap") = pixmap(image);
    impl_->property("ToolTip").items[0] = std::move(name);
    impl_->emitSignal(itemPath, item, "NewIcon");
}

void SystemTrayIcon::setTitle(std::string title) {
    if (!validText(title))
        return;
    impl_->property("Title") = V::text(title);
    if (!impl_->customTooltip)
        impl_->property("ToolTip").items[2] = V::text(std::move(title));
    impl_->emitSignal(itemPath, item, "NewTitle");
    if (!impl_->customTooltip)
        impl_->emitSignal(itemPath, item, "NewToolTip");
}

void SystemTrayIcon::setTooltip(std::string title, std::string body) {
    if (!validText(title) || !validText(body))
        return;
    auto& tooltip = impl_->property("ToolTip").items;
    tooltip[2] = V::text(std::move(title));
    tooltip[3] = V::text(std::move(body));
    impl_->customTooltip = true;
    impl_->emitSignal(itemPath, item, "NewToolTip");
}

void SystemTrayIcon::setMenu(std::vector<TrayAction> actions) {
    for (const auto& action : actions)
        if (!validText(action.label))
            return;
    impl_->updateMenu(std::move(actions));
}
#else
SystemTrayIcon::SystemTrayIcon(EventLoop& loop, TrayOptions options)
    : impl_(std::make_unique<Impl>(loop, *this, validated(std::move(options)))) {}
#endif
SystemTrayIcon::~SystemTrayIcon() = default;
bool SystemTrayIcon::isAvailable() const noexcept { return impl_->available(); }
} // namespace nuski::desktop
#endif
