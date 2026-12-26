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

void explicitRanges(id<NSTextInputClient> client, ui::LineEdit& edit, EventLoop& loop) {
    const auto current = NSMakeRange(NSNotFound, 0);
    edit.setText("A😀BéC");
    edit.select(8, 6);
    require(NSEqualRanges([client selectedRange], NSMakeRange(4, 1)), "UTF-16 selection");
    [client setMarkedText:@"abc" selectedRange:NSMakeRange(1, 1) replacementRange:NSMakeRange(1, 2)];
    loop.pumpNonBlocking();
    require(NSEqualRanges([client markedRange], NSMakeRange(1, 3)), "absolute marked range");
    require(NSEqualRanges([client selectedRange], NSMakeRange(2, 1)), "absolute preview selection");
    NSRange actual;
    auto text = [client attributedSubstringForProposedRange:NSMakeRange(0, 100) actualRange:&actual];
    require([text.string isEqualToString:@"AabcBéC"] && actual.length == 7, "projected surrounding");
    [client setMarkedText:@"名" selectedRange:NSMakeRange(1, 0) replacementRange:NSMakeRange(1, 1)];
    loop.pumpNonBlocking();
    require(edit.preedit() == "a名c" && edit.selectedText() == "é", "partial mark replacement");
    [client insertText:@"X" replacementRange:current];
    loop.pumpNonBlocking();
    require(edit.text() == "AXBéC", "commit replaces original range");
    edit.undo();
    require(edit.text() == "A😀BéC" && edit.selectedText() == "é", "undo explicit replacement");
    [client insertText:@"invalid" replacementRange:NSMakeRange(2, 1)];
    [client insertText:@"invalid" replacementRange:NSMakeRange(400, 8)];
    loop.pumpNonBlocking();
    require(edit.text() == "A😀BéC", "reject surrogate splits and out of bounds");
    [client insertText:@"!" replacementRange:NSMakeRange(1, 2)];
    loop.pumpNonBlocking();
    require(edit.text() == "A!BéC", "direct UTF-16 replacement");
}

void overlappingMark(id<NSTextInputClient> client, ui::LineEdit& edit, EventLoop& loop) {
    edit.setText("AXBCDE");
    [client setMarkedText:@"abcd" selectedRange:NSMakeRange(4, 0) replacementRange:NSMakeRange(1, 1)];
    [client insertText:@"!" replacementRange:NSMakeRange(0, 5)];
    loop.pumpNonBlocking();
    require(edit.text() == "!BCDE", "replacement spanning the mark");
    [client insertText:@"" replacementRange:NSMakeRange(1, 2)];
    loop.pumpNonBlocking();
    require(edit.text() == "!DE", "explicit range deletion");
    edit.undo();
    require(edit.text() == "!BCDE", "undo explicit deletion");
}

void privateRanges(id<NSTextInputClient> client, ui::LineEdit& edit, EventLoop& loop) {
    edit.sensitiveData = true;
    NSRange actual;
    auto text = [client attributedSubstringForProposedRange:NSMakeRange(0, 1) actualRange:&actual];
    require(!text && actual.location == NSNotFound, "protected context");
    require([client selectedRange].location == NSNotFound, "protected selection");
    [client insertText:@"x" replacementRange:NSMakeRange(0, 1)];
    loop.pumpNonBlocking();
    require(edit.text() == "A!BéC", "protected replacement");
    edit.sensitiveData = false;
    const auto current = NSMakeRange(NSNotFound, 0);
    [client setMarkedText:@"test" selectedRange:NSMakeRange(4, 0) replacementRange:current];
    loop.pumpNonBlocking();
    edit.setText("model");
    [client insertText:@"late" replacementRange:current];
    loop.pumpNonBlocking();
    require(![client hasMarkedText] && edit.text() == "model", "discard stale composition");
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
    explicitRanges(client, edit, loop);
    privateRanges(client, edit, loop);
    overlappingMark(client, edit, loop);
    window->setEventCallback({});
}
} // namespace

int main() {
    @autoreleasepool {
        exercise();
    }
}
