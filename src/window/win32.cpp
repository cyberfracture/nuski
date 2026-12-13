#ifdef _WIN32
#define NOMINMAX
#define NUSKI_WINDOW_BASE_ONLY
#include "headless.cpp"

#include <windows.h>
#include <windowsx.h>
#include <commdlg.h>
#include <imm.h>
#include <array>
#include <cstring>
#include <cwchar>

namespace nuski::window {
namespace {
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

class WinWindow final : public detail::HeadlessWindow {
    HWND hwnd{};
    HCURSOR cursor{};
    EventLoop::TimerId pump{};
    wchar_t surrogate{};
    static constexpr wchar_t className[] = L"Nuski.Window";

    static LRESULT CALLBACK procedure(HWND h, UINT msg, WPARAM w, LPARAM l) {
        auto* self = reinterpret_cast<WinWindow*>(GetWindowLongPtrW(h, GWLP_USERDATA));
        if (msg == WM_NCCREATE) {
            self = static_cast<WinWindow*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
            self->hwnd = h;
            SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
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
    void mouse(UINT msg, WPARAM w, LPARAM l) {
        POINT point{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        if (msg == WM_MOUSEWHEEL || msg == WM_MOUSEHWHEEL) {
            ScreenToClient(hwnd, &point);
            float d = GET_WHEEL_DELTA_WPARAM(w) * (48.f / 120.f);
            injectEvent(ScrollEvent{point.x / scale(), point.y / scale(),
                msg == WM_MOUSEHWHEEL ? d : 0, msg == WM_MOUSEWHEEL ? -d : 0, modifiers()});
            return;
        }
        float x = point.x / scale(), y = point.y / scale();
        if (msg == WM_MOUSEMOVE) return injectEvent(PointerMoveEvent{x,y,modifiers()});
        constexpr MouseButton buttons[]{MouseButton::Left, MouseButton::Right, MouseButton::Middle};
        unsigned n = msg - WM_LBUTTONDOWN;
        if (n >= 9) return;
        bool down = n % 3 != 1;
        if (down) SetCapture(hwnd);
        else ReleaseCapture();
        injectEvent(PointerButtonEvent{x,y,buttons[n / 3],down,modifiers(),std::uint8_t(n % 3 == 2 ? 2 : 1)});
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
    LRESULT input(UINT msg, WPARAM w, LPARAM l) {
        if (msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST) mouse(msg, w, l);
        else if (msg == WM_CHAR) character(wchar_t(w));
        else if (msg == WM_IME_COMPOSITION) ime(l);
        else if (msg == WM_IME_ENDCOMPOSITION) injectEvent(ImePreeditEvent{});
        else if (msg == WM_SETFOCUS || msg == WM_KILLFOCUS) injectEvent(FocusEvent{msg == WM_SETFOCUS});
        else return keys(msg, w, l);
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
        case WM_SIZE: dimensions(); break;
        case WM_DPICHANGED: {
            auto& r = *reinterpret_cast<RECT*>(l);
            SetWindowPos(hwnd, nullptr, r.left, r.top, r.right-r.left, r.bottom-r.top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
            dimensions();
            break;
        }
        case WM_PAINT: {
            PAINTSTRUCT paint{};
            BeginPaint(hwnd, &paint);
            EndPaint(hwnd, &paint);
            HeadlessWindow::requestFrame();
            break;
        }
        case WM_TIMER: HeadlessWindow::requestFrame(); break;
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
        detachLifetime();
        if (pump) loop_->cancelTimer(pump);
        if (hwnd && IsWindow(hwnd)) {
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            DestroyWindow(hwnd);
        }
    }
    bool init() {
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        auto instance = GetModuleHandleW(nullptr);
        WNDCLASSW wc{};
        wc.style = CS_DBLCLKS;
        wc.lpfnWndProc = procedure;
        wc.hInstance = instance;
        wc.lpszClassName = className;
        if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
        DWORD style = config_.decorated ? WS_OVERLAPPEDWINDOW : WS_POPUP;
        if (!config_.resizable) style &= ~(WS_THICKFRAME | WS_MAXIMIZEBOX);
        auto dpi = GetDpiForSystem();
        RECT r{0, 0, MulDiv(int(logicalWidth()), dpi, 96), MulDiv(int(logicalHeight()), dpi, 96)};
        AdjustWindowRectExForDpi(&r, style, FALSE, 0, dpi);
        if (!CreateWindowExW(0, className, wide(config_.title).c_str(), style, CW_USEDEFAULT,
            CW_USEDEFAULT, r.right-r.left, r.bottom-r.top, nullptr, nullptr, instance, this)) return false;
        dimensions();
        attach(SurfaceKind::Win32, instance, hwnd);
        setCursor(CursorShape::Default);
        pump = loop_->addTimer(10, true, pumpMessages);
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
        ShowWindow(hwnd, SW_SHOW);
        requestFrame();
    }
    void hide() override {
        HeadlessWindow::hide();
        ShowWindow(hwnd, SW_HIDE);
    }
    void requestFrame() override { if (!isClosed()) InvalidateRect(hwnd, nullptr, FALSE); }
    void activate(std::string_view) override { SetForegroundWindow(hwnd); }

    void setClipboardText(std::string_view text) override {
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
        if (!OpenClipboard(hwnd)) return {};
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
        if (!validFrame(bytes, w, h)) return false;
        BITMAPINFO info{};
        auto& header = info.bmiHeader;
        header.biSize = sizeof header;
        header.biWidth = LONG(w);
        header.biHeight = -LONG(h);
        header.biPlanes = 1;
        header.biBitCount = 32;
        auto dc = GetDC(hwnd);
        int rows = SetDIBitsToDevice(dc, 0, 0, w, h, 0, 0, 0, h, bytes.data(), &info, DIB_RGB_COLORS);
        ReleaseDC(hwnd, dc);
        return rows == int(h);
    }
};
} // namespace

std::unique_ptr<Window> Window::createNative(const WindowConfig& config, EventLoop& loop) {
    auto window = std::make_unique<WinWindow>(config, loop);
    if (window->init()) return window;
    return {};
}

std::vector<std::string> openFileDialog(const Window* parent, const FileDialogOptions& opts) {
    auto title = wide(opts.title), initial = wide(opts.initialDir);
    std::vector<wchar_t> names(65536);
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof dialog;
    if (parent && parent->surfaceHandle().kind == SurfaceKind::Win32)
        dialog.hwndOwner = static_cast<HWND>(parent->surfaceHandle().surface);
    dialog.lpstrTitle = title.c_str();
    dialog.lpstrInitialDir = initial.c_str();
    dialog.lpstrFile = names.data();
    dialog.nMaxFile = DWORD(names.size());
    dialog.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
    if (opts.multiple) dialog.Flags |= OFN_ALLOWMULTISELECT;
    if (!GetOpenFileNameW(&dialog)) return {};
    std::wstring first(names.data());
    auto* next = names.data() + first.size() + 1;
    if (!*next) return {utf8(first)};
    std::vector<std::string> paths;
    for (; *next; next += std::wcslen(next) + 1) paths.push_back(utf8(first + L"\\" + next));
    return paths;
}
} // namespace nuski::window
#endif
