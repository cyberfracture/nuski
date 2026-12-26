// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/window/window.h>
#import <AppKit/AppKit.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <variant>
#include <vector>

// Only the external sender is simulated. AppKit never starts a drag session.
@interface TestDragSender : NSObject
@property(nonatomic, strong) NSPasteboard* draggingPasteboard;
@property(nonatomic) NSPoint draggingLocation;
@end
@implementation TestDragSender
- (id)draggingSource { return nil; }
- (NSDragOperation)draggingSourceOperationMask { return NSDragOperationCopy; }
@end

namespace {
using namespace nuski::window;

void require(bool ok, const char* step) {
    if (ok) return;
    std::fprintf(stderr, "Cocoa drop failed at %s\n", step);
    std::exit(1);
}

NSPasteboardItem* fileItem(NSString* path) {
    auto* item = [[NSPasteboardItem alloc] init];
    auto* url = [NSURL fileURLWithPath:path isDirectory:NO];
    require([item setString:url.absoluteString forType:NSPasteboardTypeFileURL], "file URL");
    return item;
}

id<NSDraggingInfo> offer(NSView* view) {
    auto* sender = [TestDragSender new];
    sender.draggingLocation = [view convertPoint:NSMakePoint(24, 32) toView:nil];
    sender.draggingPasteboard = [NSPasteboard pasteboardWithUniqueName];
    [sender.draggingPasteboard clearContents];
    auto* first = fileItem(@"/tmp/A #1.txt");
    require([first setString:@"café 日本" forType:NSPasteboardTypeString], "text");
    require([sender.draggingPasteboard writeObjects:@[first, fileItem(@"/tmp/日本.txt")]], "offer");
    return (id<NSDraggingInfo>)sender;
}

struct Receiver {
    int enters{}, moves{}, leaves{}, texts{}, files{}, paths{};
    bool reject{}, chooseText{};

    void drop(const DragDropEvent& event) {
        require(event.x == 24 && event.y == 32, "view coordinates");
        require(*event.chosenAction == DragAction::Copy, "copy action");
        require(event.payload.entries.size() == 1, "single representation");
        const auto& entry = event.payload.entries.front();
        const std::string data(entry.bytes.begin(), entry.bytes.end());
        if (chooseText) {
            require(entry.mimeType == "text/plain" && data == "café 日本", "text payload");
            *event.chosenAction = DragAction::None;
            ++texts;
        } else {
            require(entry.mimeType == "text/uri-list", "file format");
            require(data == "file:///tmp/A%20%231.txt\r\nfile:///tmp/%E6%97%A5%E6%9C%AC.txt\r\n", "URI list");
            ++files;
        }
    }

    void receive(const PlatformEvent& event) {
        if (auto* enter = std::get_if<DragEnterEvent>(&event)) {
            require(enter->allowedActions == DragAction::Copy, "source operations");
            require(std::ranges::find(enter->mimeTypes, "text/plain") != enter->mimeTypes.end(), "text offer");
            require(std::ranges::find(enter->mimeTypes, "text/uri-list") != enter->mimeTypes.end(), "file offer");
            ++enters;
        }
        if (auto* move = std::get_if<DragMoveEvent>(&event)) {
            *move->chosenAction = reject ? DragAction::Move : DragAction::Copy;
            *move->chosenMime = chooseText ? "text/plain" : "text/uri-list";
            ++moves;
        }
        if (std::holds_alternative<DragLeaveEvent>(event)) ++leaves;
        if (auto* payload = std::get_if<DragDropEvent>(&event)) drop(*payload);
        if (auto* file = std::get_if<FileDropEvent>(&event)) {
            require(file->paths == std::vector<std::string>{"/tmp/A #1.txt", "/tmp/日本.txt"}, "file paths");
            ++paths;
        }
    }
};

void exercise(id<NSDraggingDestination> view, id<NSDraggingInfo> drag, Receiver& events) {
    events.reject = true;
    require([view draggingEntered:drag] == NSDragOperationCopy, "enter");
    require([view draggingUpdated:drag] == NSDragOperationNone, "disallowed move");
    require(![view performDragOperation:drag], "rejected drop");
    require(events.leaves == 1 && !events.files, "rejection cleanup");

    events.reject = false;
    require([view draggingEntered:drag] == NSDragOperationCopy, "re-enter");
    [view draggingExited:drag];
    [view draggingExited:drag];
    require(![view performDragOperation:drag] && events.leaves == 2, "cancel once");

    events.chooseText = true;
    require([view draggingEntered:drag] == NSDragOperationCopy, "text enter");
    require([view draggingUpdated:drag] == NSDragOperationCopy, "choose text");
    require(![view performDragOperation:drag] && events.texts == 1, "text veto");

    events.chooseText = false;
    require([view draggingEntered:drag] == NSDragOperationCopy, "file enter");
    require([view draggingUpdated:drag] == NSDragOperationCopy, "choose files");
    require([view performDragOperation:drag], "file acceptance");
    require(![view performDragOperation:drag], "duplicate drop");
    [view draggingExited:drag];
}

void run() {
    nuski::EventLoop loop;
    Receiver events;
    WindowConfig config;
    config.visible = false;
    auto window = Window::createNative(config, loop);
    require(bool(window), "native window");
    auto* view = (__bridge NSView<NSDraggingDestination>*)window->accessibilityHost();
    require(view.window && !view.window.isVisible, "hidden view");
    window->setPlatformEventCallback([&](const PlatformEvent& event) { events.receive(event); });
    auto drag = offer(view);
    exercise(view, drag, events);
    [drag.draggingPasteboard releaseGlobally];
    require(events.files == 1 && events.paths == 0, "file notification queued");
    loop.pumpNonBlocking();
    require(events.enters == 4 && events.moves == 3 && events.leaves == 2, "negotiation counts");
    require(events.texts == 1 && events.files == 1 && events.paths == 1, "one accepted delivery");
}
} // namespace

int main() {
    @autoreleasepool {
        run();
    }
}
