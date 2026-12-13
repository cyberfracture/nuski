#ifdef __APPLE__
#define NUSKI_WINDOW_BASE_ONLY
#include "headless.cpp"

#import <AppKit/AppKit.h>
#import <QuartzCore/CAMetalLayer.h>

using namespace nuski::window;

namespace {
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
Key keyName(NSEvent* event) {
    constexpr std::pair<unsigned,Key> special[]{
        {53,Key::Escape},{36,Key::Return},{76,Key::Return},{48,Key::Tab},{51,Key::Backspace},
        {117,Key::Delete},{49,Key::Space},{123,Key::Left},{124,Key::Right},{126,Key::Up},
        {125,Key::Down},{115,Key::Home},{119,Key::End},{116,Key::PageUp},{121,Key::PageDown}};
    for (auto [code,key] : special)
        if (event.keyCode == code) return key;
    return characterKey(event.charactersIgnoringModifiers.lowercaseString);
}

void pumpEvents() {
    @autoreleasepool {
        while (NSEvent* event = [NSApp nextEventMatchingMask:NSEventMaskAny untilDate:[NSDate distantPast]
                                                      inMode:NSDefaultRunLoopMode dequeue:YES])
            [NSApp sendEvent:event];
        [NSApp updateWindows];
    }
}
} // namespace

@interface NuskiView : NSView <NSTextInputClient, NSWindowDelegate>
@property(nonatomic, assign) nuski::window::Window* owner;
@property(nonatomic, strong) CAMetalLayer* metal;
@property(nonatomic, copy) NSString* marked;
@property(nonatomic) NSRange selection;
@property(nonatomic) NSRect caret;
@end

