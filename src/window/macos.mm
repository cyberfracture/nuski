// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#ifdef __APPLE__
#define NUSKI_WINDOW_BASE_ONLY
#include "headless.cpp"

#import <AppKit/AppKit.h>
#import <CoreFoundation/CoreFoundation.h>
#import <QuartzCore/CAMetalLayer.h>
#import <QuartzCore/CATransaction.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>

namespace nuski::window {
void readCocoaTheme(SystemThemeInfo& info);
namespace detail {
class CocoaWindow;
}
} // namespace nuski::window

using namespace nuski::window;

namespace {
constexpr short kWakeEventSubtype = 0x4E53;
constexpr NSInteger kWakeEventMagic = 0x4E55534B;
constexpr std::size_t kMaxDropPaths = 4096u;

NSString* cocoaString(std::string_view value) {
    NSString* s = [[NSString alloc] initWithBytes:value.data() length:value.size() encoding:NSUTF8StringEncoding];
    return s ? s : @"";
}
std::string stringBytes(NSString* value) {
    NSData* data = [value dataUsingEncoding:NSUTF8StringEncoding];
    if (!data.length) return {};
    return {static_cast<const char*>(data.bytes), data.length};
}
NSString* plainString(id value) {
    return [value isKindOfClass:[NSAttributedString class]] ? [value string] : value;
}
std::uint8_t modifiers(NSEvent* event) {
    constexpr NSEventModifierFlags masks[]{NSEventModifierFlagShift, NSEventModifierFlagControl,
                                          NSEventModifierFlagOption, NSEventModifierFlagCommand};
    std::uint8_t result{};
    for (int i = 0; i < 4; ++i)
        if (event.modifierFlags & masks[i]) result |= 1u << i;
    return result;
}
Key characterKey(NSString* text) {
    if (!text.length) return Key::Unknown;
    auto c = [text characterAtIndex:0];
    if (c >= 'a' && c <= 'z') return Key(unsigned(Key::A) + c - 'a');
    if (c >= '0' && c <= '9') return Key(unsigned(Key::Digit0) + c - '0');
    if (c >= NSF1FunctionKey && c <= NSF12FunctionKey) return Key(unsigned(Key::F1) + c - NSF1FunctionKey);
    return Key::Unknown;
}
Key physicalKey(unsigned short code) {
    constexpr std::pair<unsigned short, Key> kAnsi[]{
        {0x00, Key::A}, {0x0B, Key::B}, {0x08, Key::C}, {0x02, Key::D}, {0x0E, Key::E},
        {0x03, Key::F}, {0x05, Key::G}, {0x04, Key::H}, {0x22, Key::I}, {0x26, Key::J},
        {0x28, Key::K}, {0x25, Key::L}, {0x2E, Key::M}, {0x2D, Key::N}, {0x1F, Key::O},
        {0x23, Key::P}, {0x0C, Key::Q}, {0x0F, Key::R}, {0x01, Key::S}, {0x11, Key::T},
        {0x20, Key::U}, {0x09, Key::V}, {0x0D, Key::W}, {0x07, Key::X}, {0x10, Key::Y},
        {0x06, Key::Z}, {0x1D, Key::Digit0}, {0x12, Key::Digit1}, {0x13, Key::Digit2},
        {0x14, Key::Digit3}, {0x15, Key::Digit4}, {0x17, Key::Digit5}, {0x16, Key::Digit6},
        {0x1A, Key::Digit7}, {0x1C, Key::Digit8}, {0x19, Key::Digit9},
        {0x52, Key::Digit0}, {0x53, Key::Digit1}, {0x54, Key::Digit2}, {0x55, Key::Digit3},
        {0x56, Key::Digit4}, {0x57, Key::Digit5}, {0x58, Key::Digit6}, {0x59, Key::Digit7},
        {0x5B, Key::Digit8}, {0x5C, Key::Digit9},
    };
    for (auto [vk, key] : kAnsi) {
        if (code == vk) return key;
    }
    return Key::Unknown;
}
Key keyName(NSEvent* event) {
    constexpr std::pair<unsigned,Key> special[]{
        {53,Key::Escape},{36,Key::Return},{76,Key::Return},{48,Key::Tab},{51,Key::Backspace},
        {117,Key::Delete},{49,Key::Space},{123,Key::Left},{124,Key::Right},{126,Key::Up},
        {125,Key::Down},{115,Key::Home},{119,Key::End},{116,Key::PageUp},{121,Key::PageDown}};
    for (auto [code,key] : special)
        if (event.keyCode == code) return key;
    if (const Key mapped = characterKey(event.charactersIgnoringModifiers.lowercaseString);
        mapped != Key::Unknown) {
        return mapped;
    }
    return physicalKey(event.keyCode);
}
std::string filterCocoaText(NSString* text) {
    if (!text.length) return {};
    std::vector<unichar> units;
    units.reserve(text.length);
    for (NSUInteger i = 0; i < text.length; ++i) {
        const unichar ch = [text characterAtIndex:i];
        if (ch < 0x20u || ch == 0x7Fu || (ch >= 0xF700u && ch <= 0xF8FFu)) continue;
        units.push_back(ch);
    }
    if (units.empty()) return {};
    NSString* clean = [[NSString alloc] initWithCharacters:units.data() length:units.size()];
    return stringBytes(clean);
}
bool validCocoaSize(NSSize size) noexcept {
    return std::isfinite(size.width) && std::isfinite(size.height) &&
           size.width > 0.0 && size.height > 0.0;
}

bool isWakeEvent(NSEvent* event) {
    return event.type == NSEventTypeApplicationDefined &&
           event.subtype == kWakeEventSubtype &&
           event.data1 == kWakeEventMagic;
}

void postWakeEvent() {
    if (!NSApp) return;
    NSEvent* event = [NSEvent otherEventWithType:NSEventTypeApplicationDefined
                                        location:NSZeroPoint
                                   modifierFlags:0
                                       timestamp:0
                                    windowNumber:0
                                         context:nil
                                         subtype:kWakeEventSubtype
                                           data1:kWakeEventMagic
                                           data2:0];
    if (event) [NSApp postEvent:event atStart:NO];
}

void dispatchCocoaEvent(NSEvent* event) {
    if (event && !isWakeEvent(event)) [NSApp sendEvent:event];
}

struct CocoaWakeState {
    std::mutex mutex;
    CFRunLoopRef runLoop{};
    CFRunLoopSourceRef source{};
    nuski::WakeCoalescer coalescer;
    bool closed{false};

