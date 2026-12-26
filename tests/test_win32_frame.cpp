// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#define NOMINMAX
#include "../src/window/win32_ole.h"
#include <windows.h>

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
    checkFullscreenRoundTrip(true);
    checkFullscreenRoundTrip(false);
}
