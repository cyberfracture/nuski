// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/ui/text_controls.h>
#include "../src/window/win32_ime.h"
#include "../src/window/win32_frame_wait.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "../src/window/win32_ole.h"
#include <windows.h>
#include <imm.h>

#include <cstdlib>
#include <iostream>

namespace {
using namespace nuski;
using namespace nuski::window;

void require(bool ok, const char* message) {
    if (ok) return;
    std::cerr << "Win32 frame test failed at " << message << '\n';
    std::exit(1);
}

using FrameWait = nuski::window::detail::WinFrameWait;
using WaitResult = FrameWait::Result;

struct FrameProbe {
    EventLoop loop;
    std::unique_ptr<Window> window = Window::createNative(WindowConfig{}, loop);
    HANDLE permit = CreateSemaphoreW(nullptr, 0, 2, nullptr);
    HANDLE fence = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    FrameWait latency, slot;
    bool key{}, posted{}, timer{}, held{};
    unsigned frames{};

    FrameProbe() {
        require(window && permit && fence, "frame wait fixture");
        require(latency.arm(*window, permit, 5000), "arm latency");
        require(!slot.arm(*window, permit, 5000), "reject duplicate handle");
        require(!latency.arm(*window, fence, 5000), "single pending wake");
        window->setEventCallback([this](const InputEvent& e) {
            if (std::holds_alternative<KeyEvent>(e)) key = true;
            if (std::holds_alternative<PaintEvent>(e)) paint();
        });
    }

    ~FrameProbe() {
        window.reset();
        CloseHandle(fence);
        CloseHandle(permit);
    }

    void paint() {
        if (latency.take() == WaitResult::Signaled) {
            require(!held, "acquire one permit");
            held = true;
            require(slot.arm(*window, fence, 5000), "arm fence");
        }
        if (held && slot.take() == WaitResult::Signaled) ++frames;
    }

    void checkProgress() {
        const auto hwnd = static_cast<HWND>(window->surfaceHandle().surface);
        require(loop.post([this] { posted = true; }), "queue work");
        loop.addTimer(2, false, [this] { timer = true; });
        require(PostMessageW(hwnd, WM_KEYDOWN, 'K', 1) != FALSE, "queue input");
        for (int i = 0; i < 100 && !timer; ++i) loop.runOnce(20);
        require(timer && posted && key && !frames && latency.pending(), "UI progress during wait");
    }