@implementation NuskiView
- (BOOL)acceptsFirstResponder { return YES; }
- (BOOL)isFlipped { return YES; }
- (BOOL)windowShouldClose:(NSWindow*)sender {
    if (_owner) _owner->close();
    return NO;
}
- (void)windowDidBecomeKey:(NSNotification*)notification {
    if (_owner) _owner->injectEvent(FocusEvent{true});
}
- (void)windowDidResignKey:(NSNotification*)notification {
    if (_owner) _owner->injectEvent(FocusEvent{false});
}
- (void)updateSize {
    if (!_owner) return;
    NSSize size = self.bounds.size;
    float scale = self.window.backingScaleFactor;
    NSSize backing = [self convertSizeToBacking:size];
    _metal.frame = self.bounds;
    _metal.contentsScale = scale;
    _metal.drawableSize = backing;
    self.layer.contentsScale = scale;
    _owner->injectEvent(ResizeEvent{unsigned(std::round(size.width)), unsigned(std::round(size.height)),
        unsigned(std::round(backing.width)), unsigned(std::round(backing.height)), scale});
    _owner->requestFrame();
}
- (void)windowDidResize:(NSNotification*)notification { [self updateSize]; }
- (void)windowDidChangeBackingProperties:(NSNotification*)notification { [self updateSize]; }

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
    NSPoint p = [self convertPoint:event.locationInWindow fromView:nil];
    const float mult = event.hasPreciseScrollingDeltas ? 1.f : 10.f;
    if (_owner) _owner->injectEvent(ScrollEvent{float(p.x),float(p.y),
                                                -float(event.scrollingDeltaX) * mult,
                                                -float(event.scrollingDeltaY) * mult,modifiers(event)});
}
- (void)keyDown:(NSEvent*)event {
    if (_owner) _owner->injectEvent(KeyEvent{keyName(event),event.keyCode,true,
                                             event.isARepeat != NO,modifiers(event),{}});
    if (!(modifiers(event) & ModSuper)) [self interpretKeyEvents:@[event]];
}
- (void)keyUp:(NSEvent*)event {
    if (_owner) _owner->injectEvent(KeyEvent{keyName(event),event.keyCode,false,false,modifiers(event),{}});
}
- (void)doCommandBySelector:(SEL)selector {}
- (void)insertText:(id)value replacementRange:(NSRange)range {
    [self unmarkText];
    if (_owner) _owner->injectEvent(TextInputEvent{stringBytes(plainString(value))});
}
- (void)setMarkedText:(id)value selectedRange:(NSRange)range replacementRange:(NSRange)replacement {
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
namespace {
class CocoaWindow final : public detail::HeadlessWindow {
    NSWindow* window{};
    NuskiView* view{};
    EventLoop::TimerId pump{};

public:
    CocoaWindow(const WindowConfig& config, EventLoop& loop) : HeadlessWindow(config, &loop) {}
    ~CocoaWindow() override {
        detachLifetime();
        if (pump) loop_->cancelTimer(pump);
        view.owner = nullptr;
        window.delegate = nil;
        [window close];
    }
    bool init() {
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
        if (!NSApp.isRunning) [NSApp finishLaunching];
        NSWindowStyleMask style = config_.decorated ?
            NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable :
            NSWindowStyleMaskBorderless;
        if (config_.resizable) style |= NSWindowStyleMaskResizable;
        NSRect bounds = NSMakeRect(0,0,logicalWidth(),logicalHeight());
        window = [[NSWindow alloc] initWithContentRect:bounds styleMask:style
                                              backing:NSBackingStoreBuffered defer:NO];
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
        window.contentView = view;
        window.delegate = view;
        [window makeFirstResponder:view];
        [window center];
        [view updateSize];
        attach(SurfaceKind::Cocoa, nullptr, (__bridge void*)view.metal);
        pump = loop_->addTimer(10, true, pumpEvents);
        if (config_.visible) show();
        return true;
    }
    void show() override {
        if (isClosed()) return;
        [window makeKeyAndOrderFront:nil];
        HeadlessWindow::show();
    }
    void hide() override {
        HeadlessWindow::hide();
        [window orderOut:nil];
    }
    void activate(std::string_view) override {
        [NSApp activateIgnoringOtherApps:YES];
        show();
    }
    void setTitle(std::string_view value) override { window.title = cocoaString(value); }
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
        auto board = [NSPasteboard generalPasteboard];
        [board clearContents];
        [board setString:cocoaString(value) forType:NSPasteboardTypeString];
    }
    std::string clipboardText() const override {
        return stringBytes([[NSPasteboard generalPasteboard] stringForType:NSPasteboardTypeString]);
    }
    bool commitSoftwarePixels(std::span<const std::uint8_t> bytes, unsigned w, unsigned h) override {
        if (!validFrame(bytes, w, h)) return false;
        NSData* copy = [NSData dataWithBytes:bytes.data() length:bytes.size()];
        auto provider = CGDataProviderCreateWithCFData((__bridge CFDataRef)copy);
        auto space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        auto image = CGImageCreate(w,h,8,32,w * 4,space,
            kCGBitmapByteOrder32Little | kCGImageAlphaPremultipliedFirst,provider,nullptr,false,
            kCGRenderingIntentDefault);
        view.layer.contents = (__bridge id)image;
        CGColorSpaceRelease(space);
        CGDataProviderRelease(provider);
        if (!image) return false;
        CGImageRelease(image);
        return true;
    }
};

void useColor(Color& target, NSColor* color) {
    NSColor* rgb = [color colorUsingColorSpace:[NSColorSpace sRGBColorSpace]];
    if (!rgb) return;
    auto byte = [](CGFloat c) { return std::uint8_t(std::round(std::clamp(double(c),0.,1.) * 255)); };
    target = {byte(rgb.redComponent),byte(rgb.greenComponent),byte(rgb.blueComponent),255};
}
} // namespace

std::unique_ptr<Window> Window::createNative(const WindowConfig& config, EventLoop& loop) {
    @autoreleasepool {
        auto window = std::make_unique<CocoaWindow>(config, loop);
        if (window->init()) return window;
        return {};
    }
}

void readCocoaTheme(SystemThemeInfo& info) {
    @autoreleasepool {
        useColor(info.windowBg, NSColor.windowBackgroundColor);
        useColor(info.surfaceBg, NSColor.textBackgroundColor);
        useColor(info.text, NSColor.labelColor);
        useColor(info.muted, NSColor.secondaryLabelColor);
        useColor(info.accent, NSColor.controlAccentColor);
        info.dark = relativeLuminance(info.windowBg) < 0.18;
        NSFont* font = [NSFont systemFontOfSize:0];
        info.uiFontFamily = stringBytes(font.familyName);
        info.uiFontSizePt = font.pointSize;
    }
}

std::vector<std::string> openFileDialog(const Window*, const FileDialogOptions& options) {
    @autoreleasepool {
        [NSApplication sharedApplication];
        NSOpenPanel* panel = [NSOpenPanel openPanel];
        panel.title = cocoaString(options.title);
        panel.allowsMultipleSelection = options.multiple;
        if (!options.initialDir.empty())
            panel.directoryURL = [NSURL fileURLWithPath:cocoaString(options.initialDir) isDirectory:YES];
        std::vector<std::string> paths;
        if ([panel runModal] == NSModalResponseOK) {
            for (NSURL* url in panel.URLs) paths.push_back(stringBytes(url.path));
        }
        return paths;
    }
}
} // namespace nuski::window
#endif
