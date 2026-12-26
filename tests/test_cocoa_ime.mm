// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/core/event_loop.h>
#include <nuski/ui/text_controls.h>
#import <AppKit/AppKit.h>

#include <cstdlib>
#include <iostream>

namespace {
using namespace nuski;
using namespace nuski::window;

void require(bool success, const char* step) {
    if (success) return;
    std::cerr << "Cocoa text input failed at " << step << '\n';
    std::exit(1);
}

void exercise() {
    auto font = gfx::FontFace::loadFile(NUSKI_TEST_FONT);
    require(bool(font), "font");
    EventLoop loop;
    WindowConfig config;
    config.visible = false;
    auto window = Window::createNative(config, loop);
    require(window && window->surfaceHandle().kind == SurfaceKind::Cocoa, "native window");
    auto client = (__bridge id<NSTextInputClient>)window->accessibilityHost();
    require(client != nil, "text input client");
    ui::UiContext ctx(std::move(*font), themeTokens(), &loop);
    ctx.window = window.get();
    ui::LineEdit edit("New name");
    gfx::DrawList list;
    ctx.RenderFrame(edit, list, 320, 100);
    ctx.focus(&edit);
    edit.select(8, 4);
    int changes{};
    auto conn = edit.changed.connect([&](const std::string&) { ++changes; });
    window->setEventCallback([&](const InputEvent& event) { ctx.dispatch(edit, event); });
    const NSRange current = NSMakeRange(NSNotFound, 0);
    [client setMarkedText:@"na" selectedRange:NSMakeRange(1, 0) replacementRange:current];
    loop.pumpNonBlocking();
    require([client hasMarkedText] && edit.preedit() == "na" && !changes, "preview");
    [client unmarkText];
    loop.pumpNonBlocking();
    require(edit.preedit().empty() && edit.selectedText() == "name" && !changes, "cancel");
    [client setMarkedText:@"な" selectedRange:NSMakeRange(1, 0) replacementRange:current];
    [client insertText:@"名" replacementRange:current];
    loop.pumpNonBlocking();
    require(![client hasMarkedText] && edit.text() == "New 名" && changes == 1, "commit once");
    edit.undo();
    require(edit.text() == "New name" && edit.anchor() == 8 && edit.cursor() == 4, "undo");
    window->setEventCallback({});
}
} // namespace

int main() {
    @autoreleasepool {
        exercise();
    }
}
