// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#ifdef __APPLE__
#include "native_transfer.h"

#import <AppKit/AppKit.h>
#import <CoreFoundation/CoreFoundation.h>
#import <QuartzCore/CAMetalLayer.h>
#import <QuartzCore/CATransaction.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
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
constexpr NSRange noTextRange{NSNotFound, 0};

bool scalarBoundary(NSString* text, NSUInteger pos) {
    if (pos >= text.length) return pos == text.length;
    return !CFStringIsSurrogateLowCharacter([text characterAtIndex:pos]);
}

bool validTextRange(NSString* text, NSRange range) {
    if (range.location > text.length || range.length > text.length - range.location) return false;
    return scalarBoundary(text, range.location) && scalarBoundary(text, NSMaxRange(range));
}

NSRange selectionRange(const SurroundingText& context) {
    const auto [first, last] = std::minmax(context.cursor, context.anchor);
    const std::string_view text(context.text);
    return NSMakeRange(context.baseUtf16 + cocoaString(text.substr(0, first)).length,
                       cocoaString(text.substr(first, last - first)).length);
}

std::optional<TextInputRange> documentRange(const SurroundingText& context, NSRange requested) {
    if (requested.location < context.baseUtf16) return {};
    requested.location -= context.baseUtf16;
    NSString* text = cocoaString(context.text);
    if (!validTextRange(text, requested)) return {};
    auto start = context.baseByte + stringBytes([text substringToIndex:requested.location]).size();
    return TextInputRange{start, start + stringBytes([text substringWithRange:requested]).size()};
}

