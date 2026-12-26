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

void unmarkThenInsert(id<NSTextInputClient> client, ui::LineEdit& edit, EventLoop& loop) {
    const auto current = NSMakeRange(NSNotFound, 0);
    edit.setText("A😀BéC");
    edit.select(8, 6);
    auto unmark = [&] {
        [client setMarkedText:@"ab" selectedRange:NSMakeRange(2, 0) replacementRange:NSMakeRange(1, 2)];
        loop.pumpNonBlocking();
        require(edit.preedit() == "ab", "explicit replacement preview");
        [client unmarkText];
        require(![client hasMarkedText], "unmark is immediate");
    };
    unmark();
    [client insertText:@"X" replacementRange:current];
    loop.pumpNonBlocking();
    require(edit.text() == "AXBéC" && edit.preedit().empty(), "unmark keeps the pending replacement");
    edit.undo();
    require(edit.text() == "A😀BéC" && edit.selectedText() == "é", "undo unmarked commit");

    unmark();
    loop.pumpNonBlocking();
    require(edit.preedit().empty() && edit.selectedText() == "é", "standalone unmark cancels");
    [client insertText:@"Y" replacementRange:current];
    loop.pumpNonBlocking();
    require(edit.text() == "A😀BYC", "later typing uses the selection");
    edit.undo();

    unmark();
    edit.setText("model");
    [client insertText:@"late" replacementRange:current];
    loop.pumpNonBlocking();
    require(edit.text() == "model", "unmarked commit cannot follow a model change");
}

void nextPreview(id<NSTextInputClient> client, ui::LineEdit& edit, EventLoop& loop) {
    const auto current = NSMakeRange(NSNotFound, 0);
    edit.setText("A😀Z");
    edit.select(5, 1);
    [client setMarkedText:@"na" selectedRange:NSMakeRange(2, 0) replacementRange:current];
    [client insertText:@"名" replacementRange:current];
    [client setMarkedText:@"ma" selectedRange:NSMakeRange(1, 1) replacementRange:current];
    loop.pumpNonBlocking();
    require(edit.text() == "A名Z" && edit.preedit() == "ma", "commit and next preview");
    require(NSEqualRanges([client markedRange], NSMakeRange(2, 2)), "next marked range");
    require(NSEqualRanges([client selectedRange], NSMakeRange(3, 1)), "next preview selection");
    [client insertText:@"前" replacementRange:current];
    loop.pumpNonBlocking();
    require(![client hasMarkedText] && edit.text() == "A名前Z", "second commit");
    edit.undo();
    require(edit.text() == "A名Z", "undo second commit");
    edit.undo();
    require(edit.text() == "A😀Z" && edit.selectedText() == "😀", "undo first commit");
}

void staleMarks(id<NSTextInputClient> client, ui::LineEdit& edit, EventLoop& loop) {
    const auto current = NSMakeRange(NSNotFound, 0);
    edit.setText("ABC");
    edit.select(2, 1);
    [client setMarkedText:@"a" selectedRange:NSMakeRange(1, 0) replacementRange:current];
    [client unmarkText];
    edit.select(3, 2);
    [client insertText:@"late" replacementRange:current];
    loop.pumpNonBlocking();
    require(edit.text() == "ABC" && edit.selectedText() == "C", "unmarked commit after selection change");

    auto commitAndMark = [&](NSRange range) {
        [client setMarkedText:@"a" selectedRange:NSMakeRange(1, 0) replacementRange:current];
        [client insertText:@"!" replacementRange:current];
        [client setMarkedText:@"b" selectedRange:NSMakeRange(1, 0) replacementRange:range];
        loop.pumpNonBlocking();
        require(![client hasMarkedText] && edit.preedit().empty(), "stale next mark rejected");
    };
    commitAndMark(NSMakeRange(0, 1));
    require(edit.text() == "AB!", "explicit replacement cannot advance");
    auto change = edit.changed.connect([&](const std::string& text) {
        if (text != "model") edit.setText("model");
    });
    commitAndMark(current);
    require(edit.text() == "model", "reentrant document replacement");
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
    unmarkThenInsert(client, edit, loop);
    nextPreview(client, edit, loop);
    staleMarks(client, edit, loop);
    window->setEventCallback({});
}
} // namespace

int main() {
    @autoreleasepool {
        exercise();
    }
}
