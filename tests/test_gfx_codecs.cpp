// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "nuski/gfx/document_image_cache.h"
#include "nuski/gfx/painter.h"
#include "nuski/gfx/software_backend.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <initializer_list>
#include <iostream>
#include <limits>
#include <span>
#include <vector>

using namespace nuski::gfx;

namespace {

using Byte = std::uint8_t;
using Bytes = std::vector<Byte>;

void require(bool ok, const char* message) {
    if (ok) return;
    std::cerr << message << '\n';
    std::abort();
}

void put16(Bytes& data, std::size_t pos, std::uint32_t value) {
    data[pos] = Byte(value);
    data[pos + 1] = Byte(value >> 8);
}

void put32(Bytes& data, std::size_t pos, std::uint32_t value) {
    put16(data, pos, value);
    put16(data, pos + 2, value >> 16);
}

void checkDispatch(const Bytes& encoded, const Image& expected) {
    auto decoded = decodeImage(encoded);
    require(decoded && decoded->width == expected.width && decoded->height == expected.height,
            "dispatch returns the expected dimensions");
    require(decoded->pixels == expected.pixels, "dispatch returns straight RGBA pixels");
    require(!decodeImage(encoded, std::max(expected.width, expected.height) - 1), "dispatch side limit");
    require(!decodeImage(encoded, 4096, expected.width * expected.height - 1), "dispatch pixel limit");
    for (std::size_t n = 0; n < encoded.size(); ++n)
        require(!decodeImage(std::span(encoded).first(n)), "reject truncated stream");
}

Bytes gif() {
    // Clear, red, blue, end. The blue code straddles sub-blocks.
    return {'G', 'I', 'F', '8', '7', 'a', 2, 0, 1, 0, 0x80, 0, 0,
            255, 0, 0, 0, 0, 255, 0x2c, 0, 0, 0, 0, 2, 0, 1, 0, 0,
            2, 1, 0x44, 1, 0x0a, 0, 0x3b};
}

void testGif() {
    const Image expected{2, 1, {255, 0, 0, 255, 0, 0, 255, 255}};
    auto data = gif();
    checkDispatch(data, expected);
    data[4] = '9';
    data.insert(data.begin() + 19, {0x21, 0xf9, 4, 1, 0, 0, 1, 0, 0x21, 0xfe, 2, 'o', 'k', 0});
    checkDispatch(data, {2, 1, {255, 0, 0, 255, 0, 0, 255, 0}});
    data[21] = 3;
    require(!decodeGif(data), "reject short graphic control extension");

    auto partial = gif();
    partial[6] = 3;
    partial[20] = 1;
    partial[11] = 1;
    partial[28] = 0x80;
    partial.insert(partial.begin() + 29, {1, 2, 3, 4, 5, 6});
    checkDispatch(partial, {3, 1, {0, 0, 255, 255, 1, 2, 3, 255, 4, 5, 6, 255}});
    const auto second = gif();
    partial.pop_back();
    partial.insert(partial.end(), second.begin() + 19, second.end());
    auto first = decodeGif(partial);
    require(first && first->pixels[4] == 1, "ignore subsequent animation frames");
}

void testGifCompatibility() {
    const Image expected{2, 1, {255, 0, 0, 255, 0, 0, 255, 255}};
    auto data = gif();
    data[32] = 2;
    // A pad byte in the block containing EOI, then two more sub-blocks.
    data.insert(data.begin() + 34, {0, 2, 0x3b, 0x21, 1, 0});
    checkDispatch(data, expected);
    data[35] = 255;
    require(!decodeGif(data), "truncated sub-block after GIF end code");

    data = gif();
    data[31] = 0x48; // Red, blue, end without an initial Clear.
    data[33] = 0x01;
    checkDispatch(data, expected);
    data[31] = 0x4e;
    require(!decodeGif(data), "first GIF code cannot reference an empty dictionary");

    data = gif();
    data[4] = '9';
    data[6] = 3; // Expose a pixel of the red background.
    data.insert(data.begin() + 19, {0x21, 0xf9, 4, 1, 0, 0, 255, 0});
    checkDispatch(data, {3, 1, {255, 0, 0, 255, 0, 0, 255, 255, 255, 0, 0, 255}});
}

void testGifInterlace() {
    Bytes data{'G', 'I', 'F', '8', '9', 'a', 1, 0, 5, 0, 0, 0, 0,
               0x2c, 0, 0, 0, 0, 1, 0, 5, 0, 0xc2};
    for (Byte i = 0; i < 8; ++i) data.insert(data.end(), {i, 0, 0});
    // Four passes, rows 0,4,2,1,3, packed as four-bit LZW codes.
    data.insert(data.end(), {3, 4, 0x08, 0x24, 0x31, 0x09, 0, 0x3b});
    auto image = decodeGif(data);
    require(image && image->height == 5, "interlaced local palette");
    for (unsigned y = 0; y < 5; ++y) require(image->pixels[y * 4] == y, "GIF pass row order");
}

void testGifDictionary() {
    auto data = gif();
    data[6] = data[24] = 8;
    data.resize(30);
    // 3-bit codes 4,0,1,6 then 4-bit 8 (previous + first),4 (clear), then 3-bit 1,5.
    data.insert(data.end(), {4, 0x44, 0x8c, 0x94, 0x02, 0, 0x3b});
    const auto image = decodeGif(data);
    require(image && image->width == 8, "growing and clearing the GIF dictionary");
    for (unsigned x = 0; x < 8; ++x)
        require(image->pixels[x * 4 + (x % 2) * 2] == 255, "decoded repeated GIF string");
    data[31] = 0x7c;
    require(!decodeGif(data), "reject forward dictionary reference");
}

void testGifErrors() {
    auto data = gif();
    data[24] = 1;
    require(!decodeGif(data), "reject excess GIF pixels");
    data[24] = 3;
    require(!decodeGif(data), "reject GIF frame outside screen");
    data[6] = 3;
    require(!decodeGif(data), "reject early GIF end code");
    data = gif();
    data[31] = 0x54;
    require(!decodeGif(data), "reject invalid palette index");
    data[29] = 9;
    require(!decodeGif(data), "reject invalid LZW minimum");
    data = gif();
    data[30] = 255;
    require(!decodeGif(data), "truncated data sub-block");
    data = gif();
    data[33] = 0;
    require(!decodeGif(data), "missing LZW end code");
    data = gif();
    put16(data, 6, 60000);
    put16(data, 8, 60000);
    require(!decodeGif(data) && !decodeImage(data, 65535), "GIF decompression bomb");
}

Bytes dib(unsigned width, int height, unsigned depth, unsigned header = 40) {
    Bytes data(header);
    put32(data, 0, header);
    put32(data, 4, width);
    put32(data, 8, std::uint32_t(height));
    put16(data, 12, 1);
    put16(data, 14, depth);
    return data;
}

Bytes bmp(const Bytes& body, unsigned offset = 40) {
    Bytes data(14);
    data[0] = 'B';
    data[1] = 'M';
    put32(data, 2, std::uint32_t(14 + body.size()));
    put32(data, 10, 14 + offset);
    data.insert(data.end(), body.begin(), body.end());
    return data;
}

void testBmp() {
    auto body = dib(1, 2, 24);
    body.insert(body.end(), {3, 2, 1, 42, 6, 5, 4, 77});
    checkDispatch(bmp(body), {1, 2, {4, 5, 6, 255, 1, 2, 3, 255}});
    body = dib(1, -2, 32);
    body.insert(body.end(), {3, 2, 1, 0, 6, 5, 4, 128});
    checkDispatch(bmp(body), {1, 2, {1, 2, 3, 0, 4, 5, 6, 128}});
    body.back() = 0;
    checkDispatch(bmp(body), {1, 2, {1, 2, 3, 255, 4, 5, 6, 255}});
    auto data = bmp(body);
    put32(data, 2, 0);
    checkDispatch(data, {1, 2, {1, 2, 3, 255, 4, 5, 6, 255}});
    put32(data, 2, std::uint32_t(data.size() - 1));
    require(!decodeBmp(data), "nonzero BMP size still bounds pixel data");
}

void testExternalMasks() {
    auto body = dib(1, 1, 32);
    put32(body, 16, 3);
    body.insert(body.end(), {255, 0, 0, 0, 0, 255, 0, 0, 0, 0, 255, 0});
    body.insert(body.end(), {0, 0, 0, 255, 1, 2, 3, 64});
    // The same fourth word is padding for BI_BITFIELDS and a required
    // alpha mask for BI_ALPHABITFIELDS.
    checkDispatch(bmp(body, 56), {1, 1, {1, 2, 3, 255}});
    put32(body, 16, 6);
    checkDispatch(bmp(body, 56), {1, 1, {1, 2, 3, 64}});
    require(!decodeBmp(bmp(body, 52)), "pixels overlap external alpha mask");
    put32(body, 52, 0);
    require(!decodeBmp(bmp(body, 56)), "BI_ALPHABITFIELDS requires a nonzero alpha mask");
    body.resize(52);
    require(!decodeBmp(bmp(body, 52)), "truncated external alpha mask");
}

void testBitfields() {
    auto body = dib(1, 1, 32, 56);
    put32(body, 16, 3);
    put32(body, 40, 0x3ff);
    put32(body, 44, 0xffc00);
    put32(body, 48, 0x3ff00000);
    put32(body, 52, 0xc0000000);
    body.insert(body.end(), {0xff, 3, 8, 0x80});
    checkDispatch(bmp(body, 56), {1, 1, {255, 128, 0, 170}});
    put32(body, 52, 0x80000001);
    require(!decodeBmp(bmp(body, 56)), "reject overlapping bitfields");
    put32(body, 52, 0);
    put32(body, 40, 5);
    require(!decodeBmp(bmp(body, 56)), "reject non-contiguous bitfields");

    body = dib(1, -1, 24);
    put32(body, 16, 3);
    body.insert(body.end(), {255, 0, 0, 0, 0, 255, 0, 0, 0, 0, 255, 0, 1, 2, 3, 0});
    checkDispatch(bmp(body, 52), {1, 1, {1, 2, 3, 255}});
    require(!decodeBmp(bmp(body)), "pixels cannot overlap external channel masks");
}

void testBmpErrors() {
    require(!decodeBmp(bmp(dib(60000, 60000, 32)), 60000), "BMP decompression bomb");
    require(!decodeBmp(bmp(dib(1, std::numeric_limits<std::int32_t>::min(), 32))), "signed height limit");
    auto body = dib(1, 1, 24);
    body.insert(body.end(), {1, 2, 3});
    require(!decodeBmp(bmp(body)), "missing BMP row padding");
    body.push_back(0);
    require(!decodeBmp(bmp(body, 39)), "pixels overlap header");
    put32(body, 16, 1);
    require(!decodeBmp(bmp(body)), "unsupported compression");
    put32(body, 0, 0xffffffff);
    require(!decodeBmp(bmp(body)), "invalid DIB size");
}

struct Icon {
    unsigned width, height;
    Bytes bytes;
};

Bytes ico(std::initializer_list<Icon> icons) {
    Bytes data(6 + icons.size() * 16);
    put16(data, 2, 1);
    put16(data, 4, unsigned(icons.size()));
    std::size_t pos = 6;
    for (const auto& icon : icons) {
        data[pos] = Byte(icon.width);
        data[pos + 1] = Byte(icon.height);
        put32(data, pos + 8, std::uint32_t(icon.bytes.size()));
        put32(data, pos + 12, std::uint32_t(data.size()));
        data.insert(data.end(), icon.bytes.begin(), icon.bytes.end());
        pos += 16;
    }
    return data;
}

void testIconDib() {
    auto body = dib(2, 4, 32);
    body.insert(body.end(), {3, 2, 1, 0, 6, 5, 4, 0, 9, 8, 7, 0, 12, 11, 10, 0,
                             0x80, 0, 0, 0, 0x40, 0, 0, 0});
    checkDispatch(ico({{2, 2, body}}), {2, 2, {7, 8, 9, 255, 10, 11, 12, 0, 1, 2, 3, 0, 4, 5, 6, 255}});
    body[51] = 64;
    body[55] = 128; // The AND mask also marks this pixel transparent.
    body[43] = 255;
    auto alpha = decodeIco(ico({{2, 2, body}}));
    require(alpha && alpha->pixels[3] == 64 && alpha->pixels[7] == 128 &&
            alpha->pixels[11] == 255 && alpha->pixels[15] == 0, "real icon alpha overrides AND mask");
    body.pop_back();
    require(!decodeIco(ico({{2, 2, body}})), "incomplete AND mask");
    body = dib(2, 2, 1);
    body.insert(body.end(), {1, 2, 3, 0, 4, 5, 6, 0, 0x40, 0, 0, 0, 0x80, 0, 0, 0});
    checkDispatch(ico({{2, 1, body}}), {2, 1, {3, 2, 1, 0, 6, 5, 4, 255}});
}

void testIconBitfields() {
    auto body = dib(1, 2, 32);
    put32(body, 16, 3);
    body.insert(body.end(), {255, 0, 0, 0, 0, 255, 0, 0, 0, 0, 255, 0});
    body.insert(body.end(), {1, 2, 3, 64, 0x80, 0, 0, 0});
    checkDispatch(ico({{1, 1, body}}), {1, 1, {1, 2, 3, 0}});
    put32(body, 16, 6);
    body.insert(body.begin() + 52, {0, 0, 0, 255});
    checkDispatch(ico({{1, 1, body}}), {1, 1, {1, 2, 3, 64}});
}

void testIconSelection() {
    const Image expected{2, 1, {45, 126, 98, 127, 6, 7, 8, 9}};
    const Icon large{2, 1, encodePng(expected)};
    checkDispatch(large.bytes, expected);
    checkDispatch(ico({large}), expected);
    auto body = dib(1, 2, 24);
    body.insert(body.end(), {3, 2, 1, 0, 0, 0, 0, 0});
    const Icon small{1, 1, body};
    auto selected = decodeIco(ico({small, large}));
    require(selected && selected->pixels == expected.pixels, "select highest resolution valid icon");
    selected = decodeIco(ico({large, small}), 1);
    require(selected && selected->width == 1, "fall back to smaller icon within budget");
    auto broken = large;
    broken.bytes.back() ^= 1;
    selected = decodeIco(ico({broken, small}));
    require(selected && selected->pixels == Bytes{1, 2, 3, 255}, "fall back after PNG corruption");
    require(!decodeIco(ico({{1, 1, large.bytes}})), "directory and embedded PNG dimensions disagree");
    require(!decodeIco(ico({{1, 1, dib(60000, 120000, 32)}})), "oversized DIB inside icon");
    auto invalid = ico({large});
    put32(invalid, 18, 0xffffffff);
    require(!decodeIco(invalid), "icon entry offset outside file");
    put32(invalid, 18, 6);
    require(!decodeIco(invalid), "icon data overlaps directory");
}

void testJpegDispatch() {
    // Single grayscale MCU, one zero DC symbol and one AC end-of-block.
    Bytes data{255, 216, 255, 219, 0, 67, 0};
    data.insert(data.end(), 64, 8);
    data.insert(data.end(), {255, 196, 0, 38, 0, 1});
    data.insert(data.end(), 15, 0);
    data.insert(data.end(), {0, 16, 1});
    data.insert(data.end(), 15, 0);
    data.insert(data.end(), {0, 255, 192, 0, 11, 8, 0, 1, 0, 2, 1, 1, 0x11, 0,
                             255, 218, 0, 8, 1, 1, 0, 0, 63, 0, 0x3f, 255, 217});
    checkDispatch(data, {2, 1, {128, 128, 128, 255, 128, 128, 128, 255}});
    data[5] = 0;
    require(!decodeImage(data), "invalid JPEG segment length");
    require(!decodeImage(Bytes{1, 2, 3, 4}), "unknown image magic");
}

void testCacheLru() {
    DocumentImageCache cache(8);
    const Image pixel{1, 1, {1, 2, 3, 4}};
    require(cache.insert(1, "a", pixel) && cache.insert(2, "a", pixel), "generation scopes cache keys");
    require(cache.find(1, "a") && cache.insert(1, "b", pixel), "promote first entry on lookup");
    require(!cache.find(2, "a") && cache.find(1, "a"), "evict least recently used");
    require(!cache.insert(1, "a", {1, 3, Bytes(12)}), "reject image larger than budget");
    require(!cache.insert(1, "a", {2, 1, Bytes(4)}), "reject malformed replacement");
    require(!cache.insert(1, "a", {}), "reject empty image");
    require(cache.size() == 2 && cache.bytesUsed() == 8, "failed inserts preserve cache");
    const auto* previous = cache.find(1, "a");
    require(previous && cache.insert(1, "a", previous->tiles.front().image), "reinsert borrowed tile");
    require(cache.insert(1, "a", {2, 1, Bytes(8, 6)}), "replace with larger image");
    require(cache.size() == 1 && cache.bytesUsed() == 8 && !cache.find(1, "b"), "replacement accounting");
    require(cache.erase(1, "a") && !cache.erase(1, "a") && cache.bytesUsed() == 0, "erase by key");
    require(!DocumentImageCache(0).insert(1, "a", pixel), "zero budget disables caching");
}

void testCacheTiles() {
    DocumentImageCache cache;
    require(cache.byteBudget() == 64u * 1024 * 1024, "default pixel budget");
    Image banner{1025, 2051, Bytes(1025 * 2051 * 4)};
    banner.pixels[4 * (1025 * 1024 + 1024)] = 17;
    banner.pixels.back() = 201;
    require(cache.insert(1, "banner", banner), "tall banner fits without a sprite atlas");
    const auto* entry = cache.find(1, "banner");
    require(entry && entry->tiles.size() == 6 && entry->height == 2051, "two-axis tiling");
    for (const auto& tile : entry->tiles)
        require(tile.image.width <= 1024 && tile.image.height <= 1024, "bounded tile size");
    require(entry->tiles[3].image.pixels.front() == 17, "tile copy respects source stride");
    const auto& last = entry->tiles.back();
    require(last.x == 1024 && last.y == 2048 && last.image.pixels.size() == 12, "partial corner tile");
    require(last.image.pixels.back() == 201 && cache.bytesUsed() == banner.pixels.size(), "exact byte cost");
}

void testCachePurge() {
    DocumentImageCache cache;
    const Image image{1, 3, Bytes(12)};
    require(cache.insert(1, "banner", image), "cache first image");
    require(cache.insert(1, "other", image) && cache.insert(2, "banner", image), "other documents");
    require(cache.purgeGeneration(1) == 2 && cache.purgeGeneration(1) == 0, "purge document");
    require(cache.bytesUsed() == 12 && cache.find(2, "banner"), "unrelated generation survives");
    cache.clear();
    require(!cache.size() && !cache.bytesUsed() && !cache.find(2, "banner"), "clear releases all tiles");
}

void testDashedRect() {
    static_assert(sizeof(DrawPrim) == 64);
    DrawList list;
    Painter painter(list);
    painter.setSemanticId(42);
    painter.strokeDashedRect({2, 2, 11, 7}, nuski::Color{255, 0, 0}, 1, 1, 1);
    require(list.prims().size() == 16, "one dot every two pixels around the perimeter");
    for (const auto& prim : list.prims()) require(prim.semantic_id == 42, "dashes retain semantic id");
    painter.pushClip({0, 10, 11, 10});
    painter.strokeDashedRect({2, 11, 16, 7}, Rgba8{255, 0, 0, 255}, 1, 3, 2);
    painter.popClip();
    SkylineAtlas masks(AtlasFormat::R8), sprites(AtlasFormat::RGBA8);
    SoftwareBackend backend;
    require(backend.resize(20, 20, FramebufferFormat::RGBA8), "dashed stroke framebuffer");
    backend.render(list, masks, sprites);
    auto red = [&](unsigned x, unsigned y) { return backend.pixels()[(y * 20 + x) * 4]; };
    require(red(2, 2) == 255 && !red(3, 2) && red(4, 2) == 255, "one pixel dots and gaps");
    require(red(12, 4) && red(4, 8) && red(2, 6) && !red(7, 5), "dotted border has hollow center");
    require(red(4, 11) && !red(5, 11) && !red(6, 11) && red(7, 11), "dash length and spacing");
    require(!red(12, 11), "dashes respect clip");
}

void testRoundedDashes() {
    DrawList list;
    Painter painter(list);
    VectorRecording recording;
    painter.setVectorSink(&recording);
    constexpr RectF box{0, 0, 40, 20};
    painter.strokeDashedRoundedRect(box, CornerRadii::uniform(6), {10, 20, 30, 255}, 2, 5, 3);
    require(list.prims().size() > 10 && recording.commands.size() == 1, "one vector stroke for all dashes");
    bool curved = false;
    for (const auto& p : list.prims())
        if (p.p0 != p.p2 && p.p1 != p.p3) curved = true;
    require(curved && list.prims().front().p0 == 6, "follow rounded corners");
    list.clear();
    recording.clear();
    painter.strokeDashedRect(box, {}, 0, 1, 1);
    painter.strokeDashedRect(box, {}, 1, 0, 1);
    painter.strokeDashedRect(box, {}, 1, 1, -1);
    painter.strokeDashedRect(box, {}, 1, std::numeric_limits<float>::infinity(), 1);
    painter.strokeDashedRect(box, {0, 0, 0, 0}, 1, 1, 1);
    require(list.prims().empty() && recording.commands.empty(), "invalid or invisible strokes emit nothing");
    painter.strokeDashedRect(box, {}, 1, 1, 0);
    painter.strokeDashedRect(box, {}, 0.00001f, 0.00001f, 0.00001f);
    require(list.prims().size() == 1, "solid zero-gap stroke and bounded subpixel pattern");
}

void checkVectorDashes(const VectorCommand& cmd, Rgba8 color, float width, float run, float gap) {
    require(cmd.kind == VectorCmdKind::StrokePath && cmd.paint.color == color, "single straight-alpha stroke");
    require(cmd.stroke.width == width && cmd.stroke.cap == LineCap::Round && cmd.stroke.join == LineJoin::Round,
            "round vector caps and joins");
    require(cmd.stroke.dashes == std::vector<float>{run, gap}, "vector dash pattern accounts for both caps");
    require(!cmd.path.empty() && cmd.path.verbs.back() == PathVerb::Close, "closed vector dash path");
}

void testVectorDashes() {
    for (const auto color : {Rgba8{10, 20, 30, 128}, Rgba8{10, 20, 30, 255}}) {
        DrawList list;
        Painter painter(list);
        VectorRecording rec;
        painter.setVectorSink(&rec);
        constexpr RectF box{2, 4, 40, 20};
        painter.pushClip(box);
        painter.strokeDashedRect(box, color, 1, 1, 1);
        painter.strokeDashedRoundedRect(box, CornerRadii::uniform(6), color, 2, 5, 3);
        painter.popClip();
        require(rec.commands.size() == 5 && rec.commands.back().kind == VectorCmdKind::Restore,
                "no raster commands leak into the clipped vector recording");
        checkVectorDashes(rec.commands[2], color, 1, 0, 2);
        checkVectorDashes(rec.commands[3], color, 2, 3, 5);
        const auto& rounded = rec.commands[3].path;
        require(std::count(rounded.verbs.begin(), rounded.verbs.end(), PathVerb::Cubic) == 4,
                "vector corners retain their curves");
        require(rounded.points.front().x == 8 && rounded.points.front().y == 5, "inset vector centerline");
        for (const auto& p : list.prims()) require(p.clip_id != 0, "raster dashes retain the active clip");
    }
}

void testTranslucentDashes() {
    DrawList list;
    Painter painter(list);
    painter.setSemanticId(7);
    painter.strokeDashedRect({2, 2, 15, 10}, Rgba8{255, 0, 0, 128}, 1, 9, 2);
    painter.strokeDashedRoundedRect({2, 14, 30, 18}, CornerRadii::uniform(6),
                                    nuski::Color{0, 255, 0, 128}, 3, 10, 4);
    for (const auto& prim : list.prims()) require(prim.semantic_id == 7, "translucent dash semantic id");
    SkylineAtlas masks(AtlasFormat::R8), sprites(AtlasFormat::RGBA8);
    SoftwareBackend backend;
    require(backend.resize(34, 34, FramebufferFormat::RGBA8), "translucent stroke framebuffer");
    backend.render(list, masks, sprites);
    auto alpha = [&](unsigned x, unsigned y) { return backend.pixels()[(y * 34 + x) * 4 + 3]; };
    require(alpha(2, 2) == 128 && alpha(16, 2) == 128, "closing seam and square corner blend once");
    require(!alpha(11, 2) && alpha(16, 5) == 128, "translucent gaps and continuing vertical dashes");
    require(alpha(27, 15) == 128 && !alpha(19, 15) && !alpha(31, 14), "rounded dash and gap");
    for (std::size_t i = 3; i < backend.pixels().size(); i += 4)
        require(backend.pixels()[i] <= 128, "rounded chord endpoints never accumulate opacity");
}

void checkDashRectangles(RectF box, float width, float dash, float gap) {
    DrawList list;
    Painter painter(list);
    painter.strokeDashedRect(box, {10, 20, 30, 128}, width, dash, gap);
    const float perimeter = 2 * (box.width - std::min(width, box.width / 2) +
                                 box.height - std::min(width, box.height / 2));
    const auto count = unsigned(perimeter / (dash + gap));
    auto prims = list.prims();
    require(prims.size() >= count && prims.size() <= count + 4, "at most one extra rectangle per turn");
    bool vertical = false;
    for (const auto& p : prims) {
        require(p.kind == std::uint8_t(PrimKind::RoundedRect) && p.param_8_8 == 0, "filled dash rectangles");
        if (p.y1 - p.y0 == dash) vertical = true;
        for (const auto& other : prims) {
            if (&other == &p) break;
            require(p.x1 <= other.x0 || p.y1 <= other.y0 || p.x0 >= other.x1 || p.y0 >= other.y1,
                    "translucent rectangles never overlap");
        }
    }
    require(vertical, "vertical dashes stay whole");
}

void testLargeDashes() {
    checkDashRectangles({0, 0, 800, 4000}, 12, 24, 8);
    checkDashRectangles({0, 0, 3840, 2160}, 4, 16, 4);
    checkDashRectangles({0, 0, 6, 4000}, 4, 16, 4);
    DrawList list;
    Painter painter(list);
    painter.strokeDashedRoundedRect({1, 6, 40010, 6}, {}, Rgba8{0, 255, 0, 128}, 2, 20000, 1);
    require(list.prims().size() > 1 && list.prims().size() <= 8, "long runs do not exhaust the pixel budget");
    list.clear();
    painter.strokeDashedRoundedRect({0, 0, 800, 4000}, CornerRadii::uniform(16), {0, 255, 0, 128}, 10, 40, 10);
    require(list.prims().size() > 180 && list.prims().size() < 600, "only rounded corners need samples");
    require(std::any_of(list.prims().begin(), list.prims().end(),
                        [](const DrawPrim& p) { return p.y1 - p.y0 == 40; }),
            "rounded boxes also retain whole vertical runs");
}

void testDashBudgetBoundary() {
    DrawList list;
    Painter painter(list);
    for (const auto color : {Rgba8{10, 20, 30, 128}, Rgba8{10, 20, 30, 255}}) {
        list.clear();
        painter.strokeDashedRect({0, 0, 65534, 4}, color, 1, 1, 1);
        require(list.prims().size() == 65536, "exactly 65536 dots fit the centerline budget");
        list.clear();
        painter.strokeDashedRect({0, 0, 65535, 4}, color, 1, 1, 1);
        require(list.prims().size() == 1, "one excess dot falls back without partial output");
        list.clear();
        // 65536 dash starts fit, but at least one dash crosses a corner.
        painter.strokeDashedRect({0, 0, 262132, 12}, color, 1, 7, 1);
        require(list.prims().size() == 1, "corner splits count toward the budget before painting");
    }
    list.clear();
    painter.strokeDashedRect({0, 0, 262127, 13}, {}, 1, 7, 1);
    require(list.prims().size() == 65536, "65535 opaque dashes plus one split fit exactly");
}

void testDashOverflow() {
    DrawList list;
    Painter painter(list);
    VectorRecording recording;
    painter.setVectorSink(&recording);
    painter.strokeDashedRect({1, 1, 100000, 4}, {255, 0, 0, 255}, 1, 1, 1);
    painter.strokeDashedRoundedRect({1, 6, 200000, 6}, {}, Rgba8{0, 255, 0, 128}, 2, 2, 1);
    require(list.prims().size() == 2, "excessive dash counts emit one solid stroke each");
    require(recording.commands.size() == 2, "raster fallback preserves the vector strokes");
    checkVectorDashes(recording.commands[1], {0, 255, 0, 128}, 2, 0, 3);
    SkylineAtlas masks(AtlasFormat::R8), sprites(AtlasFormat::RGBA8);
    SoftwareBackend backend;
    require(backend.resize(12, 12, FramebufferFormat::RGBA8), "overflow stroke framebuffer");
    backend.render(list, masks, sprites);
    auto alpha = [&](unsigned x, unsigned y) { return backend.pixels()[(y * 12 + x) * 4 + 3]; };
    require(alpha(2, 1) == 255 && alpha(8, 4) == 255 && !alpha(8, 3), "visible solid fallback");
    require(alpha(4, 6) == 128 && alpha(4, 11) == 128 && !alpha(4, 9), "no partial translucent pass");
    list.clear();
    painter.strokeDashedRect({1.0e10f, 0, 16384, 16}, {255, 0, 0, 128}, 1, 4, 2);
    require(list.prims().size() == 1, "coordinates beyond pixel precision use the solid fallback");
}

} // namespace

int main() {
    testGif();
    testGifCompatibility();
    testGifInterlace();
    testGifDictionary();
    testGifErrors();
    testBmp();
    testBitfields();
    testExternalMasks();
    testBmpErrors();
    testIconDib();
    testIconBitfields();
    testIconSelection();
    testJpegDispatch();
    testCacheLru();
    testCacheTiles();
    testCachePurge();
    testDashedRect();
    testRoundedDashes();
    testVectorDashes();
    testTranslucentDashes();
    testLargeDashes();
    testDashBudgetBoundary();
    testDashOverflow();
}
