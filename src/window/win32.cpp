#ifdef _WIN32
#define NOMINMAX
#define NUSKI_WINDOW_BASE_ONLY
#include "headless.cpp"

#include <windows.h>
#include <windowsx.h>
#include <dwmapi.h>
#include <imm.h>
#include <objbase.h>
#include <shellapi.h>
#include <shobjidl.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <cwchar>
#include <memory>
#include <mutex>
#include <optional>
#include <utility>

namespace nuski::window {
namespace {
constexpr UINT_PTR kModalTimerId = 1;
constexpr UINT kModalTimerIntervalMs = 16;
constexpr UINT kMaxDropPaths = 4096u;
constexpr DWORD kDwmUseImmersiveDarkMode = 20;
constexpr DWORD kDwmUseImmersiveDarkModeLegacy = 19;

std::wstring wide(std::string_view text) {
    int n = MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0);
    std::wstring out(n, 0);
    if (n) MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), out.data(), n);
    return out;
}
std::string utf8(std::wstring_view text) {
    int n = WideCharToMultiByte(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0, nullptr, nullptr);
    std::string out(n, 0);
    if (n) WideCharToMultiByte(CP_UTF8, 0, text.data(), int(text.size()), out.data(), n, nullptr, nullptr);
    return out;
}

Key keyName(WPARAM code) {
    static constexpr auto keys = [] {
        std::array<Key, 256> table{};
        for (unsigned i = 0; i < 26; ++i) table['A' + i] = Key(unsigned(Key::A) + i);
        for (unsigned i = 0; i < 10; ++i) table['0' + i] = Key(unsigned(Key::Digit0) + i);
        for (unsigned i = 0; i < 12; ++i) table[VK_F1 + i] = Key(unsigned(Key::F1) + i);
        table[VK_ESCAPE] = Key::Escape;
        table[VK_RETURN] = Key::Return;
        table[VK_TAB] = Key::Tab;
        table[VK_BACK] = Key::Backspace;
        table[VK_DELETE] = Key::Delete;
        table[VK_SPACE] = Key::Space;
        table[VK_LEFT] = Key::Left;
        table[VK_RIGHT] = Key::Right;
        table[VK_UP] = Key::Up;
        table[VK_DOWN] = Key::Down;
        table[VK_HOME] = Key::Home;
        table[VK_END] = Key::End;
        table[VK_PRIOR] = Key::PageUp;
        table[VK_NEXT] = Key::PageDown;
        return table;
    }();
    return code < keys.size() ? keys[code] : Key::Unknown;
}

std::uint8_t modifiers() {
    constexpr int keys[]{VK_SHIFT, VK_CONTROL, VK_MENU, VK_LWIN};
    std::uint8_t mods{};
    for (unsigned i = 0; i < 4; ++i)
        if (GetKeyState(keys[i]) < 0) mods |= 1u << i;
    return mods;
}

std::wstring composition(HIMC context, DWORD kind) {
    LONG length = ImmGetCompositionStringW(context, kind, nullptr, 0);
    if (length <= 0) return {};
    std::wstring result(length / sizeof(wchar_t), 0);
    ImmGetCompositionStringW(context, kind, result.data(), DWORD(result.size() * sizeof(wchar_t)));
    return result;
}

void pumpMessages() {
    MSG msg{};
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}

struct WinWakeState {
    HANDLE wakeEvent{};
    WakeCoalescer coalescer;
    std::mutex mutex;
    bool closed{false};

    WinWakeState() : wakeEvent(CreateEventW(nullptr, FALSE, FALSE, nullptr)) {}
    ~WinWakeState() { close(); }
    WinWakeState(const WinWakeState&) = delete;
    WinWakeState& operator=(const WinWakeState&) = delete;

    void wake() noexcept {
        if (!coalescer.request()) return;
        std::lock_guard<std::mutex> lock(mutex);
        if (!closed && wakeEvent) SetEvent(wakeEvent);
    }

    HANDLE eventHandle() noexcept {
        std::lock_guard<std::mutex> lock(mutex);
        return closed ? nullptr : wakeEvent;
    }

