// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
// Independent AppKit peer for the test_native_transfer writer.
#import <AppKit/AppKit.h>

#include <cmath>
#include <cstdio>
#include <string_view>

namespace {
bool privateName(std::string_view name) {
    constexpr std::string_view prefix = "nuski-test-";
    return name.starts_with(prefix) && name.size() == prefix.size() + 32 &&
           name.find_first_not_of("0123456789abcdef", prefix.size()) == name.npos;
}

bool matchesFile(NSPasteboardItem* item, NSString* path) {
    NSString* string = [item stringForType:NSPasteboardTypeFileURL];
    if (!string.length) return false;
    NSURL* url = [NSURL URLWithString:string];
    // Foundation can decompose accented characters in filesystem paths.
    return url.isFileURL && [url.path.precomposedStringWithCanonicalMapping isEqualToString:path];
}

bool validImage(NSData* png) {
    if (!png.length) return false;
    auto* image = [[NSBitmapImageRep alloc] initWithData:png];
    if (image.pixelsWide != 1 || image.pixelsHigh != 1) return false;
    auto* pixel = [image colorAtX:0 y:0];
    return pixel && std::lround(255 * pixel.alphaComponent) == 175;
}

NSPasteboardItem* fileItem(NSString* path) {
    auto* item = [[NSPasteboardItem alloc] init];
    auto* url = [NSURL fileURLWithPath:path isDirectory:NO];
    if (![item setString:url.absoluteString forType:NSPasteboardTypeFileURL]) return nil;
    return item;
}

bool reply(NSPasteboard* board, NSData* png) {
    auto* first = fileItem(@"/tmp/Reply #1.txt");
    auto* second = fileItem(@"/tmp/日本.txt");
    if (!first || !second) return false;
    if (![first setString:@"reply\ncafé 日本" forType:NSPasteboardTypeString]) return false;
    NSData* html = [@"<i>reply 日本</i>" dataUsingEncoding:NSUTF8StringEncoding];
    if (![first setData:html forType:NSPasteboardTypeHTML]) return false;
    if (![first setData:png forType:NSPasteboardTypePNG]) return false;
    [board clearContents];
    return [board writeObjects:@[first, second]];
}

bool failed(const char* stage) {
    std::fprintf(stderr, "AppKit clipboard peer failed at %s\n", stage);
    return false;
}

bool exchange(NSPasteboard* board) {
    NSArray<NSPasteboardItem*>* items = board.pasteboardItems;
    if (items.count != 2 || !matchesFile(items[0], @"/tmp/Sample #1.txt") ||
        !matchesFile(items[1], @"/tmp/café.txt")) return failed("file URLs");
    auto* first = items.firstObject;
    if (![[first stringForType:NSPasteboardTypeString] isEqualToString:@"first\ncafé"])
        return failed("plain text");
    NSData* html = [@"<b>日本</b>" dataUsingEncoding:NSUTF8StringEncoding];
    if (![[first dataForType:NSPasteboardTypeHTML] isEqualToData:html]) return failed("HTML");
    NSData* png = [first dataForType:NSPasteboardTypePNG];
    if (!validImage(png)) return failed("PNG");
    return reply(board, png) || failed("reply");
}
} // namespace

int main(int argc, char** argv) {
    if (argc != 2 || !privateName(argv[1])) return 2;
    @autoreleasepool {
        NSString* name = [NSString stringWithUTF8String:argv[1]];
        return exchange([NSPasteboard pasteboardWithName:name]) ? 0 : 1;
    }
}
