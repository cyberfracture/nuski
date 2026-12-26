// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
// Native test client for linux_xcb.py. All input comes from the private X server.
#include <nuski/core/event_loop.h>
#include <nuski/window/window.h>

#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

namespace {
using namespace nuski::window;
constexpr std::string_view uriList = "text/uri-list";

void outcome(DragOutcome event) {
    switch (event) {
    case DragOutcome::DropPerformed: std::cout << "performed\n"; break;
    case DragOutcome::Finished: std::cout << "finished\n"; break;
    case DragOutcome::Cancelled: std::cout << "cancelled\n"; break;
    }
}

void start(Window& window, const std::string& uris) {
    OutboundDragRequest request;
    request.immediate.entries.push_back({std::string(uriList), {uris.begin(), uris.end()}});
    request.allowedActions = DragAction::Copy;
    request.onFinished = outcome;
    std::cout << (window.startDrag(std::move(request)) ? "started\n" : "start failed\n");
}

void shortcut(Window& window, const KeyEvent& event, std::string_view text) {
    if (!event.pressed || !(event.mods & ModCtrl)) return;
    if (event.key == Key::V) std::cout << "paste " << window.clipboardText() << '\n';
    if (event.key == Key::C) {
        window.setClipboardText(text);
        std::cout << "copy\n";
    }
}

void choose(const DragMoveEvent& event, bool accept) {
    const bool offered = std::ranges::find(event.mimeTypes, uriList) != event.mimeTypes.end()
                      && hasAction(event.allowedActions, DragAction::Copy);
    *event.chosenMime = uriList;
    *event.chosenAction = accept && offered ? DragAction::Copy : DragAction::None;
    if (offered) std::cout << (accept ? "accept\n" : "reject\n");
}

bool copiedUris(const DragDropEvent& drop) {
    const auto& formats = drop.payload.entries;
    return formats.size() == 1 && formats.front().mimeType == uriList &&
           *drop.chosenAction == DragAction::Copy;
}

void receive(Window& window, const PlatformEvent& event) {
    // A source also receives XDND negotiation while still over its own surface.
    if (window.isLocalDragActive()) return;
    if (std::holds_alternative<DragEnterEvent>(event)) std::cout << "enter\n";
    if (auto* move = std::get_if<DragMoveEvent>(&event)) choose(*move, move->x < window.logicalWidth() / 2);
    if (std::holds_alternative<DragLeaveEvent>(event)) std::cout << "leave\n";
    if (auto* drop = std::get_if<DragDropEvent>(&event))
        std::cout << (copiedUris(*drop) ? "drop copy\n" : "unexpected drop\n");
    if (auto* files = std::get_if<FileDropEvent>(&event)) {
        for (const auto& path : files->paths) std::cout << "file " << path << '\n';
        std::cout << "delivered\n";
    }
}

int run(Window& window, nuski::EventLoop& loop, std::string_view text, const std::string& uris) {
    window.setEventCallback([&](const InputEvent& event) {
        if (auto* key = std::get_if<KeyEvent>(&event)) shortcut(window, *key, text);
        if (auto* button = std::get_if<PointerButtonEvent>(&event)) {
            if (button->pressed && button->button == MouseButton::Left) start(window, uris);
        }
        if (std::holds_alternative<CloseEvent>(event)) loop.quit();
    });
    window.setPlatformEventCallback([&](const PlatformEvent& event) {
        if (auto* state = std::get_if<WindowStateEvent>(&event))
            std::cout << (state->maximized ? "maximized\n" : "restored\n");
        receive(window, event);
    });
    std::cout << std::unitbuf << "XCB system\n";
    loop.run();
    return window.isClosed() ? 0 : 1;
}
} // namespace

int main(int argc, char** argv) {
    if (argc != 4 || !std::getenv("NUSKI_INTEROP_X11")) return 2;
    const std::string_view paths[]{argv[2], argv[3]};
    const auto uris = encodeUriList(paths);
    nuski::EventLoop loop;
    WindowConfig config;
    config.title = "Nuski Interop";
    config.width = 420;
    config.height = 360;
    auto window = Window::createNative(config, loop);
    if (!uris || !window || window->surfaceHandle().kind != SurfaceKind::Xcb ||
        window->decorationMode() != WindowDecorationMode::System) {
        std::cerr << "Expected two local files and a managed XCB window\n";
        return 1;
    }
    return run(*window, loop, argv[1], *uris);
}