    void close() noexcept {
        HANDLE handle{};
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (closed) return;
            closed = true;
            handle = std::exchange(wakeEvent, nullptr);
        }
        if (handle) CloseHandle(handle);
    }
};

void win32WaitHook(WinWakeState& state, int timeoutMs, std::function<bool()> hasPending) {
    pumpMessages();
    state.coalescer.consume();
    if (hasPending() || timeoutMs == 0) return;
    const DWORD waitMs = timeoutMs < 0 ? INFINITE : DWORD(timeoutMs);
    if (HANDLE wakeEvent = state.eventHandle()) {
        MsgWaitForMultipleObjectsEx(1, &wakeEvent, waitMs, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
    } else {
        MsgWaitForMultipleObjectsEx(0, nullptr, waitMs, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
    }
    state.coalescer.consume();
    pumpMessages();
}

struct WinSession {
    nuski::EventLoop& loop;
    std::shared_ptr<WinWakeState> wake = std::make_shared<WinWakeState>();

    explicit WinSession(nuski::EventLoop& owner) : loop(owner) {}
    bool init() {
        loop.setWaitHook(
            [state = wake](int timeoutMs, std::function<bool()> hasPending) {
                win32WaitHook(*state, timeoutMs, std::move(hasPending));
            },
            [state = wake] { state->wake(); });
        return true;
    }
    ~WinSession() {
        loop.setWaitHook({}, {});
        wake->close();
    }
};

void applyDarkTitlebar(HWND hwnd, bool dark) {
    if (!hwnd) return;
    const BOOL enabled = dark ? TRUE : FALSE;
    if (FAILED(DwmSetWindowAttribute(hwnd, kDwmUseImmersiveDarkMode, &enabled, sizeof(enabled)))) {
        DwmSetWindowAttribute(hwnd, kDwmUseImmersiveDarkModeLegacy, &enabled, sizeof(enabled));
    }
}

struct DropGuard {
    HDROP handle{};
    ~DropGuard() {
        if (handle) DragFinish(handle);
    }
    DropGuard(const DropGuard&) = delete;
    DropGuard& operator=(const DropGuard&) = delete;
};

template<class T>
struct ComRelease {
    T* ptr{};
    ComRelease() = default;
    explicit ComRelease(T* p) noexcept : ptr(p) {}
    ~ComRelease() { reset(); }
    ComRelease(const ComRelease&) = delete;
    ComRelease& operator=(const ComRelease&) = delete;
    void reset() noexcept {
        if (ptr) {
            ptr->Release();
            ptr = nullptr;
        }
    }
    T** put() noexcept {
        reset();
        return &ptr;
    }
    T* operator->() const noexcept { return ptr; }
    explicit operator bool() const noexcept { return ptr != nullptr; }
};

struct CoTaskMemGuard {
    PWSTR ptr{};
    CoTaskMemGuard() = default;
    ~CoTaskMemGuard() {
        if (ptr) CoTaskMemFree(ptr);
    }
    CoTaskMemGuard(const CoTaskMemGuard&) = delete;
    CoTaskMemGuard& operator=(const CoTaskMemGuard&) = delete;
};

struct CoInitGuard {
    bool shouldUninit{};
    bool ready{};

    CoInitGuard() noexcept {
        const HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        if (hr == S_OK || hr == S_FALSE) {
            shouldUninit = true;
            ready = true;
        } else if (hr == RPC_E_CHANGED_MODE) {
            ready = true;
        }
    }
    ~CoInitGuard() {
        if (shouldUninit) CoUninitialize();
    }
    CoInitGuard(const CoInitGuard&) = delete;
    CoInitGuard& operator=(const CoInitGuard&) = delete;
};

HWND ownerHwnd(const Window* parent) noexcept {
    if (!parent || parent->surfaceHandle().kind != SurfaceKind::Win32) return nullptr;
    return static_cast<HWND>(parent->surfaceHandle().surface);
}

std::optional<std::string> shellItemPath(IShellItem* item) {
    if (!item) return std::nullopt;
    CoTaskMemGuard raw;
    if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &raw.ptr)) || !raw.ptr) return std::nullopt;
    return utf8(raw.ptr);
}