    CocoaWakeState() {
        runLoop = CFRunLoopGetMain();
        if (!runLoop) return;
        CFRetain(runLoop);
        CFRunLoopSourceContext ctx{};
        ctx.version = 0;
        ctx.info = this;
        ctx.perform = &performWake;
        source = CFRunLoopSourceCreate(kCFAllocatorDefault, 0, &ctx);
        if (source) CFRunLoopAddSource(runLoop, source, kCFRunLoopCommonModes);
    }
    ~CocoaWakeState() { close(); }
    CocoaWakeState(const CocoaWakeState&) = delete;
    CocoaWakeState& operator=(const CocoaWakeState&) = delete;

    static void performWake(void*) {
        @autoreleasepool {
            postWakeEvent();
        }
    }

    void wake() noexcept {
        if (!coalescer.request()) return;
        std::lock_guard<std::mutex> lock(mutex);
        if (closed || !source || !runLoop) return;
        CFRunLoopSourceSignal(source);
        CFRunLoopWakeUp(runLoop);
    }

    void close() noexcept {
        CFRunLoopRef rl{};
        CFRunLoopSourceRef src{};
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (closed) return;
            closed = true;
            rl = std::exchange(runLoop, nullptr);
            src = std::exchange(source, nullptr);
        }
        if (src) {
            if (rl) CFRunLoopRemoveSource(rl, src, kCFRunLoopCommonModes);
            CFRunLoopSourceInvalidate(src);
            CFRelease(src);
        }
        if (rl) CFRelease(rl);
    }
};

void drainEvents() {
    while (NSEvent* event = [NSApp nextEventMatchingMask:NSEventMaskAny untilDate:[NSDate distantPast]
                                                  inMode:NSDefaultRunLoopMode dequeue:YES])
        dispatchCocoaEvent(event);
}

void cocoaWaitHook(CocoaWakeState& state, int timeoutMs, std::function<bool()> hasPending) {
    @autoreleasepool {
        drainEvents();
        state.coalescer.consume();
        if (!hasPending() && timeoutMs != 0) {
            NSDate* limit = timeoutMs < 0
                ? [NSDate distantFuture]
                : [NSDate dateWithTimeIntervalSinceNow:double(timeoutMs) / 1000.0];
            if (NSEvent* event = [NSApp nextEventMatchingMask:NSEventMaskAny untilDate:limit
                                                       inMode:NSDefaultRunLoopMode dequeue:YES]) {
                dispatchCocoaEvent(event);
                drainEvents();
            }
        }
        state.coalescer.consume();
        [NSApp updateWindows];
    }
}

struct CocoaSession {
    nuski::EventLoop& loop;
    std::shared_ptr<CocoaWakeState> wake = std::make_shared<CocoaWakeState>();

