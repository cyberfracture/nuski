// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#define NOMINMAX
#include <nuski/window/window.h>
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

void checkFullscreenRoundTrip(bool decorated) {
    EventLoop loop;
    WindowConfig config;
    config.visible = false;
    config.decorated = decorated;
    auto window = Window::createNative(config, loop);
    require(window && window->surfaceHandle().kind == SurfaceKind::Win32, "native window");
    const auto hwnd = static_cast<HWND>(window->surfaceHandle().surface);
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
