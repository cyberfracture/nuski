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

void appendPixmap(V& result, const gfx::Image& icon) {
    if (icon.pixels.empty())
        return;
    auto bytes = V::array("y");
    bytes.items.reserve(icon.pixels.size());
    for (std::size_t i = 0; i < icon.pixels.size(); i += 4)
        for (auto channel : {3, 0, 1, 2})
            bytes.items.push_back(V::number('y', icon.pixels[i + channel]));
    result.items.push_back(V::structure({V::integer(static_cast<int>(icon.width)),
                                        V::integer(static_cast<int>(icon.height)), std::move(bytes)}));
}

V pixmap(const std::vector<gfx::Image>& icons) {
    auto result = V::array("(iiay)");
    for (const auto& icon : icons)
        appendPixmap(result, icon);
    return result;
}

std::vector<gfx::Image> effectiveIcons(const TrayOptions& options) {
    if (!options.icons.empty())
        return options.icons;
    return {options.icon};
}

bool hasPixels(const std::vector<gfx::Image>& icons) {
    for (const auto& icon : icons)
        if (!icon.pixels.empty())
            return true;
    return false;
}

V itemProperties(const TrayOptions& options) {
    const auto icons = effectiveIcons(options);
    const auto packed = pixmap(icons);
    auto iconName = hasPixels(icons) ? std::string{} : options.iconName;
    return V::array("{sv}", {
        V::entry("Category", V::text("ApplicationStatus")),
        V::entry("Id", V::text(options.title)), V::entry("Title", V::text(options.title)),
        V::entry("Status", V::text("Active")), V::entry("WindowId", V::number('u', 0)),
        V::entry("IconName", V::text(iconName)), V::entry("IconPixmap", packed),
        V::entry("IconThemePath", V::text("")),
        V::entry("ToolTip", V::structure({V::text(iconName), packed,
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

Values menuItemFields(std::string_view label) {
    return {V::entry("label", V::text(std::string(label))),
            V::entry("type", V::text("standard")),
            V::entry("enabled", V::boolean(true)),
            V::entry("visible", V::boolean(true))};
}

Values menuRootFields() {
    return {V::entry("children-display", V::text("submenu"))};
}

std::size_t menuActionIndex(const MenuModel& model, std::int32_t id) {
    const auto index = static_cast<long long>(id) - static_cast<long long>(model.firstId);
    if (index < 0 || static_cast<std::size_t>(index) >= model.actions.size())
        return std::string::npos;
    return static_cast<std::size_t>(index);
}

Message layout(const Message& m, const MenuModel& model) {
    Values children;
    auto next = model.firstId;
    for (const auto& action : model.actions) {
        auto id = static_cast<std::int32_t>(next++);
        auto node = menuNode(id, menuItemFields(action.label));
        if (m.body[0].asInt() == id)
            return m.reply({V::number('u', model.revision), std::move(node)});
        children.push_back(V::variant(std::move(node)));
    }
    if (m.body[0].asInt() != 0)
        return error(m, "InvalidArgs");
    auto root = menuNode(0, menuRootFields(), std::move(children));
    return m.reply({V::number('u', model.revision), std::move(root)});
}

bool propertyRequested(const V& names, std::string_view key) {
    if (names.items.empty())
        return true;
    for (const auto& name : names.items)
        if (name.string == key)
            return true;
    return false;
}

Values filterMenuFields(Values fields, const V& names) {
    Values result;
    for (auto& field : fields)
        if (propertyRequested(names, field.items[0].string))
            result.push_back(std::move(field));
    return result;
}

Values menuFieldsForId(const MenuModel& model, std::int32_t id, bool& known) {
    known = true;
    if (id == 0)
        return menuRootFields();
    const auto index = menuActionIndex(model, id);
    if (index == std::string::npos) {
        known = false;
        return {};
    }
    return menuItemFields(model.actions[index].label);
}

void appendGroupRow(const MenuModel& model, std::int32_t id, const V& names, Values& rows) {
    bool known{};
    auto fields = menuFieldsForId(model, id, known);
    if (!known)
        return;
    rows.push_back(V::structure({V::integer(id), V::array("{sv}", filterMenuFields(std::move(fields), names))}));
}

Message groupProperties(const Message& m, const MenuModel& model) {
    const auto& ids = m.body[0];
    const auto& names = m.body[1];
    Values rows;
    if (ids.items.empty()) {
        appendGroupRow(model, 0, names, rows);
        for (std::size_t i = 0; i < model.actions.size(); ++i)
            appendGroupRow(model, static_cast<std::int32_t>(model.firstId + i), names, rows);
    } else {
        for (const auto& id : ids.items)
            appendGroupRow(model, id.asInt(), names, rows);
    }
    return m.reply({V::array("(ia{sv})", std::move(rows))});
}

Message menuProperty(const Message& m, const MenuModel& model) {
    bool known{};
    auto fields = menuFieldsForId(model, m.body[0].asInt(), known);
    if (!known)
        return error(m, "InvalidArgs");
    for (auto& field : fields)
        if (field.items[0].string == m.body[1].string)
            return m.reply({std::move(field.items[1])});
    return error(m, "UnknownProperty");
}

constexpr std::string_view itemIntrospection = R"xml(<node>
  <interface name="org.kde.StatusNotifierItem">
    <property name="Category" type="s" access="read"/>
    <property name="Id" type="s" access="read"/>
    <property name="Title" type="s" access="read"/>
    <property name="Status" type="s" access="read"/>
    <property name="WindowId" type="u" access="read"/>
    <property name="IconName" type="s" access="read"/>
    <property name="IconPixmap" type="a(iiay)" access="read"/>
    <property name="IconThemePath" type="s" access="read"/>
    <property name="ToolTip" type="(sa(iiay)ss)" access="read"/>
    <property name="ItemIsMenu" type="b" access="read"/>
    <property name="Menu" type="o" access="read"/>
    <method name="Activate"><arg type="i" direction="in"/><arg type="i" direction="in"/></method>
    <method name="SecondaryActivate"><arg type="i" direction="in"/><arg type="i" direction="in"/></method>
    <method name="ContextMenu"><arg type="i" direction="in"/><arg type="i" direction="in"/></method>
    <method name="Scroll"><arg type="i" direction="in"/><arg type="s" direction="in"/></method>
    <signal name="NewIcon"/><signal name="NewTitle"/><signal name="NewToolTip"/>
  </interface>
  <interface name="org.freedesktop.DBus.Properties">
    <method name="Get"><arg type="s" direction="in"/><arg type="s" direction="in"/><arg type="v" direction="out"/></method>
    <method name="GetAll"><arg type="s" direction="in"/><arg type="a{sv}" direction="out"/></method>
  </interface>
  <interface name="org.freedesktop.DBus.Introspectable">
    <method name="Introspect"><arg type="s" direction="out"/></method>
  </interface>
</node>)xml";

constexpr std::string_view menuIntrospection = R"xml(<node>
  <interface name="com.canonical.dbusmenu">
    <property name="Version" type="u" access="read"/>
    <property name="Status" type="s" access="read"/>
    <property name="TextDirection" type="s" access="read"/>
    <method name="GetLayout"><arg type="i" direction="in"/><arg type="i" direction="in"/><arg type="as" direction="in"/><arg type="u" direction="out"/><arg type="(ia{sv}av)" direction="out"/></method>
    <method name="GetGroupProperties"><arg type="ai" direction="in"/><arg type="as" direction="in"/><arg type="a(ia{sv})" direction="out"/></method>
    <method name="GetProperty"><arg type="i" direction="in"/><arg type="s" direction="in"/><arg type="v" direction="out"/></method>
    <method name="Event"><arg type="i" direction="in"/><arg type="s" direction="in"/><arg type="v" direction="in"/><arg type="u" direction="in"/></method>
    <method name="EventGroup"><arg type="a(isvu)" direction="in"/><arg type="ai" direction="out"/></method>
    <method name="AboutToShow"><arg type="i" direction="in"/><arg type="b" direction="out"/></method>
    <signal name="LayoutUpdated"><arg type="u"/><arg type="i"/></signal>
  </interface>
  <interface name="org.freedesktop.DBus.Properties">
    <method name="Get"><arg type="s" direction="in"/><arg type="s" direction="in"/><arg type="v" direction="out"/></method>
    <method name="GetAll"><arg type="s" direction="in"/><arg type="a{sv}" direction="out"/></method>
  </interface>
  <interface name="org.freedesktop.DBus.Introspectable">
    <method name="Introspect"><arg type="s" direction="out"/></method>
  </interface>
</node>)xml";

Message introspect(const Message& m, std::string_view xml) {
    if (!m.signature().empty())
        return error(m);
    return m.reply({V::text(std::string(xml))});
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

    void menuPropertiesMethod(const Message& m) {
        auto props = V::array("{sv}", {V::entry("Version", V::number('u', 3)),
                                       V::entry("Status", V::text("normal")),
                                       V::entry("TextDirection", V::text("ltr"))});
        reply(m, getProperties(m, props, menu));
    }

    bool menuQueryMethod(const Message& m) {
        if (m.member == "GetLayout" && m.signature() == "iias") {
            reply(m, layout(m, model));
            return true;
        }
        if (m.member == "GetGroupProperties" && m.signature() == "aias") {
            reply(m, groupProperties(m, model));
            return true;
        }
        if (m.member != "GetProperty" || m.signature() != "is")
            return false;
        reply(m, menuProperty(m, model));
        return true;
    }

    bool menuEventMethod(const Message& m) {
        if (m.member == "EventGroup" && m.signature() == "a(isvu)") {
            menuEventGroup(m);
            return true;
        }
        if (m.member == "AboutToShow") {
            reply(m, m.reply({V::boolean(false)}));
            return true;
        }
        if (m.member != "Event" || m.signature() != "isvu")
            return false;
        menuEvent(m);
        return true;
    }

    void menuMethod(const Message& m) {
        if (m.interface == "org.freedesktop.DBus.Introspectable" && m.member == "Introspect")
            return reply(m, introspect(m, menuIntrospection));
        if (m.interface == properties)
            return menuPropertiesMethod(m);
        if (m.interface != menu)
            return reply(m, error(m));
        if (menuQueryMethod(m) || menuEventMethod(m))
            return;
        reply(m, error(m));
    }

    void dispatchMenuEvent(const Values& event) {
        if (event.size() < 2)
            return;
        const auto index = menuActionIndex(model, event[0].asInt());
        if (event[1].string == "clicked" && index != std::string::npos)
            icon.menuActionTriggered.emit(model.actions[index].id);
    }

    void menuEvent(const Message& m) {
        reply(m, m.reply());
        dispatchMenuEvent(m.body);
    }

    void menuEventGroup(const Message& m) {
        for (const auto& event : m.body[0].items)
            dispatchMenuEvent(event.items);
        reply(m, m.reply({V::array("i")}));
    }

    void itemMethod(const Message& m) {
        const bool activation = m.member == "Activate" || m.member == "SecondaryActivate";
        if (m.interface != item)
            return reply(m, error(m));
        if (m.member == "ContextMenu" && m.signature() == "ii")
            return reply(m, m.reply());
        if (m.member == "Scroll" && m.signature() == "is")
            return reply(m, m.reply());
        if (!activation || m.signature() != "ii")
            return reply(m, error(m));
        reply(m, m.reply());
        icon.activated.emit();
    }

    void method(const Message& m) {
        if (m.path == menuPath)
            return menuMethod(m);
        if (m.path != itemPath)
            return reply(m, error(m, "UnknownObject"));
        if (m.interface == "org.freedesktop.DBus.Introspectable" && m.member == "Introspect")
            return reply(m, introspect(m, itemIntrospection));
        if (m.interface == properties)
            return reply(m, getProperties(m, fields, item));
        itemMethod(m);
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

std::vector<gfx::Image> validIcons(std::vector<gfx::Image> icons) {
    std::vector<gfx::Image> result;
    for (auto& icon : icons)
        if (validIcon(icon))
            result.push_back(std::move(icon));
    return result;
}

TrayOptions validated(TrayOptions options) {
    if (!validIcon(options.icon))
        options.icon = {};
    options.icons = validIcons(std::move(options.icons));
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
    setIcons({std::move(image)});
}

void SystemTrayIcon::setIcons(std::vector<gfx::Image> images) {
    images = validIcons(std::move(images));
    const auto packed = pixmap(images);
    auto name = V::text(hasPixels(images) ? std::string{} : impl_->fallbackName);
    impl_->property("IconName") = name;
    impl_->property("IconPixmap") = packed;
    auto& tooltip = impl_->property("ToolTip").items;
    tooltip[0] = std::move(name);
    tooltip[1] = std::move(packed);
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