    explicit CocoaSession(nuski::EventLoop& owner) : loop(owner) {}
    bool init() {
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
        if (!NSApp.isRunning) [NSApp finishLaunching];
        loop.setWaitHook(
            [state = wake](int timeoutMs, std::function<bool()> hasPending) {
                cocoaWaitHook(*state, timeoutMs, std::move(hasPending));
            },
            [state = wake] { state->wake(); });
        return true;
    }
    ~CocoaSession() {
        loop.setWaitHook({}, {});
        wake->close();
    }
};

std::vector<std::string> droppedFilePaths(NSPasteboard* pasteboard) {
    if (!pasteboard) return {};
    NSDictionary* opts = @{NSPasteboardURLReadingFileURLsOnlyKey: @YES};
    NSArray* items = [pasteboard readObjectsForClasses:@[[NSURL class]] options:opts];
    std::vector<std::string> paths;
    for (NSURL* url in items) {
        if (paths.size() >= kMaxDropPaths) break;
        if ([url isKindOfClass:[NSURL class]] && url.isFileURL && url.path.length) {
            paths.push_back(stringBytes(url.path));
        }
    }
    return paths;
}

std::string_view cocoaExtension(std::string_view ext) {
    if (ext.starts_with("*.")) ext.remove_prefix(2);
    else if (ext.starts_with('.')) ext.remove_prefix(1);
    if (ext.empty() || ext.find('*') != std::string_view::npos) return {};
    return ext;
}

void applyCocoaFilters(NSSavePanel* panel, const std::vector<FileFilter>& filters) {
    if (filters.empty()) return;
    NSMutableArray<NSString*>* types = [NSMutableArray array];
    for (const auto& filter : filters) {
        for (const auto& ext : filter.extensions) {
            const auto clean = cocoaExtension(ext);
            if (clean.empty()) {
                if (ext.find('*') != std::string_view::npos) return;
                continue;
            }
            [types addObject:cocoaString(clean)];
        }
    }
    if (!types.count) return;
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    panel.allowedFileTypes = types;
#pragma clang diagnostic pop
}

void configureSavePanel(NSSavePanel* panel, const FileDialogOptions& options,
                        bool withDefaultName, bool withFilters) {
    if (!options.title.empty()) panel.title = cocoaString(options.title);
    if (!options.initialDir.empty()) {
        panel.directoryURL = [NSURL fileURLWithPath:cocoaString(options.initialDir) isDirectory:YES];
    }
    if (withDefaultName && !options.defaultName.empty()) {
        panel.nameFieldStringValue = cocoaString(options.defaultName);
    }
    if (withFilters) applyCocoaFilters(panel, options.filters);
}

void useColor(nuski::Color& target, NSColor* color) {
    NSColor* rgb = [color colorUsingColorSpace:[NSColorSpace sRGBColorSpace]];
    if (!rgb) return;
    auto byte = [](CGFloat c) { return std::uint8_t(std::round(std::clamp(double(c),0.,1.) * 255)); };
    target = {byte(rgb.redComponent),byte(rgb.greenComponent),byte(rgb.blueComponent),255};
}

void readCocoaColors(SystemThemeInfo& info) {
    useColor(info.windowBg, NSColor.windowBackgroundColor);
    useColor(info.surfaceBg, NSColor.textBackgroundColor);
    useColor(info.text, NSColor.labelColor);
    useColor(info.muted, NSColor.secondaryLabelColor);
    useColor(info.accent, NSColor.controlAccentColor);
    info.dark = nuski::relativeLuminance(info.windowBg) < 0.18;
    NSFont* font = [NSFont systemFontOfSize:0];
    info.uiFontFamily = stringBytes(font.familyName);
    info.uiFontSizePt = font.pointSize;
}

void readCocoaThemeForAppearance(SystemThemeInfo& info, NSAppearance* appearance) {
    @autoreleasepool {
        NSAppearance* target = appearance ? appearance : NSApp.effectiveAppearance;
        if (!target) target = [NSAppearance currentDrawingAppearance];
        SystemThemeInfo* out = &info;
        if (target) {
            [target performAsCurrentDrawingAppearance:^{
                readCocoaColors(*out);
            }];
        } else {
            readCocoaColors(*out);
        }
    }
}
} // namespace

@interface NuskiView : NSView <NSTextInputClient, NSWindowDelegate, NSDraggingDestination>
@property(nonatomic, assign) nuski::window::detail::CocoaWindow* owner;
@property(nonatomic, strong) CAMetalLayer* metal;
@property(nonatomic, strong) NSTrackingArea* tracking;
@property(nonatomic, copy) NSString* marked;
@property(nonatomic) NSRange selection;
@property(nonatomic) NSRect caret;
@property(nonatomic) BOOL imeMarked;
@property(nonatomic) std::uint8_t lastMods;
- (void)updateSize;
@end

namespace nuski::window::detail {
class CocoaWindow final : public HeadlessWindow {
    NSWindow* window{};
    NuskiView* view{};
    std::shared_ptr<CocoaSession> session_;
    bool minimized_{};
    bool fullscreen_{};
    std::uint64_t ownedClipboardToken_{};

