// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/ui/text_controls.h>
#include "../src/window/win32_ime.h"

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
    resultEchoes();
    checkFullscreenRoundTrip(true);
    checkFullscreenRoundTrip(false);
}