std::wstring winFilterGlob(std::string_view ext) {
    if (ext.empty()) return {};
    if (ext.find('*') != std::string_view::npos) return wide(ext);
    if (ext.front() == '.') return L"*" + wide(ext);
    return L"*." + wide(ext);
}

std::wstring joinWinPatterns(const std::vector<std::string>& extensions) {
    std::wstring joined;
    for (const auto& ext : extensions) {
        auto glob = winFilterGlob(ext);
        if (glob.empty()) continue;
        if (!joined.empty()) joined.push_back(L';');
        joined += glob;
    }
    return joined;
}

void applyDialogFilters(IFileDialog* dialog, const std::vector<FileFilter>& filters) {
    std::vector<std::pair<std::wstring, std::wstring>> owned;
    owned.reserve(filters.size());
    for (const auto& filter : filters) {
        auto spec = joinWinPatterns(filter.extensions);
        if (spec.empty()) continue;
        auto name = filter.name.empty() ? spec : wide(filter.name);
        owned.emplace_back(std::move(name), std::move(spec));
    }
    if (owned.empty()) return;
    std::vector<COMDLG_FILTERSPEC> specs;
    specs.reserve(owned.size());
    for (const auto& [name, spec] : owned) specs.push_back({name.c_str(), spec.c_str()});
    dialog->SetFileTypes(UINT(specs.size()), specs.data());
}

void setDialogFolder(IFileDialog* dialog, std::string_view initialDir) {
    if (initialDir.empty()) return;
    std::wstring path = wide(initialDir);
    std::replace(path.begin(), path.end(), L'/', L'\\');
    ComRelease<IShellItem> folder;
    if (SUCCEEDED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(folder.put())))) {
        dialog->SetFolder(folder.ptr);
    }
}

void configureFileDialog(IFileDialog* dialog, const FileDialogOptions& opts,
                         DWORD extraFlags, bool withFilters, bool withDefaultName) {
    DWORD flags{};
    if (SUCCEEDED(dialog->GetOptions(&flags))) {
        dialog->SetOptions(flags | FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR | extraFlags);
    }
    if (!opts.title.empty()) dialog->SetTitle(wide(opts.title).c_str());
    setDialogFolder(dialog, opts.initialDir);
    if (withDefaultName && !opts.defaultName.empty()) {
        dialog->SetFileName(wide(opts.defaultName).c_str());
    }
    if (withFilters) applyDialogFilters(dialog, opts.filters);
}

std::vector<std::string> collectMultiResults(IFileOpenDialog* dialog) {
    ComRelease<IShellItemArray> items;
    if (FAILED(dialog->GetResults(items.put())) || !items) return {};
    DWORD count{};
    if (FAILED(items->GetCount(&count))) return {};
    std::vector<std::string> paths;
    paths.reserve(count);
    for (DWORD i = 0; i < count; ++i) {
        ComRelease<IShellItem> item;
        if (FAILED(items->GetItemAt(i, item.put()))) continue;
        if (auto path = shellItemPath(item.ptr)) paths.push_back(std::move(*path));
    }
    return paths;
}

bool blitDamaged(HDC dc, const std::uint8_t* data, const BITMAPINFO& info,
                 unsigned w, unsigned h, std::span<const gfx::RectF> damage) {
    if (damage.empty()) {
        return SetDIBitsToDevice(dc, 0, 0, w, h, 0, 0, 0, h, data, &info, DIB_RGB_COLORS) == int(h);
    }
    bool ok = true;
    for (const auto& rect : damage) {
        const auto r = detail::clampDamage(rect, w, h);
        if (r.empty()) continue;
        const int ySrc = int(h - (r.y + r.height));
        const int rows = SetDIBitsToDevice(dc, int(r.x), int(r.y), r.width, r.height,
                                           int(r.x), ySrc, 0, h, data, &info, DIB_RGB_COLORS);
        ok = ok && (rows == int(r.height));
    }
    return ok;
}