    void recordClipboardWrite(bool success) {
        ownsClipboard_ = success;
        ownedClipboardToken_ = success ? clipboardChangeToken() : 0;
    }

public:
    CocoaWindow(const WindowConfig& config, EventLoop& loop) : HeadlessWindow(config, &loop) {}
    ~CocoaWindow() override {
        dismissChildren();
        detachLifetime();
        view.owner = nullptr;
        window.delegate = nil;
        [window.parentWindow removeChildWindow:window];
        [window close];
    }
    std::unique_ptr<HeadlessWindow> makePopup(const WindowConfig& c, const PopupConfig& config,
                                              EventLoop& loop) const override {
        @autoreleasepool {
            auto child = std::make_unique<CocoaWindow>(c, loop);
            if (!child->init(window, &config)) return {};
            return child;
        }
    }
    void positionPanel(NSWindow* parent, const PopupConfig& config) {
        NSView* contentView = parent.contentView;
        NSRect bounds = [contentView convertRect:contentView.bounds toView:nil];
        NSRect content = [parent convertRectToScreen:bounds];
        NSScreen* screen = parent.screen ? parent.screen : NSScreen.mainScreen;
        NSRect area = screen.visibleFrame;
        popupRect_ = placePopup(config, {float(NSMinX(area) - NSMinX(content)),
                                         float(NSMaxY(content) - NSMaxY(area)),
                                         float(NSWidth(area)), float(NSHeight(area))});
        [window setFrameTopLeftPoint:NSMakePoint(NSMinX(content) + popupRect_->x,
                                                 NSMaxY(content) - popupRect_->y)];
        [parent addChildWindow:window ordered:NSWindowAbove];
    }
    bool init(NSWindow* parent = nil, const PopupConfig* popup = nullptr) {
        session_ = sessionFor<CocoaSession>(*loop_);
        NSWindowStyleMask style = config_.decorated ?
            NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable :
            NSWindowStyleMaskBorderless;
        if (config_.resizable) style |= NSWindowStyleMaskResizable;
        NSRect bounds = NSMakeRect(0,0,logicalWidth(),logicalHeight());
        if (parent) {
            window = [[NSPanel alloc] initWithContentRect:bounds styleMask:NSWindowStyleMaskBorderless
                                                  backing:NSBackingStoreBuffered defer:NO];
        } else {
            window = [[NSWindow alloc] initWithContentRect:bounds styleMask:style
                                                   backing:NSBackingStoreBuffered defer:NO];
        }
        if (!window) return false;
        window.releasedWhenClosed = NO;
        window.contentMinSize = NSMakeSize(config_.minWidth,config_.minHeight);
        window.acceptsMouseMovedEvents = YES;
        window.title = cocoaString(config_.title);
        view = [[NuskiView alloc] initWithFrame:bounds];
        view.owner = this;
        view.wantsLayer = YES;
        view.metal = [CAMetalLayer layer];
        view.metal.opaque = NO;
        [view.layer addSublayer:view.metal];
        [view registerForDraggedTypes:@[NSPasteboardTypeFileURL]];
        window.contentView = view;
        window.delegate = view;
        [window makeFirstResponder:view];
        if (parent) positionPanel(parent, *popup);
        else [window center];
        [view updateSize];
        if (window.styleMask & NSWindowStyleMaskTitled) decorationMode_ = WindowDecorationMode::System;
        attach(SurfaceKind::Cocoa, nullptr, (__bridge void*)view.metal);
        if (config_.visible) show();
        return true;
    }
    void notifyMiniaturized(bool minimized) {
        minimized_ = minimized;
        const bool maximized = !minimized_ && !fullscreen_ && window && window.isZoomed != NO;
        emitWindowState({minimized_, maximized, fullscreen_});
    }
    void notifyFullscreen(bool fullscreen) {
        fullscreen_ = fullscreen;
        const bool maximized = !minimized_ && !fullscreen_ && window && window.isZoomed != NO;
        emitWindowState({minimized_, maximized, fullscreen_});
    }
    bool isVisible() const noexcept override {
        return HeadlessWindow::isVisible() && (window.isVisible || window.isMiniaturized);
    }
    bool isExposed() const noexcept override {
        return isVisible() && !window.isMiniaturized &&
               (window.occlusionState & NSWindowOcclusionStateVisible) != 0;
    }
    gfx::RectF availableWorkArea() const noexcept override {
        NSScreen* screen = window.screen ? window.screen : NSScreen.mainScreen;
        if (!screen) return Window::availableWorkArea();
        const NSRect area = screen.visibleFrame;
        // AppKit's desktop origin is at the bottom left of the primary screen.
        NSScreen* primary = NSScreen.screens.firstObject;
        return {float(NSMinX(area)), float(NSMaxY(primary.frame) - NSMaxY(area)),
                float(NSWidth(area)), float(NSHeight(area))};
    }
    void show() override {
        if (isClosed()) return;
        if (popupRect_) [window orderFront:nil];
        else [window makeKeyAndOrderFront:nil];
        HeadlessWindow::show();
    }
    void hide() override {
        HeadlessWindow::hide();
        if (isClosed()) [window.parentWindow removeChildWindow:window];
        [window orderOut:nil];
    }
    void minimize() override {
        if (isClosed() || !window) return;
        [window miniaturize:nil];
    }
    void setMaximized(bool maximized) override {
        if (isClosed() || !window) return;
        const bool zoomed = window.isZoomed != NO;
        if (maximized != zoomed) [window zoom:nil];
        HeadlessWindow::setMaximized(maximized);
    }
    void setFullscreen(bool fullscreen) override {
        if (isClosed() || !window) return;
        const bool active = (window.styleMask & NSWindowStyleMaskFullScreen) != 0;
        if (fullscreen != active) [window toggleFullScreen:nil];
    }
    void activate(std::string_view) override {
        [NSApp activateIgnoringOtherApps:YES];
        show();
    }
    void setTitle(std::string_view value) override { window.title = cocoaString(value); }
    void setIcon(std::span<const gfx::Image> icons) override {
        const gfx::Image* largest{};
        for (const auto& icon : icons) {
            if (validIcon(icon) && (!largest || icon.pixels.size() > largest->pixels.size()))
                largest = &icon;
        }
        if (!largest) {
            [NSApp setApplicationIconImage:nil];
            return;
        }
        @autoreleasepool {
            NSBitmapImageRep* rep = [[NSBitmapImageRep alloc]
                initWithBitmapDataPlanes:nullptr pixelsWide:largest->width pixelsHigh:largest->height
                bitsPerSample:8 samplesPerPixel:4 hasAlpha:YES isPlanar:NO
                colorSpaceName:NSDeviceRGBColorSpace bitmapFormat:NSBitmapFormatAlphaNonpremultiplied
                bytesPerRow:largest->width * 4u bitsPerPixel:32];
            if (!rep.bitmapData) return;
            std::memcpy(rep.bitmapData, largest->pixels.data(), largest->pixels.size());
            NSImage* image = [[NSImage alloc] initWithSize:NSMakeSize(largest->width, largest->height)];
            [image addRepresentation:rep];
            [NSApp setApplicationIconImage:image];
        }
    }
    void setCursor(CursorShape shape) override {
        NSCursor* cursors[]{NSCursor.arrowCursor,NSCursor.pointingHandCursor,NSCursor.IBeamCursor,
            NSCursor.openHandCursor,NSCursor.closedHandCursor,NSCursor.resizeLeftRightCursor,
            NSCursor.resizeUpDownCursor};
        if (unsigned(shape) < std::size(cursors)) [cursors[unsigned(shape)] set];
    }
    void setImeCursorRect(gfx::RectF r) override {
        view.caret = NSMakeRect(r.x,r.y,r.width,r.height);
        [view.inputContext invalidateCharacterCoordinates];
    }
    void setClipboardText(std::string_view value) override {
        @autoreleasepool {
            auto board = [NSPasteboard generalPasteboard];
            [board clearContents];
            recordClipboardWrite([board setString:cocoaString(value) forType:NSPasteboardTypeString]);
        }
    }
    std::uint64_t clipboardChangeToken() const override {
        @autoreleasepool {
            return static_cast<std::uint64_t>([NSPasteboard generalPasteboard].changeCount) + 1u;
        }
    }
    bool ownsClipboard(std::uint64_t expectedToken) const override {
        return expectedToken != 0 && ownsClipboard_ && expectedToken == ownedClipboardToken_ &&
               clipboardChangeToken() == expectedToken;
    }
    bool clearClipboard(std::uint64_t expectedToken) override {
        @autoreleasepool {
            auto board = [NSPasteboard generalPasteboard];
            if (!ownsClipboard(expectedToken)) return false;
            [board clearContents];
            ownsClipboard_ = false;
            return true;
        }
    }
    std::string clipboardText() const override {
        @autoreleasepool {
            return stringBytes([[NSPasteboard generalPasteboard] stringForType:NSPasteboardTypeString]);
        }
    }
    void setClipboardImage(const gfx::Image& image) override {
        @autoreleasepool {
            auto png = gfx::encodePng(image);
            ClipboardWipe wipePng{png};
            if (png.empty()) return;
            NSData* data = [NSData dataWithBytes:png.data() length:png.size()];
            auto board = [NSPasteboard generalPasteboard];
            [board clearContents];
            recordClipboardWrite([board setData:data forType:NSPasteboardTypePNG]);
        }
    }
    std::optional<gfx::Image> clipboardImage() const override {
        @autoreleasepool {
            constexpr std::size_t kMaxClipboardImageBytes = 16u * 1024u * 1024u;
            NSData* data = [[NSPasteboard generalPasteboard] dataForType:NSPasteboardTypePNG];
            if (!data.length || data.length > kMaxClipboardImageBytes) return {};
            return gfx::decodePng({static_cast<const std::uint8_t*>(data.bytes), data.length});
        }
    }
    bool commitSoftwarePixels(std::span<const std::uint8_t> bytes, unsigned w, unsigned h) override {
        if (!validFrame(bytes, w, h)) return false;
        NSData* copy = [NSData dataWithBytes:bytes.data() length:bytes.size()];
        auto provider = CGDataProviderCreateWithCFData((__bridge CFDataRef)copy);
        auto space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        auto image = CGImageCreate(w,h,8,32,w * 4,space,
            static_cast<CGBitmapInfo>(kCGBitmapByteOrder32Little) |
                static_cast<CGBitmapInfo>(kCGImageAlphaPremultipliedFirst),
            provider,nullptr,false,
            kCGRenderingIntentDefault);
        view.layer.contents = (__bridge id)image;
        CGColorSpaceRelease(space);
        CGDataProviderRelease(provider);
        if (!image) return false;
        CGImageRelease(image);
        return true;
    }
    bool commitSoftwarePixels(std::span<const std::uint8_t> bytes, unsigned w, unsigned h,
                              std::span<const gfx::RectF> damage) override {
        (void)damage;
        return commitSoftwarePixels(bytes, w, h);
    }
};
} // namespace nuski::window::detail