    void checkResume() {
        require(ReleaseSemaphore(permit, 2, nullptr) != FALSE, "release permits");
        for (int i = 0; i < 8; ++i) {
            window->requestFrame();
            loop.pumpNonBlocking();
        }
        require(held && slot.pending() && !frames, "fence blocks only paint");
        require(WaitForSingleObject(permit, 0) == WAIT_OBJECT_0, "second permit preserved");
        require(WaitForSingleObject(permit, 0) == WAIT_TIMEOUT, "one permit consumed");
        SetEvent(fence);
        loop.runOnce(50);
        loop.pumpNonBlocking();
        require(frames == 1 && !slot.pending(), "one resumed frame");
    }
};

void frameWaitProgress() {
    FrameProbe probe;
    probe.checkProgress();
    probe.checkResume();
}

void frameWaitLifetime() {
    EventLoop loop;
    auto window = Window::createNative(WindowConfig{}, loop);
    const auto event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    require(window && event, "wait lifetime fixture");
    FrameWait wait;
    require(wait.arm(*window, nullptr, 0), "arm retry deadline");
    loop.pumpNonBlocking();
    require(wait.take() == WaitResult::Timeout && wait.take() == WaitResult::Idle, "one deadline");
    {
        FrameWait retiring;
        require(retiring.arm(*window, event, 1000), "arm retiring presenter");
    }
    require(wait.arm(*window, event, 1000), "unlinked before handle reuse");
    window->hide();
    require(!wait.pending(), "hidden window disarms");
    window->show();
    require(wait.arm(*window, event, 1000), "restore and rearm");
    window.reset();
    require(!wait.pending(), "destroyed window disarms");
    SetEvent(event);
    loop.pumpNonBlocking();
    require(WaitForSingleObject(event, 0) == WAIT_OBJECT_0, "no stale consumer");
    CloseHandle(event);
}

void frameWaitSharedLoop() {
    EventLoop loop;
    auto first = Window::createNative(WindowConfig{}, loop);
    auto second = Window::createNative(WindowConfig{}, loop);
    const auto a = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    const auto b = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    require(first && second && a && b, "shared frame loop fixture");
    FrameWait one, two;
    require(one.arm(*first, a, 5000) && two.arm(*second, b, 5000), "two waiting windows");
    SetEvent(b);
    loop.pumpNonBlocking();
    require(one.pending() && two.take() == WaitResult::Signaled, "independent window progress");
    require(two.arm(*second, b, 5000), "rearm on the next frame");
    SetEvent(a);
    SetEvent(b);
    loop.pumpNonBlocking();
    require(one.take() == WaitResult::Signaled && two.take() == WaitResult::Signaled,
            "collect simultaneous signals");
    require(one.arm(*first, a, 5000), "wait before close");
    first->close();
    loop.pumpNonBlocking();
    require(!one.pending(), "closed window unlinked before destroying handle");
    CloseHandle(a);
    CloseHandle(b);
}

void dibFallback() {
    namespace native = nuski::window::detail;
    const ClipboardMimeData data{{{"image/png", gfx::encodePng({1, 1, {8, 9, 10, 130}})}}};
    auto formats = native::encodeFormats(data);
    require(formats.contains(CF_DIBV5), "DIBV5 published");
    native::DragData object({{CF_DIBV5, formats.at(CF_DIBV5)}});
    require(native::readEntry(&object, "image/png") == data, "DIBV5 preserves alpha without PNG");
    object.formats.at(CF_DIBV5).resize(sizeof(BITMAPINFOHEADER));
    require(!native::readEntry(&object, "image/png").valid(), "truncated DIBV5");
}

void oleRoundTrip() {
    namespace native = nuski::window::detail;
    auto data = native::singleMime("text/plain", "two\nlines");
    data.entries.push_back(native::singleMime("text/html", "<b>日本</b>").entries.front());
    data.entries.push_back(native::singleMime(native::richMime, "{}").entries.front());
    data.entries.push_back(native::fileList({R"(C:\Sample #1.txt)", R"(C:\café.txt)"}).entries.front());
    data.entries.push_back({"image/png", gfx::encodePng({1, 1, {1, 2, 3, 150}})});
    auto* object = new native::DragData(native::encodeFormats(data));
    require(native::offeredTypes(*object).size() == data.entries.size(), "OLE advertised formats");
    for (auto& entry : data.entries) {
        auto restored = native::readEntry(object, entry.mimeType);
        require(restored == ClipboardMimeData{{entry}}, entry.mimeType.c_str());
    }
    IEnumFORMATETC* formats = nullptr;
    require(object->EnumFormatEtc(DATADIR_GET, &formats) == S_OK, "enumerate formats");
    formats->Release();
    object->Release();
}

void oleDropTarget(Window& window, HWND hwnd) {
    namespace native = nuski::window::detail;
    native::DropTarget target(hwnd, static_cast<native::WindowBase&>(window),
                              [](native::WindowBase&) { return false; });
    auto data = native::singleMime("text/plain", "transferred");
    native::DragData source(native::encodeFormats(data));
    unsigned drops{}, leaves{};
    window.setPlatformEventCallback([&](const PlatformEvent& event) {
        if (auto* enter = std::get_if<DragEnterEvent>(&event)) *enter->chosenAction = DragAction::Copy;
        if (std::holds_alternative<DragLeaveEvent>(event)) ++leaves;
        if (auto* drop = std::get_if<DragDropEvent>(&event)) {
            require(drop->payload == data, "OLE delivered selected representation");
            ++drops;
        }
    });
    DWORD effect = DROPEFFECT_MOVE;
    target.DragEnter(&source, 0, {}, &effect);
    require(effect == DROPEFFECT_NONE, "reject unsupported OLE action");
    target.DragLeave();
    effect = DROPEFFECT_COPY;
    target.DragEnter(&source, 0, {}, &effect);
    target.DragOver(0, {}, &effect);
    require(effect == DROPEFFECT_COPY, "negotiate OLE copy");
    target.Drop(&source, 0, {}, &effect);
    require(effect == DROPEFFECT_COPY && drops == 1 && leaves == 1, "OLE drop and cancellation");
    target.DragEnter(&source, 0, {}, &effect);
    effect = DROPEFFECT_MOVE;
    target.Drop(&source, 0, {}, &effect);
    target.DragLeave();
    require(effect == DROPEFFECT_NONE && leaves == 2 && drops == 1, "changed action leaves once");
    effect = DROPEFFECT_COPY;
    target.DragEnter(&source, 0, {}, &effect);
    source.formats.clear();
    target.Drop(&source, 0, {}, &effect);
    require(effect == DROPEFFECT_NONE && leaves == 3 && drops == 1, "lost data cancels the offer");
    window.setPlatformEventCallback({});
}

void inputMessages(Window& window, HWND hwnd, EventLoop& loop) {
    std::string text;
    unsigned clears{};
    window.setEventCallback([&](const InputEvent& event) {
        if (auto* commit = std::get_if<TextInputEvent>(&event)) text += commit->text;
        if (auto* pre = std::get_if<ImePreeditEvent>(&event); pre && pre->text.empty()) ++clears;
    });
    SendMessageW(hwnd, WM_IME_COMPOSITION, 0, 0);
    SendMessageW(hwnd, WM_IME_ENDCOMPOSITION, 0, 0);
    SendMessageW(hwnd, WM_CHAR, 0xd83d, 0);
    SendMessageW(hwnd, WM_IME_STARTCOMPOSITION, 0, 0);
    SendMessageW(hwnd, WM_IME_COMPOSITION, 0, 0);
    SendMessageW(hwnd, WM_CHAR, 0xde00, 0); // stale surrogate after cancellation
    SendMessageW(hwnd, WM_IME_CHAR, 0x540d, 0);
    SendMessageW(hwnd, WM_CHAR, 0xd83d, 0);
    SendMessageW(hwnd, WM_CHAR, 0xde00, 0);
    loop.pumpNonBlocking();
    require(clears >= 3 && text == "名😀", "composition cancel and one UTF-16 result");
    window.setEventCallback({});
}

void resultEchoes() {
    window::detail::WinImeState state;
    state.begin();
    state.echo.expect(L"名");
    require(state.character(L'名', true).empty(), "IME result echo");
    require(state.character(L'名', true) == "名", "legitimate repeated IME character");
    require(state.character(L'名', false) == "名", "retire unused echo stream");
    state.echo.expect(L"😀");
    state.character(0xd83d, false);
    require(state.character(0xde01, false) == "😁", "preserve different low surrogate");
    state.echo.expect(L"A");
    const auto old = state.echo.generation();
    state.echo.expect(L"B");
    const auto current = state.echo.generation();
    state.echo.expire(old);
    require(state.character(L'B', true).empty(), "only expire matching result");
    state.echo.expire(current);
    require(state.character(L'B', false) == "B", "unpaired result echo expires");
    state.echo.expect(L"X");
    state.end(true);
    require(state.character(L'X', false) == "X", "cancellation retires echo");
    state.echo.expect(L"Y");
    state.keyDown();
    require(state.character(L'Y', false) == "Y", "new key retires echo");
}

void resultAndPreview(window::detail::WindowBase& window, ui::LineEdit& edit, EventLoop& loop) {
    // Exercise the same result/preview transaction as ImmGetCompositionStringW
    // without depending on the test desktop's installed input methods.
    window::detail::WinImeState state;
    edit.select(4, 0);
    const auto initial = window.textInputContext();
    require(initial.has_value(), "live input target");
    state.sync(initial->token, false);
    state.begin();
    auto connection = edit.changed.connect([&](const std::string&) {
        const auto next = window.textInputContext();
        require(next.has_value(), "target survives commit");
        const bool applying = window.applyingTextInput(*state.target());
        state.sync(next->token, applying);
    });
    window.submitTextInput(state.update(L"名", ImePreeditEvent{"n", 1, 1}));
    loop.pumpNonBlocking();
    require(state.active() && edit.text() == "名" && edit.preedit() == "n", "result and next preview");
    window.submitTextInput(state.update(L"前", {}));
    loop.pumpNonBlocking();
    require(state.active() && edit.text() == "名前" && edit.preedit().empty(), "next result");
    edit.setText("model");
    require(!state.active() && state.invalid(), "external single revision cancels");
}

void cancelledSelection(Window& window, HWND hwnd, ui::LineEdit& edit, EventLoop& loop) {
    edit.setText("seed");
    edit.select(4, 0);
    SendMessageW(hwnd, WM_IME_STARTCOMPOSITION, 0, 0);
    window.injectEvent(ImePreeditEvent{"n", 1, 1});
    loop.pumpNonBlocking();
    require(edit.preedit() == "n", "active preview");
    SendMessageW(hwnd, WM_IME_COMPOSITION, 0, CS_NOMOVECARET);
    SendMessageW(hwnd, WM_IME_CHAR, L'名', 0);
    loop.pumpNonBlocking();
    require(edit.preedit().empty() && edit.selectedText() == "seed", "cancel without GCS flags");
    SendMessageW(hwnd, WM_IME_ENDCOMPOSITION, 0, 0);
    SendMessageW(hwnd, WM_IME_CHAR, L'名', 0);
    loop.pumpNonBlocking();
    require(edit.text() == "seed" && edit.selectedText() == "seed", "late character after cancelled end");

    SendMessageW(hwnd, WM_IME_STARTCOMPOSITION, 0, 0);
    SendMessageW(hwnd, WM_IME_CHAR, L'名', 0);
    SendMessageW(hwnd, WM_IME_ENDCOMPOSITION, 0, 0);
    SendMessageW(hwnd, WM_IME_CHAR, L'前', 0);
    loop.pumpNonBlocking();
    require(edit.text() == "名前", "new composition and ordinary end accept input");
}

void editorInput(Window& window, HWND hwnd, EventLoop& loop) {
    auto font = gfx::FontFace::loadFile(NUSKI_TEST_FONT);
    require(bool(font), "font");
    ui::UiContext ctx(std::move(*font), themeTokens(), &loop);
    ctx.window = &window;
    ui::Widget root;
    auto& first = root.emplace<ui::LineEdit>("seed");
    auto& second = root.emplace<ui::LineEdit>("other");
    gfx::DrawList list;
    ctx.RenderFrame(root, list, 360, 100);
    unsigned escapes{};
    window.setEventCallback([&](const InputEvent& event) {
        if (auto* key = std::get_if<KeyEvent>(&event); key && key->key == Key::Escape) ++escapes;
        ctx.dispatch(root, event);
    });
    ctx.focus(&first);
    SendMessageW(hwnd, WM_CHAR, 0xd83d, 0);
    ctx.focus(&second);
    SendMessageW(hwnd, WM_CHAR, 0xde00, 0);
    loop.pumpNonBlocking();
    require(first.text() == "seed" && second.text() == "other", "surrogate across editors");
    SendMessageW(hwnd, WM_IME_CHAR, 0xd83d, 0);
    second.setText("model");
    SendMessageW(hwnd, WM_IME_CHAR, 0xde00, 0);
    loop.pumpNonBlocking();
    require(second.text() == "model", "surrogate across model change");

    SendMessageW(hwnd, WM_IME_STARTCOMPOSITION, 0, 0);
    ctx.focus(&first);
    SendMessageW(hwnd, WM_IME_CHAR, L'名', 0);
    SendMessageW(hwnd, WM_IME_ENDCOMPOSITION, 0, 0);
    SendMessageW(hwnd, WM_IME_CHAR, L'名', 0);
    loop.pumpNonBlocking();
    require(first.text() == "seed", "IME result after focus change and reentrant end");
    SendMessageW(hwnd, WM_IME_STARTCOMPOSITION, 0, 0);
    first.select(4, 0);
    SendMessageW(hwnd, WM_IME_CHAR, L'名', 0);
    loop.pumpNonBlocking();
    require(first.selectedText() == "seed", "IME result after selection change");

    SendMessageW(hwnd, WM_KEYDOWN, VK_ESCAPE, 0);
    SendMessageW(hwnd, WM_KEYUP, VK_ESCAPE, 0);
    SendMessageW(hwnd, WM_IME_CHAR, L'名', 0);
    SendMessageW(hwnd, WM_IME_CHAR, L'名', 0);
    loop.pumpNonBlocking();
    require(escapes == 2 && first.text() == "名名", "command and repeated input after cancellation");
    cancelledSelection(window, hwnd, first, loop);
    first.setText("seed");
    resultAndPreview(static_cast<window::detail::WindowBase&>(window), first, loop);
    ctx.focus(nullptr);
    window.setEventCallback({});
}

void checkMinimum(bool horizontal) {
    EventLoop loop;
    WindowConfig config;
    config.visible = false;
    config.minWidth = horizontal ? 340u : 0u;
    config.minHeight = horizontal ? 0u : 220u;
    auto window = Window::createNative(config, loop);
    require(bool(window), "minimum size window");
    const auto hwnd = static_cast<HWND>(window->surfaceHandle().surface);
    MINMAXINFO info{};
    info.ptMinTrackSize = {11, 13};
    SendMessageW(hwnd, WM_GETMINMAXINFO, 0, reinterpret_cast<LPARAM>(&info));
    if (horizontal) {
        require(info.ptMinTrackSize.x >= 340 && info.ptMinTrackSize.y == 13, "width-only minimum");
    } else {
        require(info.ptMinTrackSize.x == 11 && info.ptMinTrackSize.y >= 220, "height-only minimum");
    }
}

bool isShown(HWND hwnd) noexcept {
    return (GetWindowLongW(hwnd, GWL_STYLE) & WS_VISIBLE) != 0;
}

void checkMinimizedUnmaximize(Window& window, HWND hwnd) {
    window.setMaximized(false);
    const auto unmaximized = window.presentationState();
    require(IsIconic(hwnd) != FALSE && !IsZoomed(hwnd), "unmaximize keeps window iconic");
    require(unmaximized.minimized && !unmaximized.maximized, "clear maximized restore state");
    require(window.normalLogicalSize().width == 400, "unmaximize retains normal size");
    window.show();
    const auto restored = window.presentationState();
    require(isShown(hwnd) && !IsIconic(hwnd) && !IsZoomed(hwnd),
            "restore after minimized unmaximize lands floating");
    require(!restored.minimized && !restored.maximized,
            "floating presentation state after minimized unmaximize");
    require(window.logicalWidth() == 400 && window.logicalHeight() == 260,
            "floating client dimensions match normal size");
}

void checkPlacement() {
    EventLoop loop;
    WindowConfig config;
    config.visible = false;
    auto window = Window::createNative(config, loop);
    require(bool(window), "placement window");
    const auto hwnd = static_cast<HWND>(window->surfaceHandle().surface);
    require(window->requestSize(400, 260), "request client size");
    require(window->logicalWidth() == 400 && window->logicalHeight() == 260, "floating resize");
    window->setMaximized(true);
    require(!isShown(hwnd) && !window->presentationState().maximized, "defer hidden maximize");
    window->show();
    require(IsZoomed(hwnd) && window->presentationState().maximized, "show maximized");
    require(!window->requestSize(320, 200), "reject resize while maximized");
    const auto size = window->normalLogicalSize();
    require(size.width == 400 && size.height == 260, "normal client size excludes frame");
    window->minimize();
    const auto minimized = window->presentationState();
    require(minimized.minimized && minimized.maximized, "minimized restores maximized");
    require(window->normalLogicalSize().width == 400, "minimizing retains normal size");
    checkMinimizedUnmaximize(*window, hwnd);
}

void checkHiddenFullscreenUnmaximize() {
    EventLoop loop;
    auto window = Window::createNative(WindowConfig{}, loop);
    require(bool(window), "visible fullscreen window");
    const auto hwnd = static_cast<HWND>(window->surfaceHandle().surface);
    window->setMaximized(true);
    require(isShown(hwnd) && IsZoomed(hwnd), "maximize before fullscreen");
    window->setFullscreen(true);
    require(window->presentationState().fullscreen, "enter fullscreen before hiding");
    window->hide();
    window->setMaximized(false);
    window->setFullscreen(false);
    const auto hidden = window->presentationState();
    require(!isShown(hwnd) && !IsZoomed(hwnd), "restore hidden without maximized style");
    require(!hidden.maximized && !hidden.fullscreen, "hidden fullscreen exit clears maximization");
    window->show();
    require(isShown(hwnd) && !IsZoomed(hwnd) && !window->presentationState().maximized,
            "show floating after hidden fullscreen exit");
}

void checkFullscreenExit(Window& window, EventLoop& loop, bool maximize) {
    loop.pumpNonBlocking();
    std::string events;
    window.setPlatformEventCallback([&](const PlatformEvent& event) {
        if (const auto* state = std::get_if<WindowStateEvent>(&event)) {
            require(!state->minimized && state->maximized == maximize && !state->fullscreen,
                    "only the final placement is reported on fullscreen exit");
            events += 'S';
        }
    });
    window.setEventCallback([&](const InputEvent& event) {
        if (std::holds_alternative<ResizeEvent>(event)) events += 'R';
    });
    window.setFullscreen(false);
    loop.pumpNonBlocking();
    window.setEventCallback({});
    window.setPlatformEventCallback({});
    require(events == "SR", "fullscreen exit reports state before one settled resize");
}

void checkShowInFullscreen(bool maximize) {
    EventLoop loop;
    WindowConfig config;
    config.visible = false;
    auto window = Window::createNative(config, loop);
    require(bool(window), "hidden fullscreen window");
    const auto hwnd = static_cast<HWND>(window->surfaceHandle().surface);
    if (maximize) window->setMaximized(true);
    window->setFullscreen(true);
    require(!isShown(hwnd), "enter fullscreen while hidden");
    window->show();
    require(isShown(hwnd) && !IsZoomed(hwnd) && window->presentationState().fullscreen,
            "show fullscreen without applying deferred maximize");
    require(window->presentationState().maximized == maximize, "fullscreen retains deferred maximize");
    checkFullscreenExit(*window, loop, maximize);
    require(isShown(hwnd) && !window->presentationState().fullscreen,
            "stay visible after leaving fullscreen");
    require((IsZoomed(hwnd) != FALSE) == maximize && window->presentationState().maximized == maximize,
            "apply deferred placement on fullscreen exit");
    if (!maximize) return;
    window->setFullscreen(true);
    window->setMaximized(false);
    const auto state = window->presentationState();
    require(state.fullscreen && !state.maximized, "unmaximize overrides saved maximized style");
    checkFullscreenExit(*window, loop, false);
    require(!IsZoomed(hwnd) && !window->presentationState().maximized, "exit to floating placement");
}

void checkFullscreenRoundTrip(bool decorated) {
    EventLoop loop;
    WindowConfig config;
    config.visible = false;
    config.decorated = decorated;
    auto window = Window::createNative(config, loop);
    require(window && window->surfaceHandle().kind == SurfaceKind::Win32, "native window");
    oleRoundTrip();
    dibFallback();
    const auto hwnd = static_cast<HWND>(window->surfaceHandle().surface);
    require(window->accessibilityHost() == hwnd, "accessibility host");
    inputMessages(*window, hwnd, loop);
    editorInput(*window, hwnd, loop);
    oleDropTarget(*window, hwnd);
    window->setAccessibilityQuery([hwnd](void* host, std::uintptr_t, std::intptr_t id) {
        return host == hwnd && id == 42 ? 73 : 0;
    });
    require(SendMessageW(hwnd, WM_GETOBJECT, 0, 42) == 73, "accessibility message");
    window->setAccessibilityQuery({});
    const auto caps = window->transferCapabilities();
    require(caps.multiFormatClipboard && caps.incomingDrag && caps.outgoingDrag, "OLE available");
    require(!caps.deferredDrag && !caps.dragReady, "drag needs a pointer press");
    const auto mode = decorated ? WindowDecorationMode::System : WindowDecorationMode::None;
    require(window->decorationMode() == mode, "decoration negotiation");
    const auto area = window->availableWorkArea();
    require(area.width > 0 && area.height > 0, "monitor work area");
    const auto caption = [hwnd] { return GetWindowLongW(hwnd, GWL_STYLE) & WS_CAPTION; };
    require(bool(caption()) == decorated, "initial caption");
    for (int i = 0; i < 2; ++i) {
        window->setFullscreen(true);
        window->setFullscreen(true); // A repeated request must preserve the saved style.
        require(!caption(), "fullscreen caption");
        window->setFullscreen(false);
        require(bool(caption()) == decorated, "restored caption");
    }
}
} // namespace

int main() {
    frameWaitProgress();
    frameWaitLifetime();
    frameWaitSharedLoop();
    resultEchoes();
    checkMinimum(true);
    checkMinimum(false);
    checkPlacement();
    checkHiddenFullscreenUnmaximize();
    checkShowInFullscreen(false);
    checkShowInFullscreen(true);
    checkFullscreenRoundTrip(true);
    checkFullscreenRoundTrip(false);
}