class WinWindow final : public detail::HeadlessWindow {
    HWND hwnd{}, owner{};
    HCURSOR cursor{};
    wchar_t surrogate{};
    std::shared_ptr<WinSession> session_;
    bool trackingMouse_{};
    bool fullscreen_{};
    bool inSizeMove_{};
    bool inMenuLoop_{};
    bool modalTimerActive_{};
    DWORD savedStyle_{};
    WINDOWPLACEMENT savedPlacement_{sizeof(WINDOWPLACEMENT)};
    static constexpr wchar_t className[] = L"Nuski.Window";

    static LRESULT CALLBACK procedure(HWND h, UINT msg, WPARAM w, LPARAM l) {
        auto* self = reinterpret_cast<WinWindow*>(GetWindowLongPtrW(h, GWLP_USERDATA));
        if (msg == WM_NCCREATE) {
            self = static_cast<WinWindow*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
            self->hwnd = h;
            SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        if (msg == WM_NCDESTROY && self) {
            SetWindowLongPtrW(h, GWLP_USERDATA, 0);
            self->hwnd = nullptr;
            if (!self->isClosed()) self->close();
            self = nullptr;
        }
        if (self) return self->message(msg, w, l);
        return DefWindowProcW(h, msg, w, l);
    }

    void dimensions() {
        RECT area{};
        GetClientRect(hwnd, &area);
        unsigned w = area.right, h = area.bottom;
        if (!w || !h) return;
        float dpi = GetDpiForWindow(hwnd) / 96.f;
        injectEvent(ResizeEvent{detail::pixels(w, 1 / dpi), detail::pixels(h, 1 / dpi), w, h, dpi});
    }
    void ensureMouseTracking() {
        if (trackingMouse_) return;
        TRACKMOUSEEVENT tme{sizeof(TRACKMOUSEEVENT), TME_LEAVE, hwnd, 0};
        trackingMouse_ = TrackMouseEvent(&tme) != FALSE;
    }
    void mouseWheel(UINT msg, WPARAM w, POINT point) {
        ScreenToClient(hwnd, &point);
        float d = GET_WHEEL_DELTA_WPARAM(w) * (48.f / 120.f);
        injectEvent(ScrollEvent{point.x / scale(), point.y / scale(),
            msg == WM_MOUSEHWHEEL ? d : 0, msg == WM_MOUSEWHEEL ? -d : 0, modifiers()});
    }
    void mouse(UINT msg, WPARAM w, LPARAM l) {
        POINT point{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        if (msg == WM_MOUSEWHEEL || msg == WM_MOUSEHWHEEL) return mouseWheel(msg, w, point);
        float x = point.x / scale(), y = point.y / scale();
        if (msg == WM_MOUSEMOVE) {
            ensureMouseTracking();
            return injectEvent(PointerMoveEvent{x, y, modifiers()});
        }
        constexpr MouseButton buttons[]{MouseButton::Left, MouseButton::Right, MouseButton::Middle};
        unsigned n = msg - WM_LBUTTONDOWN;
        if (n >= 9) return;
        bool down = n % 3 != 1;
        if (down) SetCapture(hwnd);
        else ReleaseCapture();
        injectEvent(PointerButtonEvent{x, y, buttons[n / 3], down, modifiers(), std::uint8_t(n % 3 == 2 ? 2 : 1)});
    }
    void handleMouseLeave() {
        trackingMouse_ = false;
        injectEvent(PointerMoveEvent{-1e9f, -1e9f, modifiers()});
        injectPlatformEvent(PointerLeaveEvent{});
    }
    void handleSettingChange(LPARAM l) {
        if (!l) return;
        const auto* name = reinterpret_cast<const wchar_t*>(l);
        if (std::wcscmp(name, L"ImmersiveColorSet") != 0) return;
        const auto info = querySystemTheme();
        applyDarkTitlebar(hwnd, info.dark);
        injectPlatformEvent(ThemeChangedEvent{
            info.dark,
            SystemPalette{info.dark, info.windowBg, info.surfaceBg, info.text, info.muted, info.accent},
        });
    }
    void handleSize(WPARAM w) {
        if (w == SIZE_MINIMIZED) return emitWindowState({true, false, fullscreen_});
        if (w == SIZE_MAXIMIZED || w == SIZE_RESTORED)
            emitWindowState({false, w == SIZE_MAXIMIZED, fullscreen_});
        dimensions();
    }
    void syncModalTimer() {
        if (!hwnd) return;
        const bool needTimer = !isClosed() && (inSizeMove_ || inMenuLoop_);
        if (needTimer == modalTimerActive_) return;
        if (needTimer) {
            modalTimerActive_ = SetTimer(hwnd, kModalTimerId, kModalTimerIntervalMs, nullptr) != 0;
        } else {
            KillTimer(hwnd, kModalTimerId);
            modalTimerActive_ = false;
        }
    }
    bool handleModalLoop(UINT msg) {
        if (msg == WM_ENTERSIZEMOVE) inSizeMove_ = true;
        else if (msg == WM_EXITSIZEMOVE) inSizeMove_ = false;
        else if (msg == WM_ENTERMENULOOP) inMenuLoop_ = true;
        else if (msg == WM_EXITMENULOOP) inMenuLoop_ = false;
        else return false;
        syncModalTimer();
        return true;
    }
    void handleDropFiles(HDROP hDrop) {
        if (!hDrop) return;
        DropGuard guard{hDrop};
        POINT pt{};
        DragQueryPoint(hDrop, &pt);
        const float x = pt.x / scale();
        const float y = pt.y / scale();
        const UINT count = std::min<UINT>(DragQueryFileW(hDrop, 0xFFFFFFFFu, nullptr, 0), kMaxDropPaths);
        std::vector<std::string> paths;
        paths.reserve(count);
        for (UINT i = 0; i < count; ++i) {
            const UINT len = DragQueryFileW(hDrop, i, nullptr, 0);
            if (len == 0 || len >= 65536u) continue;
            std::wstring buf(len + 1, L'\0');
            const UINT copied = DragQueryFileW(hDrop, i, buf.data(), len + 1);
            if (copied > 0) paths.push_back(utf8(std::wstring_view(buf.data(), copied)));
        }
        if (!paths.empty()) injectPlatformEvent(FileDropEvent{x, y, std::move(paths)});
    }
    void handleDpiChanged(LPARAM l) {
        auto& r = *reinterpret_cast<RECT*>(l);
        SetWindowPos(hwnd, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        dimensions();
    }
    void handlePaint() {
        PAINTSTRUCT paint{};
        BeginPaint(hwnd, &paint);
        EndPaint(hwnd, &paint);
        HeadlessWindow::requestFrame();
    }
    LRESULT handleTimer(WPARAM w, LPARAM l) {
        if (w != kModalTimerId) return DefWindowProcW(hwnd, WM_TIMER, w, l);
        HeadlessWindow::requestFrame();
        return 0;
    }
    void character(wchar_t ch) {
        if (IS_HIGH_SURROGATE(ch)) {
            surrogate = ch;
            return;
        }
        std::wstring text;
        if (surrogate && IS_LOW_SURROGATE(ch)) text += surrogate;
        surrogate = 0;
        if (ch < 32 || ch == 127) return;
        text += ch;
        injectEvent(TextInputEvent{utf8(text)});
    }
    void ime(LPARAM flags) {
        auto context = ImmGetContext(hwnd);
        if (!context) return;
        if (flags & GCS_RESULTSTR) injectEvent(TextInputEvent{utf8(composition(context, GCS_RESULTSTR))});
        if (flags & GCS_COMPSTR) {
            auto text = composition(context, GCS_COMPSTR);
            auto pos = ImmGetCompositionStringW(context, GCS_CURSORPOS, nullptr, 0);
            auto offset = unsigned(utf8(text.substr(0, std::max(0L, pos))).size());
            injectEvent(ImePreeditEvent{utf8(text), offset, offset});
        }
        ImmReleaseContext(hwnd, context);
    }
    LRESULT platformInput(UINT msg, WPARAM w, LPARAM l) {
        if (handleModalLoop(msg)) return 0;
        if (msg == WM_DROPFILES) {
            handleDropFiles(reinterpret_cast<HDROP>(w));
            return 0;
        }
        if (msg == WM_MOUSELEAVE) {
            handleMouseLeave();
            return 0;
        }
        if (msg == WM_SETTINGCHANGE) {
            handleSettingChange(l);
            return 0;
        }
        return keys(msg, w, l);
    }
    LRESULT input(UINT msg, WPARAM w, LPARAM l) {
        if (msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST) mouse(msg, w, l);
        else if (msg == WM_CHAR) character(wchar_t(w));
        else if (msg == WM_IME_COMPOSITION) ime(l);
        else if (msg == WM_IME_ENDCOMPOSITION) injectEvent(ImePreeditEvent{});
        else if (msg == WM_SETFOCUS || msg == WM_KILLFOCUS) injectEvent(FocusEvent{msg == WM_SETFOCUS});
        else return platformInput(msg, w, l);
        return 0;
    }
    LRESULT keys(UINT msg, WPARAM w, LPARAM l) {
        if (msg == WM_KEYDOWN || msg == WM_KEYUP || msg == WM_SYSKEYDOWN || msg == WM_SYSKEYUP) {
            bool down = msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN;
            injectEvent(KeyEvent{keyName(w), unsigned((l >> 16) & 511), down,
                                 down && (l & (1L << 30)), modifiers(), {}});
        }
        return DefWindowProcW(hwnd, msg, w, l);
    }
    LRESULT message(UINT msg, WPARAM w, LPARAM l) {
        switch (msg) {
        case WM_CLOSE: close(); break;
        case WM_SIZE: handleSize(w); break;
        case WM_DPICHANGED: handleDpiChanged(l); break;
        case WM_PAINT: handlePaint(); break;
        case WM_TIMER: return handleTimer(w, l);
        case WM_SETCURSOR:
            if (LOWORD(l) != HTCLIENT) return DefWindowProcW(hwnd, msg, w, l);
            SetCursor(cursor);
            return TRUE;
        default: return input(msg, w, l);
        }
        return 0;
    }

public:
    WinWindow(const WindowConfig& c, EventLoop& loop) : HeadlessWindow(c, &loop) {}
    ~WinWindow() override {
        dismissChildren();
        detachLifetime();
        if (hwnd && IsWindow(hwnd)) {
            if (modalTimerActive_) KillTimer(hwnd, kModalTimerId);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            DestroyWindow(hwnd);
        }
    }
    static bool registerClass() {
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        auto instance = GetModuleHandleW(nullptr);
        WNDCLASSW wc{};
        wc.style = CS_DBLCLKS;
        wc.lpfnWndProc = procedure;
        wc.hInstance = instance;
        wc.lpszClassName = className;
        return RegisterClassW(&wc) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
    }
    std::unique_ptr<HeadlessWindow> makePopup(const WindowConfig& c, const PopupConfig& config,
                                              EventLoop& loop) const override {
        auto child = std::make_unique<WinWindow>(c, loop);
        child->owner = hwnd;
        if (!child->init(&config)) return {};
        return child;
    }
    bool popupOrigin(const PopupConfig& config, POINT& origin) {
        POINT client{};
        if (!ClientToScreen(owner, &client)) return false;
        MONITORINFO monitor{};
        monitor.cbSize = sizeof monitor;
        if (!GetMonitorInfoW(MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST), &monitor)) return false;
        const auto& area = monitor.rcWork;
        popupRect_ = detail::placePopup(config, {(area.left - client.x) / scale(),
                                                (area.top - client.y) / scale(),
                                                (area.right - area.left) / scale(),
                                                (area.bottom - area.top) / scale()});
        origin.x = client.x + std::lround(popupRect_->x * scale());
        origin.y = client.y + std::lround(popupRect_->y * scale());
        return true;
    }
    bool init(const PopupConfig* popup = nullptr) {
        static const bool registered = registerClass();
        if (!registered) return false;
        session_ = detail::sessionFor<WinSession>(*loop_);
        auto instance = GetModuleHandleW(nullptr);
        DWORD style = config_.decorated ? WS_OVERLAPPEDWINDOW : WS_POPUP;
        if (!config_.resizable) style &= ~(WS_THICKFRAME | WS_MAXIMIZEBOX);
        const DWORD extra = owner ? WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE : 0;
        const auto dpi = owner ? GetDpiForWindow(owner) : GetDpiForSystem();
        POINT origin{CW_USEDEFAULT, CW_USEDEFAULT};
        if (popup && !popupOrigin(*popup, origin)) return false;
        RECT r{0, 0, MulDiv(int(logicalWidth()), dpi, 96), MulDiv(int(logicalHeight()), dpi, 96)};
        AdjustWindowRectExForDpi(&r, style, FALSE, extra, dpi);
        if (!CreateWindowExW(extra, className, wide(config_.title).c_str(), style, origin.x,
            origin.y, r.right-r.left, r.bottom-r.top, owner, nullptr, instance, this)) return false;
        DragAcceptFiles(hwnd, TRUE);
        applyDarkTitlebar(hwnd, querySystemTheme().dark);
        dimensions();
        attach(SurfaceKind::Win32, instance, hwnd);
        setCursor(CursorShape::Default);
        if (config_.visible) show();
        return true;
    }
    void setTitle(std::string_view text) override { SetWindowTextW(hwnd, wide(text).c_str()); }
    void setCursor(CursorShape shape) override {
        constexpr WORD ids[]{32512,32649,32513,32649,32646,32644,32645};
        auto index = unsigned(shape);
        if (index < std::size(ids)) cursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(ids[index]));
        SetCursor(cursor);
    }
    void setImeCursorRect(gfx::RectF rect) override {
        auto context = ImmGetContext(hwnd);
        if (!context) return;
        COMPOSITIONFORM form{};
        form.dwStyle = CFS_POINT;
        form.ptCurrentPos = {LONG(rect.x * scale()), LONG(rect.bottom() * scale())};
        ImmSetCompositionWindow(context, &form);
        ImmReleaseContext(hwnd, context);
    }
    void show() override {
        if (isClosed()) return;
        config_.visible = true;
        ShowWindow(hwnd, owner ? SW_SHOWNOACTIVATE : SW_SHOW);
        requestFrame();
    }
    void hide() override {
        HeadlessWindow::hide();
        if (hwnd) ShowWindow(hwnd, SW_HIDE);
    }
    void requestFrame() override {
        if (!hwnd || isClosed()) return;
        InvalidateRect(hwnd, nullptr, FALSE);
    }
    void activate(std::string_view) override { SetForegroundWindow(hwnd); }
    void minimize() override {
        if (isClosed() || !hwnd) return;
        ShowWindow(hwnd, SW_MINIMIZE);
        HeadlessWindow::minimize();
    }
    void setMaximized(bool maximized) override {
        if (isClosed() || !hwnd) return;
        ShowWindow(hwnd, maximized ? SW_MAXIMIZE : SW_RESTORE);
        HeadlessWindow::setMaximized(maximized);
    }
    void setFullscreen(bool fullscreen) override {
        if (isClosed() || !hwnd || fullscreen == fullscreen_) return;
        fullscreen_ = fullscreen;
        if (fullscreen) {
            savedStyle_ = DWORD(GetWindowLongW(hwnd, GWL_STYLE));
            GetWindowPlacement(hwnd, &savedPlacement_);
            MONITORINFO mi{sizeof(MONITORINFO)};
            GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTOPRIMARY), &mi);
            SetWindowLongW(hwnd, GWL_STYLE, LONG(savedStyle_ & ~WS_OVERLAPPEDWINDOW));
            SetWindowPos(hwnd, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top,
                         mi.rcMonitor.right - mi.rcMonitor.left,
                         mi.rcMonitor.bottom - mi.rcMonitor.top,
                         SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
        } else {
            SetWindowLongW(hwnd, GWL_STYLE, LONG(savedStyle_));
            SetWindowPlacement(hwnd, &savedPlacement_);
            SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
        }
        HeadlessWindow::setFullscreen(fullscreen);
    }