@implementation NuskiView
- (BOOL)acceptsFirstResponder { return YES; }
- (BOOL)isFlipped { return YES; }
- (BOOL)windowShouldClose:(NSWindow*)sender {
    // The shared close path handles the veto and orders out an accepted
    // window. Keep native destruction tied to the C++ owner's lifetime.
    (void)sender;
    if (_owner) _owner->close();
    return NO;
}
- (void)windowDidBecomeKey:(NSNotification*)notification {
    if (_owner) _owner->injectEvent(FocusEvent{true});
}
- (void)windowDidResignKey:(NSNotification*)notification {
    (void)notification;
    _lastMods = 0;
    if (_marked.length) {
        [self.inputContext discardMarkedText];
        [self unmarkText];
    }
    if (_owner) _owner->injectEvent(FocusEvent{false});
}
- (void)windowDidMiniaturize:(NSNotification*)notification {
    if (_owner) _owner->notifyMiniaturized(true);
}
- (void)windowDidDeminiaturize:(NSNotification*)notification {
    if (_owner) _owner->notifyMiniaturized(false);
}
- (void)windowDidEnterFullScreen:(NSNotification*)notification {
    if (_owner) _owner->notifyFullscreen(true);
}
- (void)windowDidExitFullScreen:(NSNotification*)notification {
    if (_owner) _owner->notifyFullscreen(false);
}
- (void)updateSize {
    if (!_owner || !self.window) return;
    const NSSize size = self.bounds.size;
    const float rawScale = float(self.window.backingScaleFactor);
    if (!validCocoaSize(size) || !std::isfinite(rawScale) || rawScale <= 0.f) return;
    const float scale = detail::validScale(rawScale);
    const NSSize backing = [self convertSizeToBacking:size];
    if (!validCocoaSize(backing)) return;
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    _metal.frame = self.bounds;
    _metal.contentsScale = scale;
    _metal.drawableSize = backing;
    self.layer.contentsScale = scale;
    [CATransaction commit];
    const auto logW = std::max(1u, unsigned(std::round(size.width)));
    const auto logH = std::max(1u, unsigned(std::round(size.height)));
    const auto physW = std::max(1u, unsigned(std::round(backing.width)));
    const auto physH = std::max(1u, unsigned(std::round(backing.height)));
    _owner->injectEvent(ResizeEvent{logW, logH, physW, physH, scale});
    _owner->requestFrame();
}
- (void)windowDidResize:(NSNotification*)notification { [self updateSize]; }
- (void)windowDidChangeBackingProperties:(NSNotification*)notification { [self updateSize]; }
- (void)updateTrackingAreas {
    [super updateTrackingAreas];
    if (_tracking) [self removeTrackingArea:_tracking];
    NSTrackingAreaOptions opts = NSTrackingMouseEnteredAndExited | NSTrackingActiveAlways |
                                 NSTrackingInVisibleRect;
    _tracking = [[NSTrackingArea alloc] initWithRect:NSZeroRect options:opts owner:self userInfo:nil];
    [self addTrackingArea:_tracking];
}
- (void)mouseExited:(NSEvent*)event {
    if (!_owner) return;
    if ([NSEvent pressedMouseButtons] == 0) {
        _owner->injectEvent(PointerMoveEvent{-1e9f, -1e9f, modifiers(event)});
    }
    _owner->injectPlatformEvent(PointerLeaveEvent{});
}
- (void)viewDidChangeEffectiveAppearance {
    [super viewDidChangeEffectiveAppearance];
    if (!_owner) return;
    SystemThemeInfo info;
    readCocoaThemeForAppearance(info, self.effectiveAppearance);
    _owner->injectPlatformEvent(ThemeChangedEvent{
        info.dark,
        nuski::SystemPalette{info.dark, info.windowBg, info.surfaceBg, info.text, info.muted,
                             info.accent},
    });
}
- (NSDragOperation)draggingEntered:(id<NSDraggingInfo>)sender {
    NSPasteboard* board = [sender draggingPasteboard];
    NSDictionary* opts = @{NSPasteboardURLReadingFileURLsOnlyKey: @YES};
    return [board canReadObjectForClasses:@[[NSURL class]] options:opts]
        ? NSDragOperationCopy
        : NSDragOperationNone;
}
- (BOOL)performDragOperation:(id<NSDraggingInfo>)sender {
    if (!_owner) return NO;
    auto paths = droppedFilePaths([sender draggingPasteboard]);
    if (paths.empty()) return NO;
    NSPoint p = [self convertPoint:[sender draggingLocation] fromView:nil];
    _owner->injectPlatformEvent(FileDropEvent{float(p.x), float(p.y), std::move(paths)});
    return YES;
}