NSAttributedString* substring(NSString* text, NSUInteger base, NSRange requested, NSRangePointer actual) {
    if (actual) *actual = noTextRange;
    if (requested.location == NSNotFound || requested.length > NSUIntegerMax - requested.location) return nil;
    auto overlap = NSIntersectionRange(requested, NSMakeRange(base, text.length));
    if (!overlap.length) return nil;
    auto local = NSMakeRange(overlap.location - base, overlap.length);
    if (!validTextRange(text, local)) return nil;
    if (actual) *actual = overlap;
    return [[NSAttributedString alloc] initWithString:[text substringWithRange:local]];
}
std::uint8_t modifiers(NSEvent* event) {
    constexpr NSEventModifierFlags masks[]{NSEventModifierFlagShift, NSEventModifierFlagControl,
                                          NSEventModifierFlagOption, NSEventModifierFlagCommand};
    std::uint8_t result{};
    for (int i = 0; i < 4; ++i)
        if (event.modifierFlags & masks[i]) result |= 1u << i;
    return result;
}
Key punctuationKey(unichar c) noexcept {
    constexpr std::pair<unichar, Key> table[]{
        {';', Key::Semicolon}, {'\'', Key::Apostrophe}, {',', Key::Comma},
        {'-', Key::Minus}, {'.', Key::Period}, {'/', Key::Slash},
        {'=', Key::Equal}, {'[', Key::LeftBracket}, {'\\', Key::Backslash},
        {']', Key::RightBracket}, {'`', Key::Grave},
    };
    for (auto [ch, key] : table) {
        if (c == ch) return key;
    }
    return Key::Unknown;
}
Key characterKey(NSString* text) {
    if (!text.length) return Key::Unknown;
    auto c = [text characterAtIndex:0];
    if (c >= 'a' && c <= 'z') return Key(unsigned(Key::A) + c - 'a');
    if (c >= '0' && c <= '9') return Key(unsigned(Key::Digit0) + c - '0');
    if (c >= NSF1FunctionKey && c <= NSF12FunctionKey) return Key(unsigned(Key::F1) + c - NSF1FunctionKey);
    return punctuationKey(c);
}
Key keypadKey(unsigned short code) noexcept {
    constexpr std::pair<unsigned short, Key> table[]{
        {0x41, Key::KpDecimal}, {0x43, Key::KpMultiply}, {0x45, Key::KpAdd},
        {0x4B, Key::KpDivide}, {0x4C, Key::KpEnter}, {0x4E, Key::KpSubtract},
        {0x52, Key::Kp0}, {0x53, Key::Kp1}, {0x54, Key::Kp2}, {0x55, Key::Kp3},
        {0x56, Key::Kp4}, {0x57, Key::Kp5}, {0x58, Key::Kp6}, {0x59, Key::Kp7},
        {0x5B, Key::Kp8}, {0x5C, Key::Kp9},
    };
    for (auto [vk, key] : table) {
        if (code == vk) return key;
    }
    return Key::Unknown;
}
Key auxMediaKey(std::uint32_t code) noexcept {
    constexpr std::pair<std::uint32_t, Key> table[]{
        {0, Key::VolumeUp}, {1, Key::VolumeDown}, {7, Key::VolumeMute},
        {16, Key::MediaPlayPause}, {17, Key::MediaNext}, {18, Key::MediaPrev},
        {19, Key::MediaNext}, {20, Key::MediaPrev},
    };
    for (auto [nx, key] : table) {
        if (code == nx) return key;
    }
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
        {0x18, Key::Equal}, {0x1B, Key::Minus}, {0x1E, Key::RightBracket},
        {0x21, Key::LeftBracket}, {0x27, Key::Apostrophe}, {0x29, Key::Semicolon},
        {0x2A, Key::Backslash}, {0x2B, Key::Comma}, {0x2C, Key::Slash},
        {0x2F, Key::Period}, {0x32, Key::Grave},
    };
    for (auto [vk, key] : kAnsi) {
        if (code == vk) return key;
    }
    return Key::Unknown;
}
Key keyName(NSEvent* event) {
    constexpr std::pair<unsigned,Key> special[]{
        {53,Key::Escape},{36,Key::Return},{48,Key::Tab},{51,Key::Backspace},
        {117,Key::Delete},{49,Key::Space},{123,Key::Left},{124,Key::Right},{126,Key::Up},
        {125,Key::Down},{115,Key::Home},{119,Key::End},{116,Key::PageUp},{121,Key::PageDown},
        {0x48,Key::VolumeUp},{0x49,Key::VolumeDown},{0x4A,Key::VolumeMute}};
    for (auto [code,key] : special)
        if (event.keyCode == code) return key;
    if (const Key kp = keypadKey(event.keyCode); kp != Key::Unknown) return kp;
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

// Translate a range in visible storage to committed storage. Any portion
// of the mark outside an overlapping replacement is committed with it.
bool mapMarkedRange(NSString* marked, NSRange original, NSRange& range, NSString* text,
                    TextInputEdit& edit) {
    if (range.length > NSUIntegerMax - range.location) return false;
    const auto first = range.location, last = NSMaxRange(range);
    const auto start = original.location, end = start + marked.length;
    if (last <= start) return true;
    if (first >= end) {
        range.location = first - marked.length + original.length;
        return true;
    }
    auto local = NSMakeRange(std::max(first, start) - start, std::min(last, end) - std::max(first, start));
    if (!validTextRange(marked, local)) return false;
    const auto begin = std::min(first, start);
    const auto suffix = std::max(last, end) - end;
    if (suffix > NSUIntegerMax - NSMaxRange(original)) return false;
    const auto finish = NSMaxRange(original) + suffix;
    range = NSMakeRange(begin, finish - begin);
    edit.commit = filterCocoaText([marked stringByReplacingCharactersInRange:local withString:text]);
    return true;
}

bool validCocoaSize(NSSize size, float scale = 1.f) noexcept {
    return std::isfinite(scale) && scale > 0.f &&
           std::isfinite(size.width) && std::isfinite(size.height) &&
           size.width > 0.0 && size.height > 0.0 &&
           size.width <= UINT32_MAX && size.height <= UINT32_MAX;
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

void dispatchMediaEvent(NSEvent* event);

void dispatchCocoaEvent(NSEvent* event) {
    if (!event || isWakeEvent(event)) return;
    dispatchMediaEvent(event);
    [NSApp sendEvent:event];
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

// Read the individual file-url representations. Asking AppKit to choose
// objects can prefer another type on mixed-format items or normalize paths.
ClipboardMimeData readFileItems(NSPasteboard* board) {
    std::vector<std::string> paths;
    std::size_t remaining = detail::kMaxUriListBytes;
    for (NSPasteboardItem* item in board.pasteboardItems) {
        auto value = [item stringForType:NSPasteboardTypeFileURL];
        if (!value) continue;
        if (paths.size() >= kMaxDropPaths || value.length > remaining) return {};
        const auto uri = stringBytes(value);
        if (uri.size() > remaining) return {};
        remaining -= uri.size();
        auto path = detail::parseSingleFileUri(uri);
        if (!path) return {};
        paths.push_back(std::move(*path));
    }
    return detail::fileList(paths);
}

NSPasteboardType pasteboardType(std::string_view type) {
    if (detail::sameMime(type, detail::plainMime)) return NSPasteboardTypeString;
    if (type == detail::htmlMime) return NSPasteboardTypeHTML;
    if (type == detail::pngMime) return NSPasteboardTypePNG;
    if (type == detail::uriMime) return NSPasteboardTypeFileURL;
    if (type == detail::richMime) return @"com.nuski.richtext-json";
    return nil;
}

NSArray<NSPasteboardType>* nativeTypes() {
    NSMutableArray<NSPasteboardType>* types = [NSMutableArray array];
    for (auto mime : detail::publicFormats) [types addObject:pasteboardType(mime)];
    return types;
}

bool appendFiles(NSMutableArray<NSPasteboardItem*>* items, std::string_view value) {
    auto paths = detail::localFiles(value);
    if (paths.empty()) return false;
    for (const auto& path : paths) {
        // NSURL fileURLWithPath decomposes Unicode even for non-existent files.
        // Preserve the exact UTF-8 bytes when publishing an already parsed URI.
        const auto url = nuski::core::Url::fromLocalPath(path);
        if (!url) return false;
        auto item = [[NSPasteboardItem alloc] init];
        if (![item setString:cocoaString(url->toString()) forType:NSPasteboardTypeFileURL]) return false;
        [items addObject:item];
    }
    return true;
}

bool encodeItem(NSPasteboardItem* item, const ClipboardMimeData::Entry& entry) {
    NSPasteboardType type = pasteboardType(entry.mimeType);
    if (!type) return false;
    if (entry.mimeType == detail::uriMime) return true;
    if (entry.mimeType == detail::pngMime && !nuski::gfx::decodePng(entry.bytes)) return false;
    if ([type isEqualToString:NSPasteboardTypeString]) {
        NSString* text = [[NSString alloc] initWithBytes:entry.bytes.data() length:entry.bytes.size()
                                                encoding:NSUTF8StringEncoding];
        return text && [item setString:text forType:type];
    }
    NSData* bytes = [NSData dataWithBytes:entry.bytes.data() length:entry.bytes.size()];
    return [item setData:bytes forType:type];
}

NSArray<NSPasteboardItem*>* pasteboardItems(const ClipboardMimeData& data) {
    if (!data.valid()) return nil;
    NSMutableArray<NSPasteboardItem*>* items = [NSMutableArray array];
    if (auto* files = detail::findMime(data, detail::uriMime)) {
        if (!appendFiles(items, detail::byteView(*files))) return nil;
    } else {
        [items addObject:[[NSPasteboardItem alloc] init]];
    }
    for (const auto& entry : data.entries)
        if (!encodeItem(items.firstObject, entry)) return nil;
    return items;
}

ClipboardMimeData readPasteboardText(NSPasteboard* board, std::string_view mime) {
    NSString* value = [board stringForType:NSPasteboardTypeString];
    if (!value || value.length > ClipboardMimeData::kMaxBytes) return {};
    return detail::singleMime(mime, stringBytes(value));
}

ClipboardMimeData pasteboardEntry(NSPasteboard* board, std::string_view mime) {
    auto type = pasteboardType(mime);
    if (!type || ![board.types containsObject:type]) return {};
    if (mime == detail::uriMime) return readFileItems(board);
    if (detail::sameMime(mime, detail::plainMime)) return readPasteboardText(board, mime);
    NSData* data = [board dataForType:type];
    if (!data || data.length > ClipboardMimeData::kMaxBytes) return {};
    const auto* bytes = static_cast<const std::uint8_t*>(data.bytes);
    if (mime == detail::pngMime && !nuski::gfx::decodePng({bytes, data.length})) return {};
    return detail::singleMime(mime, {static_cast<const char*>(data.bytes), data.length});
}

NSDragOperation nativeOperation(DragAction actions) {
    NSDragOperation result = NSDragOperationNone;
    if (hasAction(actions, DragAction::Copy)) result |= NSDragOperationCopy;
    if (hasAction(actions, DragAction::Move)) result |= NSDragOperationMove;
    if (hasAction(actions, DragAction::Link)) result |= NSDragOperationLink;
    return result;
}

DragAction dragActions(NSDragOperation mask) {
    DragAction actions{};
    if (mask & NSDragOperationCopy) actions = actions | DragAction::Copy;
    if (mask & NSDragOperationMove) actions = actions | DragAction::Move;
    if (mask & NSDragOperationLink) actions = actions | DragAction::Link;
    return actions;
}

NSArray<NSDraggingItem*>* draggingItems(const ClipboardMimeData& data, NSPoint at) {
    auto items = pasteboardItems(data);
    if (!items.count) return nil;
    NSMutableArray<NSDraggingItem*>* result = [NSMutableArray array];
    NSImage* icon = [NSImage imageNamed:NSImageNameMultipleDocuments];
    for (NSPasteboardItem* item in items) {
        auto dragging = [[NSDraggingItem alloc] initWithPasteboardWriter:item];
        [dragging setDraggingFrame:NSMakeRect(at.x - 12, at.y - 12, 24, 24) contents:icon];
        [result addObject:dragging];
    }
    return result;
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

NSCursor* transparentCursor() {
    static NSCursor* cursor = []() -> NSCursor* {
        NSBitmapImageRep* rep = [[NSBitmapImageRep alloc]
            initWithBitmapDataPlanes:nullptr pixelsWide:1 pixelsHigh:1
            bitsPerSample:8 samplesPerPixel:4 hasAlpha:YES isPlanar:NO
            colorSpaceName:NSDeviceRGBColorSpace bitmapFormat:NSBitmapFormatAlphaNonpremultiplied
            bytesPerRow:4 bitsPerPixel:32];
        if (!rep || !rep.bitmapData) return nil;
        std::memset(rep.bitmapData, 0, 4);
        NSImage* image = [[NSImage alloc] initWithSize:NSMakeSize(1, 1)];
        [image addRepresentation:rep];
        return [[NSCursor alloc] initWithImage:image hotSpot:NSZeroPoint];
    }();
    return cursor;
}

NSCursor* cocoaCursor(CursorShape shape) {
    if (shape == CursorShape::Hidden) return transparentCursor();
    NSCursor* cursors[]{
        NSCursor.arrowCursor,               // Default
        NSCursor.pointingHandCursor,        // Pointer
        NSCursor.IBeamCursor,               // Text
        NSCursor.openHandCursor,            // Grab
        NSCursor.closedHandCursor,          // Grabbing
        NSCursor.resizeLeftRightCursor,     // ResizeEW
        NSCursor.resizeUpDownCursor,        // ResizeNS
        NSCursor.operationNotAllowedCursor, // NoDrop
        NSCursor.dragCopyCursor,            // Copy
        NSCursor.openHandCursor,            // Move (no public 4-way NSCursor)
        NSCursor.arrowCursor,               // Wait (no public busy NSCursor)
        NSCursor.crosshairCursor,           // Crosshair
        NSCursor.resizeLeftRightCursor,     // ResizeNESW (public pre-macOS 15 fallback)
        NSCursor.resizeLeftRightCursor,     // ResizeNWSE (public pre-macOS 15 fallback)
    };
    static_assert(std::size(cursors) == std::size_t(CursorShape::ResizeNWSE) + 1);
    const auto index = std::size_t(shape);
    return index < std::size(cursors) ? cursors[index] : NSCursor.arrowCursor;
}
} // namespace

@interface NuskiView : NSView <NSTextInputClient, NSWindowDelegate, NSDraggingDestination, NSDraggingSource> {
    std::optional<TextInputToken> _markedTarget;
    std::optional<TextInputRange> _replacementBytes;
    NSRange _originalRange;
    std::uint64_t _unmarkId;
    BOOL _discardedMark;
}
@property(nonatomic, assign) nuski::window::detail::CocoaWindow* owner;
@property(nonatomic, strong) CAMetalLayer* metal;
@property(nonatomic, strong) NSEvent* press;
@property(nonatomic, strong) NSTrackingArea* tracking;
@property(nonatomic, copy) NSString* marked;
@property(nonatomic) NSRange selection;
@property(nonatomic) NSRect caret;
@property(nonatomic) BOOL imeMarked;
@property(nonatomic) std::uint8_t lastMods;
- (void)updateSize;
- (void)resetMark;
- (void)validateMarkedText;
- (void)clearPreview;
- (void)expireUnmark:(std::uint64_t)generation;
@end

namespace nuski::window::detail {
class CocoaWindow final : public MimeWindow {
    std::shared_ptr<NativeDrag> drag_;
    __weak NSDraggingSession* dragging_{};
    DragChoice choice_;
    std::vector<std::string> types_;
    bool local_{};
    NSPasteboard* board_{};
    NSWindow* window{};
    NuskiView* view{};
    std::shared_ptr<CocoaSession> session_;
    bool minimized_{};
    bool fullscreen_{};
    bool zoomTransition_{};
    bool zoomTargetMax_{};
    std::optional<std::pair<unsigned, unsigned>> zoomTargetSize_;
    EventLoop::TimerId zoomTimer_{0};
    std::uint64_t zoomGeneration_{};
    std::optional<bool> pendingMaximized_;
    std::uint64_t ownedClipboardToken_{};
    id<NSObject> idleActivity_{};

    void recordClipboardWrite(bool success) {
        ownsClipboard_ = success;
        ownedClipboardToken_ = success ? clipboardChangeToken() : 0;
    }

    void cancelZoomTransition() {
        ++zoomGeneration_;
        zoomTransition_ = zoomTargetMax_ = tiled_ = false;
        zoomTargetSize_.reset();
        if (zoomTimer_) loop_->cancelTimer(std::exchange(zoomTimer_, 0));
    }
    bool matchesZoomTarget(unsigned logW, unsigned logH) const noexcept {
        return zoomTransition_ && !zoomTargetMax_ && zoomTargetSize_ &&
               std::abs(std::int64_t(logW) - zoomTargetSize_->first) <= 1 &&
               std::abs(std::int64_t(logH) - zoomTargetSize_->second) <= 1;
    }
    bool canZoom() const noexcept {
        return !minimized_ && !fullscreen_ && !fullscreenTransition_ && window && window.isVisible;
    }
    void applyPendingMaximize() {
        if (isClosed() || !canZoom()) return;
        if (auto pending = std::exchange(pendingMaximized_, {})) setMaximized(*pending);
    }

public:
    CocoaWindow(const WindowConfig& config, EventLoop& loop) : MimeWindow(config, &loop) {}
    ~CocoaWindow() override {
        releaseIdleActivity();
        dismissChildren();
        detachLifetime();
        view.owner = nullptr;
        cancelZoomTransition();
        cancelDrag();
        window.delegate = nil;
        [window.parentWindow removeChildWindow:window];
        [window close];
    }
    std::unique_ptr<WindowBase> makePopup(const WindowConfig& c, const PopupConfig& config,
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
    CAMetalLayer* makeLayer() const {
        auto* layer = [CAMetalLayer layer];
        if (config_.lowLatencyMetal && !config_.externalPresent) layer.maximumDrawableCount = 2;
        layer.opaque = config_.externalPresent ? YES : NO;
        return layer;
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
        view.metal = makeLayer();
        [view.layer addSublayer:view.metal];
        [view registerForDraggedTypes:nativeTypes()];
        board_ = [NSPasteboard generalPasteboard];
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
    void* accessibilityHost() const noexcept override { return (__bridge void*)view; }
    void notifyMiniaturized(bool minimized) {
        minimized_ = minimized;
        WeakRef<CocoaWindow> self(*this);
        samplePresentation();
        if (self.alive()) applyPendingMaximize();
    }
    void beginFullscreenTransition() {
        fullscreenTransition_ = true;
        cancelZoomTransition();
    }
    void notifyFullscreen(bool fullscreen) {
        fullscreen_ = fullscreen;
        fullscreenTransition_ = false;
        WeakRef<CocoaWindow> self(*this);
        samplePresentation();
        if (self.alive()) applyPendingMaximize();
    }
    void beginZoomTransition(bool zoomingIn, NSSize targetContent, NSTimeInterval durationSec) {
        WeakRef<CocoaWindow> self(*this);
        cancelZoomTransition();
        if (!self.alive() || isClosed() || zoomTransition_) return;
        // Keep the last floating bounds throughout AppKit's intermediate frames.
        zoomTransition_ = tiled_ = true;
        zoomTargetMax_ = zoomingIn;
        if (!zoomingIn && validCocoaSize(targetContent)) {
            zoomTargetSize_.emplace(std::max(1u, unsigned(std::round(targetContent.width))),
                                    std::max(1u, unsigned(std::round(targetContent.height))));
        }
        scheduleZoomTimeout(durationSec);
    }
    void scheduleZoomTimeout(NSTimeInterval durationSec) {
        WeakRef<CocoaWindow> self(*this);
        const auto generation = zoomGeneration_;
        // A cancelled zoom may never deliver a final resize. Bound the duration before conversion.
        const double seconds = std::min(2.0, std::max(0.0, double(durationSec)));
        const int timeoutMs = std::clamp(int(std::ceil(seconds * 1000.0)) + 250, 400, 2000);
        auto* loop = loop_;
        const auto timer = loop->addTimer(timeoutMs, false, [self, generation] {
            self.invoke([generation](CocoaWindow& w) {
                if (w.zoomGeneration_ != generation) return;
                w.zoomTimer_ = 0;
                w.finishZoomTransition();
            });
        });
        // A synchronous timer-change hook can close the window or start another zoom.
        if (self.alive() && zoomGeneration_ == generation) zoomTimer_ = timer;
        else loop->cancelTimer(timer);
    }
    void finishZoomTransition() {
        WeakRef<CocoaWindow> self(*this);
        cancelZoomTransition();
        if (!self.alive() || isClosed()) return;
        samplePresentation();
        if (self.alive() && !isClosed()) rememberNormalSize(logicalWidth(), logicalHeight());
    }
    void noteResizeSize(unsigned logW, unsigned logH) {
        if (matchesZoomTarget(logW, logH)) cancelZoomTransition();
    }
    void samplePresentation() {
        if (fullscreenTransition_ || isClosed()) return;
        // AppKit hides the underlying zoom state in these modes.
        const bool preserveZoom = minimized_ || fullscreen_;
        const bool maximized = preserveZoom ? pendingMaximized_.value_or(restoreMaximized_)
                                            : window && window.isZoomed != NO;
        WeakRef<CocoaWindow> self(*this);
        emitWindowState({minimized_, maximized, fullscreen_});
        if (self.alive() && (preserveZoom || (zoomTargetMax_ && maximized))) cancelZoomTransition();
    }
    bool isVisible() const noexcept override {
        return WindowBase::isVisible() && (window.isVisible || window.isMiniaturized);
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
        if (!primary) return Window::availableWorkArea();
        return {float(NSMinX(area)), float(NSMaxY(primary.frame) - NSMaxY(area)),
                float(NSWidth(area)), float(NSHeight(area))};
    }
    void show() override {
        if (isClosed()) return;
        WeakRef<CocoaWindow> self(*this);
        if (popupRect_) [window orderFront:nil];
        else [window makeKeyAndOrderFront:nil];
        if (!self.alive() || isClosed()) return;
        applyPendingMaximize();
        if (!self.alive()) return;
        WindowBase::show();
    }
    void releaseIdleActivity() {
        if (!idleActivity_) return;
        [[NSProcessInfo processInfo] endActivity:idleActivity_];
        idleActivity_ = nil;
    }
    bool setAlwaysOnTop(bool enabled) override {
        if (isClosed() || !window) return false;
        window.level = enabled ? NSFloatingWindowLevel : NSNormalWindowLevel;
        return true;
    }
    bool setIdleInhibit(bool enabled) override {
        if (isClosed() || !window) return false;
        if (!enabled) {
            releaseIdleActivity();
            return true;
        }
        if (idleActivity_) return true;
        const NSActivityOptions opts =
            NSActivityIdleDisplaySleepDisabled | NSActivityUserInitiatedAllowingIdleSystemSleep;
        idleActivity_ = [[NSProcessInfo processInfo] beginActivityWithOptions:opts
                                                                       reason:@"Nuski idle inhibit"];
        return idleActivity_ != nil;
    }
    bool flushPendingExternalPresent(std::uint32_t w, std::uint32_t h) override {
        return config_.externalPresent && isExposed() &&
               w == physicalWidth() && h == physicalHeight();
    }
    void hide() override {
        if (isClosed()) releaseIdleActivity();
        WeakRef<CocoaWindow> self(*this);
        cancelZoomTransition();
        if (!self.alive()) return;
        view.press = nil;
        WindowBase::hide();
        if (isClosed()) [window.parentWindow removeChildWindow:window];
        [window orderOut:nil];
        cancelDrag();
    }
    void minimize() override {
        if (isClosed() || !window) return;
        [window miniaturize:nil];
    }
    void setMaximized(bool maximized) override {
        if (isClosed() || !window || popupRect_) return;
        if (!canZoom()) {
            pendingMaximized_ = maximized;
            if (minimized_ || fullscreen_) {
                restoreMaximized_ = maximized;
                samplePresentation();
            }
            return;
        }
        const bool zoomed = window.isZoomed != NO;
        if (maximized == zoomed) return;
        WeakRef<CocoaWindow> self(*this);
        [window zoom:nil];
        self.invoke([](CocoaWindow& w) {
            if (!w.zoomTransition_) w.samplePresentation();
        });
    }
    bool requestSize(unsigned width, unsigned height) override {
        if (isClosed() || !window || popupRect_ || !isFloatingNormalState()) return false;
        if (!width || !height || width > unsigned(INT32_MAX) || height > unsigned(INT32_MAX)) return false;
        config_.minWidth = std::min(config_.minWidth, width);
        config_.minHeight = std::min(config_.minHeight, height);
        WeakRef<CocoaWindow> self(*this);
        window.contentMinSize = NSMakeSize(config_.minWidth, config_.minHeight);
        if (!self.alive()) return false;
        [window setContentSize:NSMakeSize(width, height)];
        return true;
    }
    void setFullscreen(bool fullscreen) override {
        if (isClosed() || !window || fullscreenTransition_) return;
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
    NSCursor* currentCursor() const {
        if (cursor_ == CursorShape::Hidden && window && !window.isKeyWindow) {
            return NSCursor.arrowCursor;
        }
        return cocoaCursor(cursor_);
    }
    bool pointerInsideView() const {
        if (!window || !view || !window.isKeyWindow) return false;
        const NSPoint pt = [view convertPoint:window.mouseLocationOutsideOfEventStream fromView:nil];
        return NSPointInRect(pt, view.bounds) != NO;
    }
    void setCursor(CursorShape shape) override {
        cursor_ = shape;
        NSCursor* next = currentCursor();
        if (window && view) [window invalidateCursorRectsForView:view];
        if (next && pointerInsideView()) [next set];
    }
    void setImeCursorRect(gfx::RectF r) override {
        view.caret = NSMakeRect(r.x,r.y,r.width,r.height);
        [view.inputContext invalidateCharacterCoordinates];
    }
    void textInputChanged() override { [view validateMarkedText]; }
    bool scheduleUnmarkExpiry(std::uint64_t generation) {
        return loop_->post(WeakRef<CocoaWindow>(*this), [generation](CocoaWindow& w) {
            [w.view expireUnmark:generation];
        });
    }
    TransferCapabilities transferCapabilities() const noexcept override {
        const bool ready = isVisible() && view.press && !dragging_ && !isLocalDragActive();
        return {true, !isClosed(), true, true, ready, false};
    }
    void usePasteboard(NSPasteboard* board) {
        ownsClipboard_ = false;
        board_ = board;
    }
    bool setClipboardData(ClipboardMimeData data) override {
        PayloadWipe wipe{data};
        @autoreleasepool {
            auto items = pasteboardItems(data);
            if (isClosed() || !items.count) return false;
            [board_ clearContents];
            recordClipboardWrite([board_ writeObjects:items]);
            return ownsClipboard_;
        }
    }
    ClipboardMimeData clipboardData(std::span<const std::string_view> preferred) const override {
        if (isClosed()) return {};
        @autoreleasepool {
            for (auto type : preferred) {
                auto data = pasteboardEntry(board_, type);
                if (data.valid()) return data;
            }
            return {};
        }
    }
    std::uint64_t clipboardChangeToken() const override {
        @autoreleasepool {
            return static_cast<std::uint64_t>(board_.changeCount) + 1u;
        }
    }
    bool ownsClipboard(std::uint64_t expectedToken) const override {
        return expectedToken != 0 && ownsClipboard_ && expectedToken == ownedClipboardToken_ &&
               clipboardChangeToken() == expectedToken;
    }
    bool clearClipboard(std::uint64_t expectedToken) override {
        @autoreleasepool {

            if (!ownsClipboard(expectedToken)) return false;
            [board_ clearContents];
            ownsClipboard_ = false;
            return true;
        }
    }
    bool startDrag(ClipboardMimeData data, DragAction allowed) override {
        return startDrag(OutboundDragRequest{std::move(data), {}, allowed});
    }
    bool startDrag(OutboundDragRequest request) override {
        if (!transferCapabilities().dragReady || !request.deferredFormats.empty() ||
            !validOutbound(request)) return false;
        NSEvent* event = view.press;
        const auto point = [view convertPoint:event.locationInWindow fromView:nil];
        auto items = draggingItems(request.immediate, point);
        if (!items.count) return false;
        view.press = nil;
        drag_ = std::make_shared<NativeDrag>(request);
        dragging_ = [view beginDraggingSessionWithItems:items event:event source:view];
        if (dragging_) return true;
        drag_->finish = {};
        drag_.reset();
        return false;
    }
    bool isLocalDragActive() const noexcept override { return drag_ && !drag_->done; }
    void cancelDrag() override {
        if (auto drag = std::exchange(drag_, {})) drag->complete(false);
    }
    NSDragOperation operations() const {
        return drag_ ? nativeOperation(drag_->allowed) : NSDragOperationNone;
    }
    void ended(NSDragOperation operation) {
        dragging_ = nil;
        auto state = std::exchange(drag_, {});
        if (!state) return;
        const auto chosen = dragActions(operation);
        const bool dropped = hasAction(state->allowed, chosen) && chosen == firstAction(chosen);
        // Give the queued local button release precedence over native completion.
        loop_->post([state, dropped] { state->complete(dropped); });
    }
    NSPoint location(id<NSDraggingInfo> sender) const {
        return [view convertPoint:sender.draggingLocation fromView:nil];
    }
    template<class Event>
    NSDragOperation negotiate(id<NSDraggingInfo> sender) {
        const auto p = location(sender);
        const auto allowed = dragActions(sender.draggingSourceOperationMask);
        if (local_) {
            injectEvent(PointerMoveEvent{float(p.x), float(p.y), 0});
            return nativeOperation(firstAction(allowed));
        }
        WeakRef<CocoaWindow> self(*this);
        auto next = negotiateDrag<Event>(*this, float(p.x), float(p.y), types_, allowed, choice_);
        if (!self.alive()) return NSDragOperationNone;
        choice_ = std::move(next);
        return nativeOperation(choice_.action);
    }
    NSDragOperation enter(id<NSDraggingInfo> sender) {
        local_ = sender.draggingSource == view && drag_ && drag_->local;
        types_.clear();
        for (auto type : publicFormats) {
            if ([sender.draggingPasteboard.types containsObject:pasteboardType(type)])
                types_.emplace_back(type);
        }
        choice_ = initialChoice(types_, dragActions(sender.draggingSourceOperationMask));
        return negotiate<DragEnterEvent>(sender);
    }
    void leave() {
        if (!local_ && types_.empty()) return;
        types_.clear();
        choice_ = {};
        if (std::exchange(local_, false)) injectPlatformEvent(PointerLeaveEvent{});
        else injectPlatformEvent(DragLeaveEvent{});
    }
    bool drop(id<NSDraggingInfo> sender) {
        const auto p = location(sender);
        if (std::exchange(local_, false)) {
            types_.clear();
            choice_ = {};
            injectEvent(PointerButtonEvent{float(p.x), float(p.y), MouseButton::Left, false});
            return true;
        }
        const auto actions = dragActions(sender.draggingSourceOperationMask);
        if (!hasAction(actions, choice_.action)) {
            leave();
            return false;
        }
        WeakRef<CocoaWindow> self(*this);
        auto data = pasteboardEntry(sender.draggingPasteboard, choice_.mime);
        PayloadWipe wipe{data};
        if (!self.alive()) return false;
        if (!data.valid()) {
            leave();
            return false;
        }
        types_.clear();
        return deliverDrop(*this, float(p.x), float(p.y), actions, std::exchange(choice_, {}),
                           byteView(data.entries.front()));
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

#ifdef NUSKI_TEST_PASTEBOARD
// The native integration test uses a unique name shared by its two processes.
void selectTestPasteboard(Window& window, std::string_view name, bool release) {
    @autoreleasepool {
        auto board = [NSPasteboard pasteboardWithName:cocoaString(name)];
        static_cast<CocoaWindow&>(window).usePasteboard(board);
        if (release) [board releaseGlobally];
    }
}
#endif
} // namespace nuski::window::detail

@implementation NuskiView
- (BOOL)acceptsFirstResponder { return YES; }
- (BOOL)isFlipped { return YES; }
- (BOOL)windowShouldZoom:(NSWindow*)sender toFrame:(NSRect)newFrame {
    const NSSize contentSize = [sender contentRectForFrameRect:newFrame].size;
    if (_owner) _owner->beginZoomTransition(!sender.isZoomed, contentSize, [sender animationResizeTime:newFrame]);
    return YES;
}
- (void)windowDidEndLiveResize:(NSNotification*)notification {
    (void)notification;
    if (_owner) _owner->finishZoomTransition();
}
- (BOOL)windowShouldClose:(NSWindow*)sender {
    // The shared close path handles the veto and orders out an accepted
    // window. Keep native destruction tied to the C++ owner's lifetime.
    (void)sender;
    if (_owner) _owner->close();
    return NO;
}
- (void)windowDidChangeOcclusionState:(NSNotification*)notification {
    (void)notification;
    // The initial paint can arrive before AppKit reports a visible surface.
    if (_owner && _owner->isExposed()) _owner->requestFrame();
}
- (void)windowDidBecomeKey:(NSNotification*)notification {
    (void)notification;
    if (!_owner) return;
    if (self.window) [self.window invalidateCursorRectsForView:self];
    _owner->injectEvent(FocusEvent{true});
}
- (void)windowDidResignKey:(NSNotification*)notification {
    (void)notification;
    _lastMods = 0;
    if (_marked.length) [self.inputContext discardMarkedText];
    [self clearPreview];
    if (!_owner) return;
    if (self.window) [self.window invalidateCursorRectsForView:self];
    _owner->injectEvent(FocusEvent{false});
}
- (void)resetCursorRects {
    if (!_owner) return;
    if (NSCursor* cursor = _owner->currentCursor()) {
        [self addCursorRect:self.bounds cursor:cursor];
    }
}
- (void)windowDidMiniaturize:(NSNotification*)notification {
    if (_owner) _owner->notifyMiniaturized(true);
}
- (void)windowDidDeminiaturize:(NSNotification*)notification {
    if (_owner) _owner->notifyMiniaturized(false);
}
- (void)windowWillEnterFullScreen:(NSNotification*)notification {
    if (_owner) _owner->beginFullscreenTransition();
}
- (void)windowWillExitFullScreen:(NSNotification*)notification {
    if (_owner) _owner->beginFullscreenTransition();
}
- (void)windowDidFailToEnterFullScreen:(NSWindow*)sender {
    if (_owner) _owner->notifyFullscreen(false);
}
- (void)windowDidFailToExitFullScreen:(NSWindow*)sender {
    if (_owner) _owner->notifyFullscreen(true);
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
    if (!validCocoaSize(size, rawScale)) return;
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
    if (_owner) _owner->noteResizeSize(logW, logH);
    if (_owner) _owner->samplePresentation();
    if (_owner) _owner->injectEvent(ResizeEvent{logW, logH, physW, physH, scale});
    if (_owner) _owner->requestFrame();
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
    return _owner ? _owner->enter(sender) : NSDragOperationNone;
}
- (NSDragOperation)draggingUpdated:(id<NSDraggingInfo>)sender {
    return _owner ? _owner->negotiate<DragMoveEvent>(sender) : NSDragOperationNone;
}
- (void)draggingExited:(id<NSDraggingInfo>)sender {
    if (_owner) _owner->leave();
}
- (BOOL)performDragOperation:(id<NSDraggingInfo>)sender {
    return _owner && _owner->drop(sender);
}
- (NSDragOperation)draggingSession:(NSDraggingSession*)session
    sourceOperationMaskForDraggingContext:(NSDraggingContext)context {
    return _owner ? _owner->operations() : NSDragOperationNone;
}
- (void)draggingSession:(NSDraggingSession*)session endedAtPoint:(NSPoint)screenPoint
    operation:(NSDragOperation)operation {
    if (_owner) _owner->ended(operation);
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
    constexpr MouseButton buttons[]{
        MouseButton::Left, MouseButton::Right, MouseButton::Middle,
        MouseButton::X1, MouseButton::X2};
    if (!_owner || event.buttonNumber < 0 ||
        NSUInteger(event.buttonNumber) >= std::size(buttons)) return;
    self.press = down ? event : nil;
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
    if (!_marked.length) [self resetMark];
    _discardedMark = NO;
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
- (void)resetMark {
    self.marked = nil;
    _markedTarget.reset();
    _replacementBytes.reset();
    _originalRange = noTextRange;
    _selection = noTextRange;
}
- (BOOL)advanceImplicitMark {
    // A new mark may already be visible to AppKit while the preceding
    // commit is queued. Follow exactly that commit's revision and selection.
    if (_replacementBytes || !_owner->applyingTextInput(*_markedTarget)) return NO;
    auto next = *_markedTarget;
    ++next.revision;
    auto state = _owner->textInputContext(TextInputQuery::Utf16);
    if (!state || state->token != next) return NO;
    auto selection = state->surrounding ? selectionRange(*state->surrounding) : NSMakeRange(0, 0);
    _selection.location = selection.location + (_selection.location - _originalRange.location);
    _originalRange = selection;
    _markedTarget = next;
    return YES;
}
- (void)validateMarkedText {
    if (!_owner || !_markedTarget || !_marked.length) return;
    auto state = _owner->textInputContext();
    if (state && state->token == *_markedTarget) return;
    if ([self advanceImplicitMark]) return;
    _discardedMark = YES;
    [self resetMark];
    [self.inputContext discardMarkedText];
}
- (BOOL)replaceRange:(NSRange)range withText:(NSString*)text
            inState:(const TextInputContext&)state edit:(TextInputEdit&)edit {
    if (!state.surrounding) return NO;
    if (_marked.length && !mapMarkedRange(_marked, _originalRange, range, text, edit)) return NO;
    edit.replacement = documentRange(*state.surrounding, range);
    return edit.replacement.has_value();
}
- (void)submitReplacement:(NSRange)range text:(NSString*)text utf8:(std::string)utf8 {
    auto state = _owner->textInputContext(TextInputQuery::Utf16);
    if (!state || (_markedTarget && *_markedTarget != state->token)) return [self clearPreview];
    TextInputEdit edit{state->token, _replacementBytes, std::move(utf8)};
    if (range.location != NSNotFound && ![self replaceRange:range withText:text inState:*state edit:edit])
        return [self clearPreview];
    [self resetMark];
    _owner->submitTextInput(std::move(edit));
}
- (void)insertText:(id)value replacementRange:(NSRange)range {
    if (!_owner) return;
    [self validateMarkedText];
    if (_discardedMark) return;
    NSString* text = plainString(value);
    auto utf8 = filterCocoaText(text);
    const bool deletion = !text.length && range.location != NSNotFound && range.length;
    if (utf8.empty() && !deletion) return [self clearPreview];
    if (!_owner->managesTextInput() || (!_markedTarget && range.location == NSNotFound)) {
        [self clearPreview];
        _owner->injectEvent(TextInputEvent{std::move(utf8)});
        return;
    }
    [self submitReplacement:range text:text utf8:std::move(utf8)];
}
- (BOOL)startMark:(NSRange)replacement {
    auto state = _owner->textInputContext(TextInputQuery::Utf16);
    _originalRange = NSMakeRange(0, 0);
    if (!state) return !_owner->managesTextInput();
    if (state->token.password || state->token.readOnly) return NO;
    if (replacement.location != NSNotFound) {
        if (!state->surrounding) return NO;
        _replacementBytes = documentRange(*state->surrounding, replacement);
        if (!_replacementBytes) return NO;
        _originalRange = replacement;
    } else if (state->surrounding) {
        _originalRange = selectionRange(*state->surrounding);
    }
    _markedTarget = state->token;
    return YES;
}
- (void)sendPreview:(NSRange)selection {
    _selection = NSMakeRange(_originalRange.location + selection.location, selection.length);
    auto start = stringBytes([_marked substringToIndex:selection.location]).size();
    auto end = stringBytes([_marked substringToIndex:NSMaxRange(selection)]).size();
    ImePreeditEvent event{stringBytes(_marked), unsigned(start), unsigned(end)};
    if (_markedTarget)
        _owner->submitTextInput({*_markedTarget, _replacementBytes, {}, std::move(event)});
    else
        _owner->injectEvent(event);
}
- (void)setMarkedText:(id)value selectedRange:(NSRange)range replacementRange:(NSRange)replacement {
    if (!_owner) return;
    _imeMarked = YES;
    [self validateMarkedText];
    _discardedMark = NO;
    NSString* text = plainString(value);
    if (!text.length) return [self unmarkText];
    if (range.location == NSNotFound) range = NSMakeRange(text.length, 0);
    if (!validTextRange(text, range)) return;
    if (!_marked.length) {
        [self resetMark];
        if (![self startMark:replacement]) return;
    } else if (replacement.location != NSNotFound) {
        if (!validTextRange(_marked, replacement)) return;
        text = [_marked stringByReplacingCharactersInRange:replacement withString:text];
        range.location += replacement.location;
    }
    self.marked = text;
    [self sendPreview:range];
}
- (void)clearPreview {
    if (_marked.length && _owner) {
        if (_markedTarget) _owner->submitTextInput({*_markedTarget});
        else _owner->injectEvent(ImePreeditEvent{});
    }
    [self resetMark];
}
- (void)unmarkText {
    if (!_owner || !_markedTarget || !_marked.length) return [self clearPreview];
    _owner->submitTextInput({*_markedTarget});
    // AppKit can unmark immediately before inserting a result. Clear the
    // preview now and retain its target and range only for this event.
    self.marked = nil;
    if (!_owner->scheduleUnmarkExpiry(++_unmarkId)) [self resetMark];
}
- (void)expireUnmark:(std::uint64_t)generation {
    if (_unmarkId == generation && !_marked.length) [self resetMark];
}
- (BOOL)hasMarkedText {
    [self validateMarkedText];
    return _marked.length != 0;
}
- (NSRange)markedRange {
    return [self hasMarkedText] ? NSMakeRange(_originalRange.location, _marked.length) : noTextRange;
}
- (NSRange)selectedRange {
    if ([self hasMarkedText]) return _selection;
    if (!_owner) return noTextRange;
    auto state = _owner->textInputContext(TextInputQuery::Utf16);
    if (!state || !state->surrounding) return noTextRange;
    return selectionRange(*state->surrounding);
}
- (NSArray<NSAttributedStringKey>*)validAttributesForMarkedText { return @[]; }
- (NSAttributedString*)attributedSubstringForProposedRange:(NSRange)range actualRange:(NSRangePointer)outRange {
    if (outRange) *outRange = noTextRange;
    if (!_owner) return nil;
    [self validateMarkedText];
    auto state = _owner->textInputContext(TextInputQuery::Utf16);
    if (!state || !state->surrounding) return nil;
    const auto& context = *state->surrounding;
    NSString* text = cocoaString(context.text);
    if (_marked.length) {
        auto local = NSMakeRange(_originalRange.location - context.baseUtf16, _originalRange.length);
        if (!validTextRange(text, local)) return nil;
        text = [text stringByReplacingCharactersInRange:local withString:_marked];
    }
    return substring(text, context.baseUtf16, range, outRange);
}
- (NSUInteger)characterIndexForPoint:(NSPoint)point { return NSNotFound; }
- (NSRect)firstRectForCharacterRange:(NSRange)range actualRange:(NSRangePointer)outRange {
    if (outRange) *outRange = range;
    return [self.window convertRectToScreen:[self convertRect:_caret toView:nil]];
}
@end

namespace {
void dispatchMediaEvent(NSEvent* event) {
    if (event.type != NSEventTypeSystemDefined || event.subtype != 8) return;
    const auto data = static_cast<std::uint64_t>(event.data1);
    const auto code = static_cast<std::uint32_t>((data >> 16) & 0xFFFFULL);
    const auto state = (data >> 8) & 0xFFULL;
    if (state != 0x0A && state != 0x0B) return;
    const Key key = auxMediaKey(code);
    if (key == Key::Unknown) return;
    NSView* content = NSApp.keyWindow.contentView;
    if (![content isKindOfClass:[NuskiView class]]) return;
    auto* owner = ((NuskiView*)content).owner;
    if (!owner) return;
    owner->injectEvent(KeyEvent{key, code, state == 0x0A, (data & 0x1ULL) != 0,
                                modifiers(event), {}});
}
} // namespace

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