    void setClipboardText(std::string_view text) override {
        if (!hwnd) return;
        auto value = wide(text);
        auto bytes = (value.size() + 1) * sizeof(wchar_t);
        if (!OpenClipboard(hwnd)) return;
        auto block = GlobalAlloc(GMEM_MOVEABLE, bytes);
        if (auto dest = GlobalLock(block)) {
            std::memcpy(dest, value.c_str(), bytes);
            GlobalUnlock(block);
            if (EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, block)) block = nullptr;
        }
        if (block) GlobalFree(block);
        CloseClipboard();
    }
    std::string clipboardText() const override {
        if (!hwnd || !OpenClipboard(hwnd)) return {};
        auto block = GetClipboardData(CF_UNICODETEXT);
        std::string text;
        if (auto src = static_cast<const wchar_t*>(GlobalLock(block))) {
            std::wstring_view view(src, GlobalSize(block) / sizeof(wchar_t));
            text = utf8(view.substr(0, view.find(L'\0')));
            GlobalUnlock(block);
        }
        CloseClipboard();
        return text;
    }
    bool commitSoftwarePixels(std::span<const std::uint8_t> bytes, unsigned w, unsigned h) override {
        return commitSoftwarePixels(bytes, w, h, {});
    }
    bool commitSoftwarePixels(std::span<const std::uint8_t> bytes, unsigned w, unsigned h,
                              std::span<const gfx::RectF> damage) override {
        if (!hwnd || !validFrame(bytes, w, h)) return false;
        BITMAPINFO info{};
        auto& header = info.bmiHeader;
        header.biSize = sizeof header;
        header.biWidth = LONG(w);
        header.biHeight = -LONG(h);
        header.biPlanes = 1;
        header.biBitCount = 32;
        auto dc = GetDC(hwnd);
        if (!dc) return false;
        const bool ok = blitDamaged(dc, bytes.data(), info, w, h, damage);
        ReleaseDC(hwnd, dc);
        return ok;
    }
};
} // namespace