- (void)mouseMoved:(NSEvent*)event {
    NSPoint p = [self convertPoint:event.locationInWindow fromView:nil];
    if (_owner) _owner->injectEvent(PointerMoveEvent{float(p.x),float(p.y),modifiers(event)});
}
- (void)mouseDragged:(NSEvent*)event { [self mouseMoved:event]; }
- (void)rightMouseDragged:(NSEvent*)event { [self mouseMoved:event]; }
- (void)otherMouseDragged:(NSEvent*)event { [self mouseMoved:event]; }
- (void)button:(NSEvent*)event down:(BOOL)down {
    NSPoint p = [self convertPoint:event.locationInWindow fromView:nil];
    constexpr MouseButton buttons[]{MouseButton::Left,MouseButton::Right,MouseButton::Middle};
    if (!_owner || NSUInteger(event.buttonNumber) >= 3) return;
    _owner->injectEvent(PointerButtonEvent{float(p.x),float(p.y),buttons[event.buttonNumber],
        down != NO,modifiers(event),std::uint8_t(event.clickCount)});
}
- (void)mouseDown:(NSEvent*)event { [self button:event down:YES]; }
- (void)mouseUp:(NSEvent*)event { [self button:event down:NO]; }
- (void)rightMouseDown:(NSEvent*)event { [self button:event down:YES]; }
- (void)rightMouseUp:(NSEvent*)event { [self button:event down:NO]; }
- (void)otherMouseDown:(NSEvent*)event { [self button:event down:YES]; }
- (void)otherMouseUp:(NSEvent*)event { [self button:event down:NO]; }
- (void)scrollWheel:(NSEvent*)event {
    if (!_owner) return;
    const float mult = event.hasPreciseScrollingDeltas ? 1.f : 10.f;
    const float dx = -float(event.scrollingDeltaX) * mult;
    const float dy = -float(event.scrollingDeltaY) * mult;
    if (dx == 0.f && dy == 0.f) return;
    NSPoint p = [self convertPoint:event.locationInWindow fromView:nil];
    _owner->injectEvent(ScrollEvent{float(p.x), float(p.y), dx, dy, modifiers(event)});
}
- (void)flagsChanged:(NSEvent*)event {
    if (!_owner) return;
    const auto mods = modifiers(event);
    const auto changed = static_cast<std::uint8_t>(mods ^ _lastMods);
    _lastMods = mods;
    if (!changed) return;
    const bool down = (mods & changed) != 0;
    _owner->injectEvent(KeyEvent{Key::Unknown, event.keyCode, down, false, mods, {}});
}
- (void)keyDown:(NSEvent*)event {
    if (!_owner) return;
    const auto mods = modifiers(event);
    const BOOL hadMarked = (_marked.length != 0);
    _imeMarked = NO;
    if (!(mods & ModSuper)) [self interpretKeyEvents:@[event]];
    const BOOL imeConsumed = !(mods & ModSuper) && (hadMarked || _imeMarked || _marked.length != 0);
    if (!imeConsumed) {
        _owner->injectEvent(KeyEvent{keyName(event), event.keyCode, true,
                                     event.isARepeat != NO, mods, {}});
    }
}
- (void)keyUp:(NSEvent*)event {
    if (_owner) _owner->injectEvent(KeyEvent{keyName(event),event.keyCode,false,false,modifiers(event),{}});
}
- (void)doCommandBySelector:(SEL)selector { (void)selector; }
- (void)insertText:(id)value replacementRange:(NSRange)range {
    (void)range;
    [self unmarkText];
    auto utf8 = filterCocoaText(plainString(value));
    if (_owner && !utf8.empty()) _owner->injectEvent(TextInputEvent{std::move(utf8)});
}
- (void)setMarkedText:(id)value selectedRange:(NSRange)range replacementRange:(NSRange)replacement {
    (void)replacement;
    _imeMarked = YES;
    self.marked = plainString(value);
    NSUInteger start = std::min(range.location, _marked.length);
    NSUInteger end = start + std::min(range.length, _marked.length - start);
    _selection = NSMakeRange(start, end - start);
    auto a = stringBytes([_marked substringToIndex:start]).size();
    auto b = stringBytes([_marked substringToIndex:end]).size();
    if (_owner) _owner->injectEvent(ImePreeditEvent{stringBytes(_marked),unsigned(a),unsigned(b)});
}
- (void)unmarkText {
    if (_marked.length && _owner) _owner->injectEvent(ImePreeditEvent{});
    self.marked = nil;
    _selection = NSMakeRange(0,0);
}
- (BOOL)hasMarkedText { return _marked.length != 0; }
- (NSRange)markedRange { return NSMakeRange(_marked.length ? 0 : NSNotFound, _marked.length); }
- (NSRange)selectedRange { return _selection; }
- (NSArray<NSAttributedStringKey>*)validAttributesForMarkedText { return @[]; }
- (NSAttributedString*)attributedSubstringForProposedRange:(NSRange)range actualRange:(NSRangePointer)outRange {
    if (!_marked.length) return nil;
    auto actual = NSIntersectionRange(range, [self markedRange]);
    if (outRange) *outRange = actual;
    return [[NSAttributedString alloc] initWithString:[_marked substringWithRange:actual]];
}
- (NSUInteger)characterIndexForPoint:(NSPoint)point { return NSNotFound; }
- (NSRect)firstRectForCharacterRange:(NSRange)range actualRange:(NSRangePointer)outRange {
    if (outRange) *outRange = range;
    return [self.window convertRectToScreen:[self convertRect:_caret toView:nil]];
}
@end

