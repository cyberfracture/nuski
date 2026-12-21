// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#import <AppKit/AppKit.h>
#include <nuski/desktop/tray.h>
#include <cstring>
#include <utility>

using nuski::desktop::SystemTrayIcon;

@interface NuskiTrayTarget : NSObject
@property(nonatomic, assign) SystemTrayIcon* icon;
@property(nonatomic, strong) NSMenu* menu;
@end

@implementation NuskiTrayTarget
- (void)activate:(NSStatusBarButton*)button {
    if (self.menu && NSApp.currentEvent.type == NSEventTypeRightMouseUp) {
        [self.menu popUpMenuPositioningItem:nil atLocation:NSZeroPoint inView:button];
    } else if (self.icon) {
        self.icon->activated.emit();
    }
}
- (void)selectAction:(NSMenuItem*)item {
    NSString* key = item.representedObject;
    if (self.icon && key)
        self.icon->menuActionTriggered.emit(key.UTF8String);
}
@end

namespace nuski::desktop {
namespace {
NSImage* trayImage(const gfx::Image& image) {
    if (image.pixels.empty() || image.width > 128 || image.height > 128 ||
        image.pixels.size() != image.width * image.height * 4)
        return nil;
    auto rep = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:nullptr
        pixelsWide:image.width pixelsHigh:image.height bitsPerSample:8 samplesPerPixel:4
        hasAlpha:YES isPlanar:NO colorSpaceName:NSDeviceRGBColorSpace
        bitmapFormat:NSBitmapFormatAlphaNonpremultiplied bytesPerRow:image.width * 4 bitsPerPixel:32];
    if (!rep.bitmapData)
        return nil;
    std::memcpy(rep.bitmapData, image.pixels.data(), image.pixels.size());
    auto result = [[NSImage alloc] initWithSize:NSMakeSize(18, 18)];
    [result addRepresentation:rep];
    return result;
}

NSMenu* makeMenu(NuskiTrayTarget* target, const std::vector<TrayAction>& actions) {
    if (actions.empty())
        return nil;
    NSMenu* menu = [[NSMenu alloc] initWithTitle:@""];
    for (auto& action : actions) {
        NSString* label = [NSString stringWithUTF8String:action.label.c_str()];
        if (!label)
            continue;
        auto item = [menu addItemWithTitle:label action:@selector(selectAction:) keyEquivalent:@""];
        item.target = target;
        item.representedObject = [NSString stringWithUTF8String:action.id.c_str()];
    }
    return menu;
}
} // namespace

struct SystemTrayIcon::Impl {
    NSStatusItem* status{};
    NuskiTrayTarget* target{};
    Impl(SystemTrayIcon& icon, const TrayOptions& options) {
        if (!NSApp)
            return;
        status = [NSStatusBar.systemStatusBar statusItemWithLength:NSVariableStatusItemLength];
        target = [NuskiTrayTarget new];
        target.icon = &icon;
        target.menu = makeMenu(target, options.menu);
        auto button = status.button;
        button.target = target;
        button.action = @selector(activate:);
        [button sendActionOn:NSEventMaskLeftMouseUp | NSEventMaskRightMouseUp];
        button.toolTip = [NSString stringWithUTF8String:options.title.c_str()];
        button.image = trayImage(options.icon);
        if (!button.image)
            button.title = button.toolTip.length ? button.toolTip : @"Nuski";
    }
    ~Impl() {
        target.icon = nullptr;
        if (status)
            [NSStatusBar.systemStatusBar removeStatusItem:status];
    }
};

SystemTrayIcon::SystemTrayIcon(EventLoop&, TrayOptions options)
    : impl_(std::make_unique<Impl>(*this, options)) {}
SystemTrayIcon::~SystemTrayIcon() = default;
bool SystemTrayIcon::isAvailable() const noexcept { return impl_->status.button != nil; }
} // namespace nuski::desktop