std::unique_ptr<Window> Window::createNative(const WindowConfig& config, EventLoop& loop) {
    auto window = std::make_unique<WinWindow>(config, loop);
    if (window->init()) return window;
    return {};
}

std::vector<std::string> openFileDialog(const Window* parent, const FileDialogOptions& opts) {
    CoInitGuard com;
    if (!com.ready) return {};
    ComRelease<IFileOpenDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(dialog.put())))) {
        return {};
    }
    DWORD flags = FOS_PATHMUSTEXIST | FOS_FILEMUSTEXIST;
    if (opts.multiple) flags |= FOS_ALLOWMULTISELECT;
    configureFileDialog(dialog.ptr, opts, flags, true, true);
    if (FAILED(dialog->Show(ownerHwnd(parent)))) return {};
    if (opts.multiple) return collectMultiResults(dialog.ptr);
    ComRelease<IShellItem> item;
    if (FAILED(dialog->GetResult(item.put()))) return {};
    if (auto path = shellItemPath(item.ptr)) return {std::move(*path)};
    return {};
}

std::optional<std::string> saveFileDialog(const Window* parent, const FileDialogOptions& opts) {
    CoInitGuard com;
    if (!com.ready) return std::nullopt;
    ComRelease<IFileSaveDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(dialog.put())))) {
        return std::nullopt;
    }
    configureFileDialog(dialog.ptr, opts, FOS_OVERWRITEPROMPT | FOS_PATHMUSTEXIST, true, true);
    if (FAILED(dialog->Show(ownerHwnd(parent)))) return std::nullopt;
    ComRelease<IShellItem> item;
    if (FAILED(dialog->GetResult(item.put()))) return std::nullopt;
    return shellItemPath(item.ptr);
}

std::optional<std::string> selectFolderDialog(const Window* parent, const FileDialogOptions& opts) {
    CoInitGuard com;
    if (!com.ready) return std::nullopt;
    ComRelease<IFileOpenDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(dialog.put())))) {
        return std::nullopt;
    }
    configureFileDialog(dialog.ptr, opts, FOS_PICKFOLDERS | FOS_PATHMUSTEXIST, false, false);
    if (FAILED(dialog->Show(ownerHwnd(parent)))) return std::nullopt;
    ComRelease<IShellItem> item;
    if (FAILED(dialog->GetResult(item.put()))) return std::nullopt;
    return shellItemPath(item.ptr);
}
} // namespace nuski::window
#endif