namespace nuski::window {
std::unique_ptr<Window> Window::createNative(const WindowConfig& config, EventLoop& loop) {
    @autoreleasepool {
        auto window = std::make_unique<detail::CocoaWindow>(config, loop);
        if (window->init()) return window;
        return {};
    }
}

void readCocoaTheme(SystemThemeInfo& info) {
    readCocoaThemeForAppearance(info, NSApp.effectiveAppearance);
}

std::vector<std::string> openFileDialog(const Window*, const FileDialogOptions& options) {
    @autoreleasepool {
        [NSApplication sharedApplication];
        NSOpenPanel* panel = [NSOpenPanel openPanel];
        panel.canChooseFiles = YES;
        panel.canChooseDirectories = NO;
        panel.allowsMultipleSelection = options.multiple ? YES : NO;
        configureSavePanel(panel, options, false, true);
        std::vector<std::string> paths;
        if ([panel runModal] == NSModalResponseOK) {
            for (NSURL* url in panel.URLs) {
                if (url.path.length) paths.push_back(stringBytes(url.path));
            }
        }
        return paths;
    }
}

std::optional<std::string> saveFileDialog(const Window*, const FileDialogOptions& options) {
    @autoreleasepool {
        [NSApplication sharedApplication];
        NSSavePanel* panel = [NSSavePanel savePanel];
        configureSavePanel(panel, options, true, true);
        if ([panel runModal] != NSModalResponseOK) return std::nullopt;
        NSURL* url = panel.URL;
        if (!url || !url.path.length) return std::nullopt;
        return stringBytes(url.path);
    }
}

std::optional<std::string> selectFolderDialog(const Window*, const FileDialogOptions& options) {
    @autoreleasepool {
        [NSApplication sharedApplication];
        NSOpenPanel* panel = [NSOpenPanel openPanel];
        panel.canChooseDirectories = YES;
        panel.canChooseFiles = NO;
        panel.canCreateDirectories = YES;
        panel.allowsMultipleSelection = NO;
        configureSavePanel(panel, options, false, false);
        if ([panel runModal] != NSModalResponseOK) return std::nullopt;
        NSURL* url = panel.URL;
        if (!url || !url.path.length) return std::nullopt;
        return stringBytes(url.path);
    }
}
} // namespace nuski::window
#endif
