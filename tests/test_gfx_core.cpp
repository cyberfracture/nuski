// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "nuski/core/thread_pool.h"
#include "nuski/gfx/image.h"
#include "nuski/gfx/painter.h"
#include "nuski/gfx/sdf_common.h"
#include "nuski/gfx/software_backend.h"

#include <array>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <future>
#include <iostream>

using namespace nuski::gfx;

static_assert(sizeof(DrawPrim) == 64 && alignof(DrawPrim) == 16);
static_assert(sizeof(ClipRect) == 32 && alignof(ClipRect) == 16);
static_assert(std::is_trivially_copyable_v<DrawPrim> && std::is_trivially_copyable_v<ClipRect>);
static_assert(offsetof(DrawPrim, p0) == 16 && offsetof(DrawPrim, fill_rgba) == 32);
static_assert(offsetof(DrawPrim, clip_id) == 40 && offsetof(DrawPrim, param_8_8) == 46);
static_assert(offsetof(DrawPrim, semantic_id) == 48 && offsetof(DrawPrim, aux0) == 52);
static_assert(Rgba8{0x12, 0x34, 0x56, 0x78}.pack() == 0x78563412u);

namespace {

void require(bool success, const char* message) {
    if (success) return;
    std::cerr << message << '\n';
    std::abort();
}

Rgba8 pixel(std::span<const std::uint8_t> bytes, unsigned stride, unsigned x, unsigned y) {
    const auto p = bytes.subspan((y * stride + x) * 4, 4);
    return {p[0], p[1], p[2], p[3]};
}

Rgba8 pixel(const Image& image, unsigned x, unsigned y) {
    return pixel(image.pixels, image.width, x, y);
}

Rgba8 pixel(const SoftwareBackend& backend, unsigned x, unsigned y) {
    return pixel(backend.pixels(), backend.width(), x, y);
}

void testClips() {
    DrawList list;
    list.reserve(8, 8);
    Painter painter(list);
    painter.setSemanticId(72);
    painter.pushClip({0, 0, 10, 10}, {4, 0, 0, 0});
    painter.pushClip({1, 1, 9, 9}, {0, 0, 4, 0});
    painter.fillRoundedRect({0, 0, 12, 12}, {}, {255, 0, 0, 255});
    require(list.prims().size() == 1, "one visible primitive");
    const auto clip = list.prims().front().clip_id;
    require(list.prims().front().semantic_id == 72, "semantic ID is recorded");
    require(list.clips().size() == 3 && list.clipParents()[clip] == 1, "rounded clip ancestry");
    require(list.clipBounds(clip).x == 1 && list.clipBounds(clip).width == 9, "intersected clip bounds");
    painter.pushClip({10, 1, 10, 8});
    painter.fillRoundedRect({0, 0, 20, 20}, {}, {255, 255, 255, 255});
    require(list.prims().size() == 1, "half-open touching clip suppresses primitive");
    painter.popClip();
    painter.popClip();
    painter.pushClip({1, 1, 9, 9}, {0, 0, 4, 0});
    require(list.clips().size() == 3, "repeated clip is interned");

    SkylineAtlas masks(AtlasFormat::R8), sprites(AtlasFormat::RGBA8);
    SoftwareBackend backend;
    require(backend.resize(12, 12, FramebufferFormat::RGBA8), "clip framebuffer");
    backend.render(list, masks, sprites);
    require(pixel(backend, 0, 2).a == 0, "child bounds clip left edge");
    require(pixel(backend, 1, 1).a > 0 && pixel(backend, 1, 1).a < 255, "rounded ancestor AA");
    require(pixel(backend, 9, 9).a == 0, "rounded child clips opposite corner");
    require(pixel(backend, 1, 8) == Rgba8{255, 0, 0, 255}, "clip preserves interior");
    list.clear();
    require(list.prims().empty() && list.clips().size() == 1, "clear resets primitive and clip state");
}

void testAtlasPacking() {
    SkylineAtlas atlas(AtlasFormat::R8, 1);
    const auto a = atlas.allocate(2, 2), b = atlas.allocate(3, 1), c = atlas.allocate(1, 3);
    require(a.has_value() && b.has_value() && c.has_value(), "allocate small atlas regions");
    require(a->rect == AtlasRect{1, 1, 2, 2}, "the first region has a gutter");
    require(b->rect == AtlasRect{5, 1, 3, 1}, "same height bucket shares shelf");
    require(c->rect.y == 5, "the next height bucket starts a new shelf");
    require(atlas.pageSize(a->page) == 1024, "initial atlas page size");
    atlas.clearDirty(a->page);
    const std::uint8_t texels[]{20, 40, 60, 80};
    require(atlas.write(*a, texels), "atlas upload succeeds");
    require(atlas.dirtyRect(a->page) == AtlasRect{0, 0, 4, 4}, "dirty region includes gutter");
    require(atlas.pagePixels(a->page)[0] == 20 && atlas.pagePixels(a->page)[3 * 1024 + 3] == 80,
            "gutter repeats the edge texels");

    const auto large = atlas.allocate(1500, 1500);
    require(large.has_value() && atlas.pageSize(a->page) == 2048, "atlas grows once");
    require(atlas.valid(*a) && atlas.pagePixels(a->page)[3 * 2048 + 3] == 80, "growth preserves old regions");
    const auto full = atlas.allocate(2046, 2046);
    require(full.has_value() && full->epoch > large->epoch, "unfenced overflow resets the epoch");
    require(!atlas.valid(*a) && !atlas.write(*a, texels), "stale regions cannot overwrite the new page");
    require(atlas.dirtyRect(full->page) == AtlasRect{0, 0, 2048, 2048}, "reset dirties the page");
}

void testAtlasHistory() {
    SkylineAtlas atlas(AtlasFormat::R8, 1);
    const auto a = atlas.allocate(1, 1).value();
    const auto b = atlas.allocate(1, 1).value();
    const std::uint8_t pixel[]{128};
    const auto start = atlas.pageMutationSerial(0);
    require(atlas.pageContentEpoch(0) == 1 && !atlas.pageContentEpoch(1), "initial content epoch");
    require(atlas.dirtyRectSince(0, 0) == AtlasRect{0, 0, 1024, 1024}, "new consumer needs full page");
    require(atlas.dirtyRectSince(1, 0).empty(), "absent page has no changes");
    require(atlas.write(a, pixel), "first write");
    atlas.clearDirty(0);
    const auto middle = atlas.pageMutationSerial(0);
    require(atlas.write(b, pixel), "second slot write");
    atlas.clearDirty(0);
    require(atlas.dirtyRectSince(0, start) == AtlasRect{0, 0, 6, 3}, "independent union with gutters");
    require(atlas.dirtyRectSince(0, middle) == AtlasRect{3, 0, 3, 3}, "later consumer sees one write");
    require(atlas.dirtyRectSince(0, middle + 1).empty(), "up to date consumer");
    require(atlas.pageContentEpoch(0) == 1, "fresh writes preserve content epoch");
    require(atlas.write(a, pixel) && atlas.pageContentEpoch(0) == 2, "overwrite bumps content epoch");
    const auto serial = atlas.pageMutationSerial(0);
    for (unsigned i = 0; i < 65; ++i) require(atlas.write(a, pixel), "fill history");
    require(atlas.dirtyRectSince(0, serial) == AtlasRect{0, 0, 1024, 1024}, "history overflow");
    const auto beforeGrow = atlas.pageMutationSerial(0);
    const auto content = atlas.pageContentEpoch(0);
    require(atlas.allocate(1500, 1500).has_value(), "grow page");
    atlas.clearDirty(0);
    require(atlas.pageContentEpoch(0) == content + 1, "growth changes content epoch");
    require(atlas.dirtyRectSince(0, beforeGrow) == AtlasRect{0, 0, 2048, 2048}, "growth needs full page");
    const auto beforeReset = atlas.pageMutationSerial(0);
    require(atlas.allocate(2046, 2046).has_value(), "replace page");
    require(atlas.dirtyRectSince(0, beforeReset) == AtlasRect{0, 0, 2048, 2048}, "reset needs full page");
}

void testAtlasFences() {
    SkylineAtlas atlas(AtlasFormat::RGBA8, 2);
    const auto a = atlas.allocate(1, 1);
    require(a.has_value() && atlas.pinPage(a->page, 11), "pin first page");
    require(atlas.pinPage(a->page, 11) && atlas.pinPage(a->page, 22), "pin multiple frames");
    const std::uint8_t texels[]{2, 4, 8, 16};
    require(!atlas.write(*a, texels), "pinned texels cannot be modified");
    const auto b = atlas.allocate(1, 1);
    require(b.has_value() && b->page != a->page, "allocation skips pinned pages");
    require(atlas.pinPage(b->page, 11), "one frame can pin two pages");
    require(!atlas.allocate(2046, 2046), "overflow declines while all pages are pinned");
    atlas.releaseFrameFence(11);
    require(!atlas.write(*a, texels) && atlas.write(*b, texels), "a second frame keeps the first page pinned");
    atlas.releaseFrameFence(22);
    require(atlas.write(*a, texels), "last fence releases the page");
}

void testPngRoundTrip() {
    Image image{257, 70, std::vector<std::uint8_t>(257 * 70 * 4)};
    for (std::size_t i = 0; i < image.pixels.size(); ++i) image.pixels[i] = std::uint8_t(i * 73 + i / 13);
    auto data = encodePng(image);
    const auto result = decodePng(data);
    require(result.has_value(), "stored DEFLATE PNG decodes");
    require(result->width == image.width && result->height == image.height, "PNG dimensions round-trip");
    require(result->pixels == image.pixels, "PNG round-trip is byte exact across stored blocks");
    data[data.size() / 2] ^= 1;
    require(!decodePng(data), "corrupted PNG CRC fails");
    require(encodePng(Image{1, 1, {1, 2, 3}}).empty(), "PNG encoder validates the input size");
}

// Independent PNG fixtures generated with Python's zlib, with fixed and dynamic Huffman blocks.
constexpr std::uint8_t dynamicPng[] = {
    0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52,
    0x00, 0x00, 0x00, 0x20, 0x00, 0x00, 0x00, 0x19, 0x08, 0x06, 0x00, 0x00, 0x00, 0x50, 0x0f, 0x2c,
    0x91, 0x00, 0x00, 0x02, 0x07, 0x49, 0x44, 0x41, 0x54, 0x78, 0xda, 0xc5, 0x96, 0x61, 0x68, 0x1a,
    0x77, 0x18, 0xc6, 0xcf, 0x2a, 0x66, 0x62, 0xac, 0x31, 0xcc, 0x22, 0x1a, 0x05, 0x57, 0xe1, 0x98,
    0x22, 0xd8, 0x28, 0x56, 0x9d, 0xad, 0x53, 0xb8, 0x2e, 0x90, 0xe4, 0x20, 0xa9, 0x20, 0xf3, 0x08,
    0xa1, 0xfd, 0x30, 0x0c, 0xb8, 0xb5, 0x5f, 0x6c, 0x11, 0xda, 0x52, 0xb2, 0x2c, 0xb0, 0x65, 0x20,
    0xab, 0x5f, 0xd6, 0x21, 0xac, 0x13, 0x5c, 0x94, 0x6c, 0x6e, 0xd9, 0xac, 0x82, 0x9d, 0x24, 0xdd,
    0x8d, 0x30, 0x37, 0x99, 0x4e, 0xc8, 0xaa, 0x38, 0x1d, 0x32, 0x57, 0xcb, 0x6d, 0x32, 0x37, 0xb7,
    0x64, 0x6e, 0x91, 0xdb, 0xbf, 0xdd, 0x05, 0xd4, 0x65, 0x49, 0x33, 0x69, 0xf3, 0xe1, 0xc7, 0xeb,
    0xc3, 0x73, 0x2f, 0xfc, 0x3f, 0x3c, 0x3e, 0xbc, 0x10, 0x04, 0x41, 0x64, 0x1f, 0x9d, 0xb3, 0x75,
    0x98, 0x29, 0x6c, 0xf2, 0x59, 0xf0, 0xc6, 0x50, 0xbf, 0xa6, 0x71, 0x94, 0x6b, 0xae, 0xcb, 0x07,
    0xd1, 0xda, 0x31, 0x3e, 0x46, 0xe8, 0x04, 0x8e, 0xaa, 0x49, 0xe4, 0xaa, 0x9c, 0x92, 0xcc, 0x96,
    0xc7, 0xa5, 0x9e, 0x92, 0x55, 0xe6, 0x2b, 0x60, 0x70, 0x28, 0x77, 0x56, 0x1e, 0x5d, 0x9f, 0x51,
    0xe2, 0xd9, 0xf3, 0xaa, 0x4c, 0xfa, 0xa2, 0xba, 0x98, 0xba, 0xa2, 0x25, 0x92, 0xaf, 0xe8, 0x37,
    0xd7, 0x5e, 0x37, 0x32, 0x70, 0xaf, 0x89, 0xb7, 0xfa, 0x96, 0x45, 0x92, 0x78, 0x07, 0x51, 0xc4,
    0x83, 0x23, 0xba, 0xd8, 0x07, 0xa3, 0x48, 0x24, 0x8a, 0x4e, 0x2e, 0x27, 0x26, 0xa6, 0xc3, 0x9f,
    0x59, 0x9d, 0x4b, 0x5f, 0xda, 0xdc, 0xc1, 0xac, 0x7d, 0x3e, 0x90, 0x9f, 0xf2, 0xfa, 0x69, 0x6c,
    0x31, 0x07, 0x3c, 0xa0, 0xd1, 0xea, 0xa3, 0xc3, 0xad, 0x83, 0x98, 0x87, 0xc0, 0x03, 0x20, 0xb6,
    0x18, 0x06, 0xe4, 0x01, 0x0d, 0xe8, 0x71, 0x6b, 0xfa, 0x11, 0x83, 0xf0, 0x2a, 0x6b, 0xa0, 0x41,
    0xb2, 0x06, 0x20, 0xf2, 0x9f, 0xa9, 0x21, 0x7b, 0xd3, 0x91, 0x7d, 0x7d, 0xcf, 0xb8, 0xff, 0xa2,
    0x3e, 0xba, 0x10, 0xc0, 0xa1, 0x08, 0xb4, 0xfd, 0xde, 0x66, 0x2f, 0x9f, 0xb3, 0x8b, 0xef, 0xda,
    0x75, 0x1f, 0x3a, 0x0e, 0x99, 0xc9, 0x93, 0x74, 0xcd, 0x16, 0xc2, 0xc4, 0x9a, 0x63, 0x2c, 0x74,
    0xe3, 0x74, 0x3f, 0xa7, 0x61, 0xe7, 0x42, 0xf5, 0x33, 0x83, 0x70, 0xcd, 0xc1, 0x17, 0x12, 0xe7,
    0x04, 0xa1, 0xea, 0x05, 0x91, 0xaf, 0x72, 0x59, 0x82, 0x97, 0xe7, 0xa4, 0xd1, 0xd2, 0x82, 0xcc,
    0x55, 0xb8, 0x06, 0x3b, 0x72, 0xd7, 0xe5, 0x9e, 0xf5, 0x1b, 0xca, 0xd9, 0xec, 0xa2, 0x8a, 0x97,
    0x0e, 0xab, 0x19, 0xa9, 0x9b, 0x5a, 0x45, 0xf2, 0x13, 0xbd, 0x64, 0x0d, 0x37, 0x16, 0xf1, 0x2f,
    0x4c, 0x99, 0xd5, 0xaf, 0x2d, 0x9b, 0x89, 0x1c, 0x42, 0xc4, 0xbf, 0x1b, 0x71, 0xc7, 0xee, 0x8e,
    0x3a, 0x23, 0x35, 0xd4, 0xbb, 0xfc, 0xdb, 0xc4, 0x7c, 0xf8, 0x2f, 0x2b, 0xb2, 0x74, 0xc8, 0xa6,
    0x0b, 0xb2, 0xec, 0xd3, 0x81, 0x81, 0xa9, 0x49, 0x3f, 0xcd, 0x22, 0x46, 0xef, 0xff, 0x0b, 0x40,
    0x20, 0xf2, 0xad, 0x9d, 0x67, 0xa8, 0xf5, 0x28, 0x7d, 0x2a, 0x84, 0xdb, 0xe1, 0x78, 0xfc, 0x93,
    0x3e, 0x6c, 0x78, 0x06, 0x84, 0x50, 0x08, 0x02, 0x01, 0x53, 0x01, 0x31, 0x03, 0x50, 0x00, 0x06,
    0x70, 0x00, 0x4e, 0x00, 0x3e, 0x02, 0xac, 0x00, 0x52, 0x80, 0x3c, 0xe0, 0x6e, 0x5b, 0x90, 0x7e,
    0x27, 0x3b, 0xf7, 0x6f, 0x03, 0xbe, 0x02, 0x14, 0x00, 0xf7, 0x1e, 0xec, 0xbf, 0x3a, 0x30, 0x0c,
    0xa6, 0x09, 0x30, 0x06, 0x78, 0xbe, 0x63, 0x9f, 0x0a, 0x61, 0x83, 0x0a, 0xca, 0x4e, 0xb3, 0x37,
    0x9f, 0xfd, 0x2f, 0xbf, 0x53, 0x43, 0x2f, 0x41, 0xb3, 0xa4, 0x8b, 0xee, 0xd9, 0xba, 0xc4, 0x74,
    0x77, 0x17, 0x5e, 0x35, 0x00, 0x00, 0x02, 0x08, 0x49, 0x44, 0x41, 0x54, 0x34, 0x5f, 0x66, 0xb9,
    0x36, 0x5e, 0xeb, 0x8f, 0x36, 0xde, 0xe0, 0xe2, 0xf5, 0x37, 0x07, 0x7d, 0xb5, 0xb7, 0xf9, 0x21,
    0xe2, 0x5d, 0x81, 0xb0, 0xfa, 0xbe, 0x08, 0xae, 0x44, 0x24, 0x50, 0xf9, 0x96, 0x94, 0x53, 0xfa,
    0x54, 0x86, 0x16, 0x92, 0x30, 0x96, 0xcb, 0xc8, 0x35, 0xeb, 0x77, 0x94, 0xe6, 0x6c, 0x49, 0x35,
    0x99, 0xfe, 0x41, 0x3d, 0x9d, 0xfa, 0x49, 0xab, 0x4b, 0x36, 0xf4, 0xc8, 0xda, 0x9f, 0xc6, 0x79,
    0x9c, 0x66, 0xf2, 0xae, 0x3e, 0x61, 0x71, 0x26, 0xb8, 0x88, 0x3b, 0x7e, 0x64, 0x84, 0x88, 0x89,
    0x47, 0x37, 0x23, 0x32, 0x34, 0xb3, 0xac, 0x98, 0x28, 0x86, 0x87, 0xad, 0x92, 0x25, 0xbd, 0x4d,
    0x11, 0x7c, 0xd6, 0xce, 0x08, 0x3c, 0x37, 0xc5, 0xf3, 0xd3, 0xdc, 0x62, 0x0f, 0xd5, 0x84, 0xdb,
    0x60, 0xad, 0x4e, 0xbd, 0xd0, 0xda, 0xdd, 0x57, 0xb4, 0x7a, 0xd9, 0x6f, 0x6b, 0x42, 0x33, 0x00,
    0x03, 0x04, 0x00, 0x2b, 0x3b, 0x34, 0xd7, 0xa3, 0xf1, 0xe9, 0xe3, 0x06, 0x8c, 0x6a, 0x42, 0x21,
    0x15, 0x8c, 0xed, 0x80, 0x3c, 0xac, 0xd6, 0xee, 0xf3, 0xfb, 0x17, 0x3a, 0x74, 0x5b, 0x13, 0xe6,
    0xbb, 0x9a, 0xef, 0xe1, 0x35, 0xbb, 0x87, 0x7d, 0x28, 0x00, 0xe1, 0xe4, 0x7b, 0xf4, 0xe8, 0xd6,
    0xc7, 0xcc, 0x50, 0x33, 0xce, 0xf2, 0x6d, 0xdc, 0xee, 0xf7, 0x34, 0x3e, 0xe7, 0xce, 0xd6, 0xd3,
    0x83, 0xae, 0xda, 0x37, 0x7c, 0x07, 0x51, 0x14, 0x60, 0xd5, 0x8a, 0x08, 0xad, 0xfc, 0x28, 0x31,
    0x97, 0x7f, 0x95, 0x6a, 0x4a, 0x4d, 0x19, 0x5c, 0x80, 0x60, 0x61, 0xae, 0x4f, 0xce, 0x59, 0x3f,
    0xac, 0x84, 0xb2, 0x7c, 0x95, 0x37, 0x3d, 0xa4, 0x9e, 0x4f, 0x1d, 0xd5, 0xba, 0x93, 0x72, 0xbd,
    0x73, 0xed, 0x98, 0x71, 0x1a, 0xd7, 0x99, 0x26, 0x57, 0x4d, 0x16, 0x24, 0x71, 0x0a, 0xd1, 0xc5,
    0xc7, 0x47, 0x14, 0x31, 0xeb, 0xa8, 0x24, 0x82, 0xa1, 0xbc, 0xe5, 0xb3, 0x13, 0x8c, 0xf0, 0x8c,
    0x75, 0x73, 0xe9, 0xbc, 0x8d, 0x08, 0x5e, 0xb4, 0x17, 0x03, 0x57, 0xa6, 0x32, 0x7e, 0xda, 0x87,
    0xe2, 0x0c, 0xd5, 0x84, 0xff, 0x97, 0x17, 0x5b, 0xbd, 0xec, 0x1f, 0x7c, 0x13, 0xce, 0x18, 0x2e,
    0x51, 0x4d, 0x98, 0xa7, 0x9a, 0x6d, 0x91, 0xec, 0xd4, 0xf0, 0x1e, 0xfa, 0xce, 0x3e, 0xbf, 0xef,
    0xd4, 0x6d, 0x4d, 0xf8, 0xdf, 0x93, 0xbd, 0x87, 0xdf, 0xcb, 0x84, 0xbe, 0x85, 0x18, 0xe4, 0xf7,
    0x74, 0xde, 0x16, 0xc1, 0x94, 0x34, 0x7f, 0x61, 0x29, 0x36, 0xfe, 0xe8, 0xcf, 0x34, 0x48, 0x6e,
    0xb1, 0xce, 0x1c, 0x24, 0x6a, 0x1c, 0xfe, 0x26, 0xf1, 0xa4, 0xc0, 0x59, 0x15, 0x89, 0xdc, 0x95,
    0xa7, 0x24, 0xf3, 0xe5, 0xa7, 0xa5, 0xde, 0x92, 0x4a, 0xa6, 0x2b, 0x1c, 0x87, 0x91, 0xdc, 0x49,
    0xf9, 0xe4, 0x3a, 0xa2, 0x9c, 0xce, 0x8e, 0xa9, 0x34, 0xe9, 0xd3, 0x6a, 0x73, 0xca, 0xae, 0x45,
    0x93, 0x67, 0xf4, 0xd8, 0x9a, 0xc3, 0x08, 0xe1, 0xe7, 0x4c, 0x9c, 0xd5, 0x0b, 0x16, 0x61, 0xe2,
    0x32, 0x02, 0xc7, 0xe7, 0x46, 0x7c, 0xb1, 0x85, 0xd1, 0x50, 0xe4, 0x1a, 0x1a, 0x5d, 0xbe, 0x3e,
    0x81, 0x87, 0x6f, 0x58, 0x1d, 0x4b, 0x8b, 0x36, 0x57, 0x30, 0x6c, 0x9f, 0x0d, 0xdc, 0x9c, 0xf2,
    0xf8, 0x69, 0x55, 0x31, 0xaf, 0xeb, 0x26, 0x5c, 0xe9, 0xba, 0xdd, 0x3c, 0xad, 0xdd, 0xfd, 0x9f,
    0x5b, 0xbd, 0xec, 0x1f, 0xfc, 0x4d, 0x38, 0x67, 0x18, 0xea, 0xba, 0x09, 0xaf, 0x76, 0xdd, 0x70,
    0xf7, 0xba, 0x74, 0xf7, 0x14, 0xec, 0xe1, 0x3b, 0x76, 0xf5, 0x1f, 0x84, 0x90, 0xdd, 0x71, 0xb3,
    0xb9, 0xba, 0x6e, 0xba, 0x13, 0x7b, 0xdc, 0x80, 0xdd, 0x37, 0x23, 0x67, 0x5f, 0xfb, 0x7f, 0x03,
    0x72, 0xfa, 0xc7, 0xde, 0xda, 0x98, 0x3c, 0x6b, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44,
    0xae, 0x42, 0x60, 0x82,
};

constexpr std::uint8_t rgbPng[] = {
    0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52,
    0x00, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00, 0x01, 0x08, 0x02, 0x00, 0x00, 0x00, 0x94, 0x82, 0x83,
    0xe3, 0x00, 0x00, 0x00, 0x06, 0x74, 0x52, 0x4e, 0x53, 0x00, 0x08, 0x00, 0x10, 0x00, 0x18, 0x51,
    0x9c, 0x77, 0x76, 0x00, 0x00, 0x00, 0x09, 0x49, 0x44, 0x41, 0x54, 0x78, 0x01, 0x63, 0xe0, 0x10,
    0x90, 0x60, 0x64, 0x62, 0xbd, 0xa1, 0x8e, 0x2b, 0x00, 0x00, 0x00, 0x09, 0x49, 0x44, 0x41, 0x54,
    0x4e, 0xc9, 0xab, 0x00, 0x00, 0x04, 0x16, 0x01, 0x81, 0x83, 0x48, 0x78, 0x2c, 0x00, 0x00, 0x00,
    0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82,
};

constexpr std::uint8_t grayPng[] = {
    0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52,
    0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x01, 0x08, 0x00, 0x00, 0x00, 0x00, 0xd1, 0x49, 0x20,
    0x56, 0x00, 0x00, 0x00, 0x02, 0x74, 0x52, 0x4e, 0x53, 0x00, 0x29, 0x34, 0x21, 0x55, 0x54, 0x00,
    0x00, 0x00, 0x05, 0x49, 0x44, 0x41, 0x54, 0x78, 0x01, 0x63, 0xd0, 0xbc, 0x34, 0xec, 0xda, 0x63,
    0x00, 0x00, 0x00, 0x06, 0x49, 0x44, 0x41, 0x54, 0x02, 0x00, 0x01, 0x29, 0x00, 0xfe, 0xa8, 0x1b,
    0x7d, 0xda, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82,
};

constexpr std::uint8_t grayAlphaPng[] = {
    0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52,
    0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x01, 0x08, 0x04, 0x00, 0x00, 0x00, 0x5e, 0x2b, 0xb7,
    0x01, 0x00, 0x00, 0x00, 0x06, 0x49, 0x44, 0x41, 0x54, 0x78, 0x01, 0x63, 0x50, 0xe4, 0x76, 0x2c,
    0xbc, 0x2b, 0x60, 0x00, 0x00, 0x00, 0x07, 0x49, 0x44, 0x41, 0x54, 0xde, 0x07, 0x00, 0x01, 0xee,
    0x01, 0x2e, 0x71, 0xa2, 0x35, 0xc5, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42,
    0x60, 0x82,
};

constexpr std::uint8_t indexedPng[] = {
    0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52,
    0x00, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00, 0x03, 0x08, 0x03, 0x00, 0x00, 0x01, 0x16, 0xf1, 0x75,
    0x1b, 0x00, 0x00, 0x00, 0x09, 0x50, 0x4c, 0x54, 0x45, 0xff, 0x00, 0x00, 0x00, 0xff, 0x00, 0x00,
    0x00, 0xff, 0x2d, 0x4a, 0xcd, 0x8a, 0x00, 0x00, 0x00, 0x02, 0x74, 0x52, 0x4e, 0x53, 0x00, 0x80,
    0x9b, 0x2b, 0x4e, 0x18, 0x00, 0x00, 0x00, 0x0b, 0x49, 0x44, 0x41, 0x54, 0x78, 0x01, 0x63, 0x60,
    0x60, 0x60, 0x62, 0x60, 0x62, 0x64, 0x60, 0x2e, 0xe9, 0xbb, 0x34, 0x00, 0x00, 0x00, 0x0c, 0x49,
    0x44, 0x41, 0x54, 0x64, 0x60, 0x60, 0x60, 0x64, 0x62, 0x00, 0x00, 0x00, 0x52, 0x00, 0x0a, 0x7b,
    0xdd, 0x42, 0xd9, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82,
};

void testDynamicPng() {
    const auto dynamic = decodePng(dynamicPng);
    require(dynamic.has_value() && dynamic->width == 32 && dynamic->height == 25, "dynamic PNG dimensions");
    for (unsigned y = 0; y < dynamic->height; ++y) {
        for (unsigned x = 0; x < dynamic->width; ++x) {
            const Rgba8 expected{std::uint8_t(x * 7 + y * 11), std::uint8_t(x * 3 + (y % 5) * 29),
                                 std::uint8_t((x ^ y) * 13), std::uint8_t(255 - x * 3)};
            require(pixel(*dynamic, x, y) == expected, "dynamic Huffman and all five PNG filters");
        }
    }
    auto bytes = std::span(dynamicPng);
    for (std::size_t size = 0; size < bytes.size(); ++size)
        require(!decodePng(bytes.first(size)), "truncated PNG is rejected");
}

void testPngColorTypes() {
    const auto rgb = decodePng(rgbPng);
    require(rgb.has_value(), "fixed Huffman RGB PNG");
    require(pixel(*rgb, 0, 0) == Rgba8{8, 16, 24, 0}, "RGB transparent color key");
    require(pixel(*rgb, 1, 0) == Rgba8{1, 2, 3, 255}, "RGB always expands to RGBA");

    const auto gray = decodePng(grayPng);
    require(gray.has_value(), "gray PNG");
    require(pixel(*gray, 0, 0) == Rgba8{41, 41, 41, 0}, "gray transparent color key");
    require(pixel(*gray, 1, 0) == Rgba8{212, 212, 212, 255}, "gray PNG expands to RGB");

    const auto alpha = decodePng(grayAlphaPng);
    require(alpha.has_value(), "gray alpha PNG");
    require(pixel(*alpha, 0, 0) == Rgba8{33, 33, 33, 11}, "gray alpha PNG preserves alpha");

    const auto indexed = decodePng(indexedPng);
    require(indexed.has_value(), "Adam7 indexed PNG");
    constexpr Rgba8 palette[]{{255, 0, 0, 0}, {0, 255, 0, 128}, {0, 0, 255, 255}};
    for (unsigned y = 0; y < indexed->height; ++y) {
        for (unsigned x = 0; x < indexed->width; ++x)
            require(pixel(*indexed, x, y) == palette[(x + y) % 3], "Adam7 indexed pixels and transparency");
    }
}

// Small, single-block PNG fixtures with explicit scanline and chunk contents.
using PngByte = std::uint8_t;
using PngBytes = std::vector<PngByte>;

void pngWord(PngBytes& out, std::uint32_t value) {
    for (int shift = 24; shift >= 0; shift -= 8) out.push_back(PngByte(value >> shift));
}

void pngChunk(PngBytes& out, const char* name, const PngBytes& data) {
    pngWord(out, std::uint32_t(data.size()));
    const auto start = out.size();
    out.insert(out.end(), name, name + 4);
    out.insert(out.end(), data.begin(), data.end());
    std::uint32_t crc = 0xffffffffu;
    for (auto i = start; i < out.size(); ++i) {
        crc ^= out[i];
        for (int bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320u : 0u);
    }
    pngWord(out, ~crc);
}

PngBytes pngStored(const PngBytes& rows) {
    const auto n = rows.size();
    require(n <= 65535, "PNG fixture fits in one stored DEFLATE block");
    PngBytes block{0x78, 0x01, 1, PngByte(n), PngByte(n >> 8), PngByte(~n), PngByte(~n >> 8)};
    block.insert(block.end(), rows.begin(), rows.end());
    unsigned a = 1, b = 0;
    for (auto byte : rows) {
        a = (a + byte) % 65521;
        b = (b + a) % 65521;
    }
    pngWord(block, (b << 16) | a);
    return block;
}

PngBytes makePng(unsigned width, unsigned height, PngByte depth, PngByte type, bool adam7,
                 const PngBytes& rows, const PngBytes& key = {}, const PngBytes& palette = {}) {
    PngBytes header;
    pngWord(header, width);
    pngWord(header, height);
    header.insert(header.end(), {depth, type, 0, 0, PngByte(adam7)});
    PngBytes out{137, 80, 78, 71, 13, 10, 26, 10};
    pngChunk(out, "IHDR", header);
    if (!palette.empty()) pngChunk(out, "PLTE", palette);
    if (!key.empty()) pngChunk(out, "tRNS", key);
    pngChunk(out, "IDAT", pngStored(rows));
    pngChunk(out, "IEND", {});
    return out;
}

void testPngQrPattern() {
    // A QR finder pattern with a white border. Each row has seven padding bits.
    constexpr unsigned rows[]{0x1ff, 0x101, 0x17d, 0x145, 0x145, 0x145, 0x17d, 0x101, 0x1ff};
    PngBytes data;
    for (auto bits : rows)
        data.insert(data.end(), {0, PngByte(bits >> 1), PngByte((bits << 7) | 0x7f)});
    const auto image = decodePng(makePng(9, 9, 1, 0, false, data));
    require(image.has_value(), "1-bit QR pattern decodes");
    for (unsigned y = 0; y < 9; ++y) {
        for (unsigned x = 0; x < 9; ++x) {
            const PngByte gray = rows[y] & (256u >> x) ? 255 : 0;
            require(pixel(*image, x, y) == Rgba8{gray, gray, gray, 255}, "1-bit QR pixel");
        }
    }
}

PngBytes pngSampleRows(unsigned depth, bool adam7) {
    // Linear pixel numbers for a 9x5 image, in Adam7 transmission order.
    const PngBytes passes[]{{0, 8}, {4}, {36, 40, 44}, {2, 6}, {38, 42}, {18, 20, 22, 24, 26},
                            {1, 3, 5, 7}, {19, 21, 23, 25}, {37, 39, 41, 43},
                            {9, 10, 11, 12, 13, 14, 15, 16, 17}, {27, 28, 29, 30, 31, 32, 33, 34, 35}};
    PngBytes rows;
    auto appendRow = [&](const PngBytes& indices) {
        rows.push_back(1); // Sub filter on packed bytes, including padding.
        unsigned bits = 0, used = 0, left = 0;
        for (auto index : indices) {
            bits = (bits << depth) | (index % (1u << depth));
            used += depth;
            if (used == 8) {
                rows.push_back(PngByte(bits - left));
                left = bits;
                bits = used = 0;
            }
        }
        if (used) rows.push_back(PngByte((bits << (8 - used)) - left));
    };
    if (adam7) {
        for (const auto& row : passes) appendRow(row);
    } else {
        for (unsigned y = 0; y < 5; ++y) {
            PngBytes row;
            for (unsigned x = 0; x < 9; ++x) row.push_back(PngByte(y * 9 + x));
            appendRow(row);
        }
    }
    return rows;
}

void checkPngSamples(PngByte depth, bool adam7) {
    const auto rows = pngSampleRows(depth, adam7);
    const unsigned count = 1u << depth;
    PngBytes palette;
    for (unsigned i = 0; i < count; ++i)
        palette.insert(palette.end(), {PngByte(i), PngByte(255 - i), 42});
    const auto gray = decodePng(makePng(9, 5, depth, 0, adam7, rows, {0, 1}));
    const auto indexed = decodePng(makePng(9, 5, depth, 3, adam7, rows, {0, 123}, palette));
    require(gray && indexed, "grayscale and palette scanlines decode");
    constexpr PngByte alpha[]{0, 123};
    for (unsigned i = 0; i < 45; ++i) {
        const auto v = PngByte(i % count);
        const auto level = PngByte(v * (255 / (count - 1)));
        const Rgba8 expected{level, level, level, PngByte(v == 1 ? 0 : 255)};
        require(pixel(*gray, i % 9, i / 9) == expected, "grayscale tRNS uses unscaled sample");
        const Rgba8 color{v, PngByte(255 - v), 42, PngByte(v < 2 ? alpha[v] : 255)};
        require(pixel(*indexed, i % 9, i / 9) == color, "palette tRNS defaults to opaque");
    }
}

void testPngWideSamples() {
    // Three pixels in one row. Adam7 transmits x=0,2,1 in separate passes.
    // The first two samples differ only in a low byte of the transparency key.
    for (bool interlaced : {false, true}) {
        const PngBytes grayRows = interlaced ? PngBytes{0, 18, 52, 0, 255, 0, 0, 18, 53}
                                              : PngBytes{1, 18, 52, 0, 1, 237, 203};
        const auto gray = decodePng(makePng(3, 1, 16, 0, interlaced, grayRows, {18, 52}));
        require(gray && gray->pixels == PngBytes{18, 18, 18, 0, 18, 18, 18, 255, 255, 255, 255, 255},
                "16-bit gray filters and tRNS preserve low-byte differences");
        const PngBytes rgbRows = interlaced
            ? PngBytes{0, 1, 2, 3, 4, 5, 6, 0, 7, 8, 9, 10, 11, 12, 0, 1, 2, 3, 4, 5, 7}
            : PngBytes{1, 1, 2, 3, 4, 5, 6, 0, 0, 0, 0, 0, 1, 6, 6, 6, 6, 6, 5};
        const auto rgb = decodePng(makePng(3, 1, 16, 2, interlaced, rgbRows, {1, 2, 3, 4, 5, 6}));
        require(rgb && rgb->pixels == PngBytes{1, 3, 5, 0, 1, 3, 5, 255, 7, 9, 11, 255},
                "16-bit RGB compares all six tRNS bytes");
    }
    const auto opaque = decodePng(makePng(1, 1, 16, 0, false, {0, 1, 0}));
    require(opaque && pixel(*opaque, 0, 0).a == 255, "0x0100 is opaque without tRNS");
}

void testPngAlphaSamples() {
    for (bool interlaced : {false, true}) {
        const PngBytes grayRows = interlaced ? PngBytes{0, 1, 2, 3, 4, 0, 5, 6, 7, 8}
                                              : PngBytes{1, 1, 2, 3, 4, 4, 4, 4, 4};
        const auto gray = decodePng(makePng(2, 1, 16, 4, interlaced, grayRows));
        require(gray && gray->pixels == PngBytes{1, 1, 1, 3, 5, 5, 5, 7}, "16-bit gray alpha high bytes");
        const PngBytes rgbaRows = interlaced
            ? PngBytes{0, 1, 2, 3, 4, 5, 6, 7, 8, 0, 9, 10, 11, 12, 13, 14, 15, 16}
            : PngBytes{1, 1, 2, 3, 4, 5, 6, 7, 8, 8, 8, 8, 8, 8, 8, 8, 8};
        const auto rgba = decodePng(makePng(2, 1, 16, 6, interlaced, rgbaRows));
        require(rgba && rgba->pixels == PngBytes{1, 3, 5, 7, 9, 11, 13, 15}, "16-bit RGBA high bytes");
        const auto rgb8 = decodePng(makePng(1, 1, 8, 2, interlaced, {0, 1, 2, 3}));
        const auto ga8 = decodePng(makePng(1, 1, 8, 4, interlaced, {0, 1, 2}));
        const auto rgba8 = decodePng(makePng(1, 1, 8, 6, interlaced, {0, 1, 2, 3, 4}));
        require(rgb8 && ga8 && rgba8, "8-bit truecolor and alpha with empty passes");
    }
}

void testPngRejections() {
    for (PngByte depth : std::array<PngByte, 3>{1, 2, 4}) {
        for (PngByte type : std::array<PngByte, 3>{2, 4, 6})
            require(!decodePng(makePng(1, 1, depth, type, false, {0, 0})), "illegal sub-byte color type");
    }
    for (PngByte depth : std::array<PngByte, 5>{0, 3, 7, 12, 32})
        require(!decodePng(makePng(1, 1, depth, 0, false, {0, 0})), "invalid grayscale depth");
    for (PngByte type : std::array<PngByte, 4>{1, 5, 7, 255})
        require(!decodePng(makePng(1, 1, 8, type, false, {0, 0})), "unknown PNG color type");
    const PngBytes palette{1, 2, 3, 4, 5, 6};
    require(!decodePng(makePng(1, 1, 16, 3, false, {0, 0, 0}, {}, palette)), "16-bit palette");
    require(!decodePng(makePng(1, 1, 2, 3, true, {0, 0x80}, {}, palette)), "index outside palette");
    require(!decodePng(makePng(1, 1, 1, 3, false, {0, 0}, {}, PngBytes(9))), "oversized palette");
    require(!decodePng(makePng(1, 1, 16, 6, false, PngBytes(9), PngBytes(6))), "RGBA forbids tRNS");
    require(!decodePng(makePng(32769, 1, 1, 0, false, PngBytes(4098))), "PNG width limit");
    require(!decodePng(makePng(1, 32769, 1, 0, false, {0})), "PNG height limit");
    require(!decodePng(makePng(5001, 5000, 1, 0, false, {0})), "PNG header exceeds 25 MP");
    require(!decodePng(makePng(4096, 4096, 16, 6, true, {0})), "filter bytes exceed 128 MiB");
}

void testSvgShapes() {
    constexpr auto svg = R"SVG(<svg viewBox="0 0 16 16">
      <defs><linearGradient id="shift">
        <stop offset="0" stop-color="red"/><stop offset="100%" style="stop-color:blue"/>
      </linearGradient></defs>
      <rect x="2" y="2" width="12" height="6" fill="url(#shift)"/>
      <g transform="translate(3 12)"><circle r="2" fill="lime"/></g>
      <line x1="7" x2="14" y1="12" y2="12" stroke="cyan" stroke-width="2"/>
    </svg>)SVG";
    const auto image = rasterizeSvg(svg, 16, 16);
    require(image.has_value(), "SVG with gradient and groups");
    require(pixel(*image, 2, 4).r > 230 && pixel(*image, 13, 4).b > 230, "linear gradient endpoints");
    require(pixel(*image, 3, 12) == Rgba8{0, 255, 0, 255}, "group transform positions circle");
    require(pixel(*image, 10, 11) == Rgba8{0, 255, 255, 255}, "SVG line stroke");
    require(pixel(*image, 0, 0).a == 0, "SVG viewport outside geometry stays transparent");
}

void testSvgInlineStyles() {
    constexpr auto svg = R"SVG(<svg width="12" height="4">
      <rect width="4" height="4" fill="lime" style="; fill : red ;; broken; fill: blue "/>
      <rect x="4" width="4" height="4" fill="lime" style=";;broken;fill: ;"/>
      <rect x="8" width="4" height="4" style="fill:red;broken"/>
    </svg>)SVG";
    const auto image = rasterizeSvg(svg, 12, 4);
    require(image.has_value(), "SVG inline styles");
    require(pixel(*image, 2, 2) == Rgba8{0, 0, 255, 255}, "last declaration overrides fill attribute");
    require(pixel(*image, 6, 2) == Rgba8{0, 255, 0, 255}, "empty declaration falls back to attribute");
    require(pixel(*image, 10, 2) == Rgba8{255, 0, 0, 255}, "incomplete final declaration is ignored");
}

void testSvgPath() {
    constexpr auto svg = R"SVG(<svg width="24" height="16">
      <path d="M1 1 L8 1 H14 V3 C16 3 16 5 14 5 S12 7 14 7
               Q16 7 16 9 T14 11 A2 2 0 0 1 12 13 h-9 v-2 a2 2 0 0 1-2-2 Z
               M3 3 v4 h4 v-4 z" fill="#f00"/>
      <ellipse cx="20" cy="4" rx="2" ry="3" fill="#00f"/>
      <polygon points="18 9 23 9 20 13" fill="#0f0"/>
      <polyline points="18 14, 20 14, 23 14" stroke="white" fill="none"/>
    </svg>)SVG";
    const auto image = rasterizeSvg(svg, 24, 16);
    require(image.has_value(), "SVG path command families and other shapes");
    require(pixel(*image, 5, 4).a == 0, "opposite winding creates a hole");
    require(pixel(*image, 9, 4) == Rgba8{255, 0, 0, 255}, "SVG path interior");
    require(pixel(*image, 20, 4) == Rgba8{0, 0, 255, 255}, "SVG ellipse");
    require(pixel(*image, 20, 10) == Rgba8{0, 255, 0, 255}, "SVG polygon");
    require(pixel(*image, 20, 14).a == 128, "SVG polyline coverage");
    require(!rasterizeSvg("<svg><path d='M 0'/></svg>", 16, 16), "SVG rejects truncated path data");
    require(!rasterizeSvg("<svg/>", 65535, 16), "SVG rejects an oversized viewport");
}

void testPathCoverage() {
    const std::array triangle{PathContour{{{0, 0}, {1, 0}, {0, 1}}, true}};
    const auto fill = Painter::rasterizePathToMask(triangle, 2, 2);
    require(fill.has_value() && fill->pixels == std::vector<std::uint8_t>{128, 0, 0, 0},
            "scanline integration covers a half pixel exactly");

    const std::array line{PathContour{{{1, 1}, {3, 1}}, false}};
    const auto stroke = Painter::rasterizePathToMask(line, 4, 2, {1, LineJoin::Miter, LineCap::Square, 4});
    require(stroke.has_value() && stroke->pixels == std::vector<std::uint8_t>{64, 128, 128, 64, 64, 128, 128, 64},
            "square cap extends the half-pixel stroke");
}

void testSdf() {
    require(sdf::sdRoundedBox(-4.5f, -4.5f, 5, 5, 4, 0, 0, 0) > 0, "TL radius cuts off corner");
    require(sdf::sdRoundedBox(4.5f, -4.5f, 5, 5, 4, 0, 0, 0) == -0.5f, "TR radius is independent");
    require(sdf::insetBorderCoverage(-0.5f, 1) == 1, "inset border occupies the full edge pixel");
    require(sdf::sdCapsule(1, 1, 1, 1, 1, 1, 2) == -2, "zero-length capsule is a disk");
    require(sdf::roundedBoxShadow(5, 0, 5, 5, 0, 0, 0, 0, 0) == 0.5f,
            "a sharp shadow covers half a pixel at its edge");
    require(sdf::roundedBoxShadow(0, 8, 5, 5, 0, 0, 0, 0, 1) == 0.f,
            "a blurred shadow vanishes beyond its sampling interval");
    const float edge = sdf::roundedBoxShadow(5, 0, 5, 5, 0, 0, 0, 0, 1);
    require(edge > 0.49f && edge < 0.5f, "a blurred edge integrates a truncated Gaussian");
}

void testRoundedStroke() {
    DrawList list;
    Painter painter(list);
    painter.strokeRoundedRect({1, 1, 6, 6}, CornerRadii::uniform(1), 1, {0, 200, 100, 128});
    SkylineAtlas masks(AtlasFormat::R8), sprites(AtlasFormat::RGBA8);
    SoftwareBackend backend;
    require(backend.resize(8, 8, FramebufferFormat::RGBA8), "stroke framebuffer");
    backend.render(list, masks, sprites);
    require(pixel(backend, 3, 1) == Rgba8{0, 100, 50, 128}, "inset stroke uses premultiplied color");
    require(pixel(backend, 3, 2).a == 0, "inset stroke preserves the transparent interior");
}

DrawList makeScene(const SkylineAtlas& masks, const SkylineAtlas& sprites, AtlasRegion glyph, AtlasRegion sprite) {
    require(masks.valid(glyph) && sprites.valid(sprite), "software textures are resident");
    DrawList list;
    Painter painter(list);
    painter.fillRoundedRect({1, 1, 8, 7}, {1, 2, 1, 0}, {220, 30, 10, 255});
    painter.drawShadow({13, 3, 4, 3}, CornerRadii::uniform(1), {}, 1, {0, 0, 0, 200});
    painter.drawCapsule({22, 4}, {28, 4}, 2, {0, 160, 255, 255});
    painter.drawGlyph({2, 11, 4, 4}, glyph, {255, 255, 255, 255}, Bilinear | StemDarkening);
    painter.drawSprite({9, 11, 4, 4}, sprite);
    return list;
}

void verifyFrame(SoftwareBackend& backend, const DrawList& list, const SkylineAtlas& masks,
                 const SkylineAtlas& sprites) {
    require(backend.resize(32, 20, FramebufferFormat::RGBA8), "create RGBA8 framebuffer");
    backend.render(list, masks, sprites);
    require(pixel(backend, 4, 3) == Rgba8{220, 30, 10, 255}, "opaque interior span");
    require(pixel(backend, 14, 4).a > 128, "rounded Gaussian shadow");
    require(pixel(backend, 25, 4) == Rgba8{0, 160, 255, 255}, "capsule interior");
    require(pixel(backend, 3, 12).a == glyphStemDarkening[128], "bilinear glyph and stem darkening");
    require(pixel(backend, 10, 12) == Rgba8{20, 40, 60, 128}, "premultiplied RGBA sprite");
}

void testSoftwareBackend() {
    SkylineAtlas masks(AtlasFormat::R8), sprites(AtlasFormat::RGBA8);
    const auto glyph = masks.allocate(1, 1), sprite = sprites.allocate(1, 1);
    require(glyph.has_value() && sprite.has_value(), "allocate software textures");
    const std::uint8_t coverage[]{128}, texel[]{20, 40, 60, 128};
    require(masks.write(*glyph, coverage) && sprites.write(*sprite, texel), "upload software textures");
    const auto list = makeScene(masks, sprites, *glyph, *sprite);
    SoftwareBackend backend;
    verifyFrame(backend, list, masks, sprites);
    const auto hash = backend.frameDigest();
    const auto expected = std::vector(backend.pixels().begin(), backend.pixels().end());
    backend.render(list, masks, sprites);
    require(hash == backend.frameDigest() && std::ranges::equal(expected, backend.pixels()), "identical frame renders");
    for (std::size_t skip = 0; skip < list.prims().size(); ++skip) {
        DrawList subset;
        for (std::size_t i = 0; i < list.prims().size(); ++i) {
            if (i != skip) subset.append(list.prims()[i]);
        }
        backend.render(subset, masks, sprites);
        require(backend.frameDigest() != hash, "each primitive kind contributes to the frame digest");
    }
    require(backend.resize(32, 20), "create BGRA8 framebuffer");
    backend.render(list, masks, sprites, {100, 60, 20, 255});
    require(pixel(backend, 10, 12) == Rgba8{70, 70, 70, 255}, "BGRA premultiplied sRGB source-over");
}

void testClipInterningAndAncestry() {
    DrawList list;
    list.reserve(0, 2050);
    std::vector<std::uint16_t> ids;
    ids.reserve(2048);
    for (int i = 0; i < 2048; ++i) {
        list.pushClip({float(i % 64), float(i / 64), 10.0f, 10.0f});
        DrawPrim p{};
        p.x0 = float(i % 64);
        p.y0 = float(i / 64);
        p.x1 = p.x0 + 5.0f;
        p.y1 = p.y0 + 5.0f;
        list.append(p);
        ids.push_back(list.prims().back().clip_id);
        list.popClip();
    }
    require(list.clips().size() == 2049, "2048 distinct clips plus root");
    require(!list.clipHasRoundedAncestor(0), "root clip has no rounded ancestor");
    require(!list.clipHasRoundedAncestor(ids.front()), "rect clip has no rounded ancestor");

    for (int i = 2047; i >= 0; --i) {
        list.pushClip({float(i % 64), float(i / 64), 10.0f, 10.0f});
        DrawPrim p{};
        p.x0 = float(i % 64);
        p.y0 = float(i / 64);
        p.x1 = p.x0 + 5.0f;
        p.y1 = p.y0 + 5.0f;
        list.append(p);
        require(list.prims().back().clip_id == ids[std::size_t(i)], "re-interning preserves exact ID");
        list.popClip();
    }
    require(list.clips().size() == 2049, "no duplicate clips added");

    list.pushClip({0, 0, 50, 50}, CornerRadii::uniform(6));
    list.pushClip({5, 5, 20, 20});
    DrawPrim roundedChild{};
    roundedChild.x0 = 6;
    roundedChild.y0 = 6;
    roundedChild.x1 = 12;
    roundedChild.y1 = 12;
    list.append(roundedChild);
    const auto childId = list.prims().back().clip_id;
    require(list.clipHasRoundedAncestor(list.clipParents()[childId]), "rounded clip flagged");
    require(list.clipHasRoundedAncestor(childId), "rect child under rounded clip inherits flag");
    list.popClip();
    list.popClip();

    list.clear();
    require(list.clips().size() == 1, "clear resets clips while retaining table capacity");
    list.pushClip({1, 2, 10, 10});
    require(list.clips().size() == 2, "clip interning works after clear");
}

void testPainterRoundedAndGradient() {
    DrawList list;
    Painter painter(list);
    painter.setSemanticId(321);
    require(painter.semanticId() == 321, "semanticId getter returns current id");

    const Rgba8 fill{200, 40, 20, 255};
    const Rgba8 border{10, 220, 80, 255};
    painter.drawRoundedRect({2, 2, 12, 12}, CornerRadii::uniform(2), fill, 2.0f, border);
    require(list.prims().size() == 1, "drawRoundedRect emits one primitive");
    const auto combined = list.prims().back();
    require(combined.kind == std::uint8_t(PrimKind::RoundedRect), "combined prim is RoundedRect");
    require(combined.fill_rgba == fill.premultiply().pack(), "combined fill color");
    require(combined.aux_rgba == border.premultiply().pack(), "combined border color");
    require(combined.param_8_8 == 512, "border width encoded as 8.8 fixed point");

    painter.fillVerticalGradient({18, 2, 10, 12}, CornerRadii::uniform(1),
                                 {255, 0, 0, 255}, {0, 0, 255, 255});
    require(list.prims().size() == 2, "fillVerticalGradient emits one primitive");
    require((list.prims().back().flags & VerticalGradient) != 0, "VerticalGradient flag set");

    SkylineAtlas masks(AtlasFormat::R8), sprites(AtlasFormat::RGBA8);
    SoftwareBackend backend;
    require(backend.resize(32, 16, FramebufferFormat::RGBA8), "painter test framebuffer");
    backend.render(list, masks, sprites);
    require(pixel(backend, 8, 8) == fill, "drawRoundedRect fills interior");
    require(pixel(backend, 8, 2) == border, "drawRoundedRect draws inset border");
    require(pixel(backend, 23, 3).r > 200, "vertical gradient top favors topColor");
    require(pixel(backend, 23, 12).b > 200, "vertical gradient bottom favors bottomColor");
}

void testPartialAtlasWrite() {
    SkylineAtlas atlas(AtlasFormat::R8, 1);
    const auto slot = atlas.allocate(4, 4).value();
    const auto adjacent = atlas.allocate(4, 4).value();
    auto partial = slot;
    partial.rect.width = 2;
    const std::array<std::uint8_t, 16> pixels{255};
    require(atlas.write(partial, pixels), "write a subrectangle");
    const auto epoch = atlas.pageContentEpoch(0);
    require(atlas.pinPageForRead(0, 19), "pin partially written slot");
    require(!atlas.write(slot, pixels), "partial write consumes freshness of the full slot");
    require(!atlas.write(adjacent, {}), "invalid input leaves fresh slot available");
    require(atlas.write(adjacent, pixels), "adjacent slot remains fresh under read fence");
    require(atlas.pageContentEpoch(0) == epoch, "rejections and adjacent write preserve epoch");
    atlas.releaseFrameFence(19);
    require(atlas.write(slot, pixels) && atlas.pageContentEpoch(0) == epoch + 1,
            "full write after partial write invalidates retained content");
}

void testAtlasReadPinAndSerial() {
    SkylineAtlas atlas(AtlasFormat::R8, 1);
    const auto a = atlas.allocate(4, 4);
    require(a.has_value(), "allocate initial region");
    const auto s0 = atlas.pageMutationSerial(a->page);
    require(s0 >= 1, "new page starts with positive mutation serial");
    require(atlas.pageMutationSerial(99) == 0, "out-of-range page serial is zero");

    const std::array<std::uint8_t, 16> data1{1, 2, 3, 4};
    require(atlas.write(*a, data1), "initial unlocked write succeeds");
    const auto s1 = atlas.pageMutationSerial(a->page);
    require(s1 > s0, "write increments mutation serial");

    require(atlas.pinPageForRead(a->page, 77), "read-pin page");
    require(!atlas.write(*a, data1), "read-pin blocks overwriting existing region");

    const auto fresh = atlas.allocate(4, 4);
    require(fresh.has_value(), "read-pin allows allocating unused shelf space");
    require(fresh->page == a->page, "fresh slot stays on read-pinned page");
    require(atlas.write(*fresh, data1), "read-pin allows first write to fresh slot");
    require(!atlas.write(*fresh, data1), "read-pin rejects second write to fresh slot");
    require(!atlas.allocate(1500, 1500), "read-pin blocks grow");
    require(!atlas.allocate(2046, 2046), "read-pin blocks replacePage");

    atlas.releaseFrameFence(77);
    require(atlas.write(*a, data1), "releaseFrameFence unlocks read-pinned page");
    const auto s2 = atlas.pageMutationSerial(a->page);
    require(s2 > s1, "post-unlock write increments mutation serial");

    const auto grown = atlas.allocate(1500, 1500);
    require(grown.has_value(), "unlocked page grows");
    const auto s3 = atlas.pageMutationSerial(a->page);
    require(s3 > s2, "grow increments mutation serial");

    const auto replaced = atlas.allocate(2046, 2046);
    require(replaced.has_value(), "unlocked page replaces on overflow");
    require(atlas.pageMutationSerial(a->page) > s3, "replacePage increments mutation serial");
}

void testAtlasLruEviction() {
    SkylineAtlas atlas(AtlasFormat::R8, 2);
    const auto p0 = atlas.allocate(1500, 1500);
    const auto p1 = atlas.allocate(1500, 1500);
    require(p0.has_value(), "allocate full-ish page 0");
    require(p1.has_value(), "allocate full-ish page 1");
    require(p0->page == 0, "first large alloc on page 0");
    require(p1->page == 1, "second large alloc on page 1");

    atlas.touchPage(0);
    const auto evicted = atlas.allocate(2046, 2046);
    require(evicted.has_value(), "overflow evicts cold page");
    require(evicted->page == 1, "LRU evicts cold page 1 instead of hot page 0");
    require(atlas.valid(*p0), "hot page 0 survives eviction");

    atlas.touchPage(1);
    const auto evicted2 = atlas.allocate(2046, 2046);
    require(evicted2.has_value(), "second overflow evicts now-cold page 0");
    require(evicted2->page == 0, "LRU evicts page 0 after page 1 touched");
    require(atlas.valid(*evicted), "page 1 survives second eviction");
}

void populateClipParityScene(Painter& painter, AtlasRegion glyph, AtlasRegion sprite) {
    painter.pushClip({4.25f, 3.75f, 22.5f, 18.5f});
    painter.fillRoundedRect({0, 0, 32, 24}, {}, {210, 40, 30, 255});
    painter.fillRoundedRect({2, 2, 20, 16}, CornerRadii::uniform(4), {30, 180, 90, 255});
    painter.drawRoundedRect({6, 5, 18, 14}, CornerRadii::uniform(2),
                            {40, 80, 200, 180}, 1.5f, {255, 220, 0, 255});
    painter.fillVerticalGradient({8, 8, 22, 12}, {}, {255, 0, 128, 128}, {0, 255, 255, 128});
    painter.drawShadow({10, 10, 12, 8}, CornerRadii::uniform(2), {1, 1}, 1.5f, {0, 0, 0, 140});
    painter.drawCapsule({5, 18}, {25, 12}, 2.0f, {255, 255, 255, 200});
    painter.drawGlyph({12, 6, 10, 10}, glyph, {255, 240, 200, 255}, Bilinear | StemDarkening);
    painter.drawSprite({16, 12, 12, 10}, sprite);
    painter.popClip();
}

void testRectClipFastPathParity() {
    SkylineAtlas masks(AtlasFormat::R8), sprites(AtlasFormat::RGBA8);
    const auto glyph = masks.allocate(2, 2);
    const auto sprite = sprites.allocate(2, 2);
    require(glyph.has_value(), "allocate parity glyph");
    require(sprite.has_value(), "allocate parity sprite");
    const std::uint8_t maskBytes[]{64, 192, 128, 255};
    const std::uint8_t spriteBytes[]{
        200, 50, 20, 255, 40, 180, 60, 200,
        30, 90, 210, 160, 255, 255, 255, 255,
    };
    require(masks.write(*glyph, maskBytes), "write parity glyph");
    require(sprites.write(*sprite, spriteBytes), "write parity sprite");

    DrawList fastList;
    Painter fastPainter(fastList);
    populateClipParityScene(fastPainter, *glyph, *sprite);
    require(!fastList.clipHasRoundedAncestor(fastList.prims().front().clip_id),
            "rect clip takes fast path");

    DrawList slowList;
    Painter slowPainter(slowList);
    slowPainter.pushClip({-100, -100, 300, 300}, CornerRadii::uniform(1));
    populateClipParityScene(slowPainter, *glyph, *sprite);
    slowPainter.popClip();
    require(slowList.clipHasRoundedAncestor(slowList.prims().front().clip_id),
            "outer rounded clip forces per-pixel clipCoverage reference path");

    SoftwareBackend fastBackend, slowBackend;
    require(fastBackend.resize(32, 24, FramebufferFormat::RGBA8), "fast backend resize");
    require(slowBackend.resize(32, 24, FramebufferFormat::RGBA8), "slow backend resize");
    const Rgba8 clear{12, 24, 36, 255};
    fastBackend.render(fastList, masks, sprites, clear);
    slowBackend.render(slowList, masks, sprites, clear);
    require(fastBackend.frameDigest() == slowBackend.frameDigest(),
            "rect clip fast path digest matches reference bit-for-bit");
    require(std::ranges::equal(fastBackend.pixels(), slowBackend.pixels()),
            "rect clip fast path pixels match reference bit-for-bit");
}

void requireMatchesFreshRender(const SoftwareBackend& inc, const DrawList& list,
                               const SkylineAtlas& masks, const SkylineAtlas& sprites,
                               Rgba8 clearColor, const char* msg) {
    SoftwareBackend fresh;
    require(fresh.resize(inc.width(), inc.height(), inc.format()), "fresh reference resize");
    fresh.render(list, masks, sprites, clearColor);
    require(inc.frameDigest() == fresh.frameDigest(), msg);
    require(std::ranges::equal(inc.pixels(), fresh.pixels()), msg);
}

DrawList buildIncrementalScene(AtlasRegion sprite, int hoverTile, bool showOverlay, bool roundedAlt) {
    DrawList list;
    Painter painter(list);
    painter.fillRoundedRect({8, 8, 40, 40}, CornerRadii::uniform(4), {60, 80, 120, 255});
    painter.drawSprite({136, 12, 32, 32}, sprite);
    if (hoverTile == 0) painter.fillRoundedRect({12, 12, 24, 24}, {}, {255, 200, 40, 255});
    if (hoverTile == 1) painter.fillRoundedRect({204, 140, 36, 36}, {}, {255, 200, 40, 255});
    if (showOverlay) {
        painter.fillRoundedRect({72, 72, 112, 40}, CornerRadii::uniform(6), {220, 30, 80, 128});
    }
    painter.pushClip({10, 136, 44, 44}, CornerRadii::uniform(8));
    const Rgba8 clipColor = roundedAlt ? Rgba8{20, 220, 160, 255} : Rgba8{120, 60, 220, 255};
    painter.fillRoundedRect({0, 128, 64, 64}, {}, clipColor);
    painter.popClip();
    return list;
}

void testIncrementalCoreMutations() {
    SkylineAtlas masks(AtlasFormat::R8), sprites(AtlasFormat::RGBA8);
    const auto sprite = sprites.allocate(1, 1);
    require(sprite.has_value(), "allocate incremental sprite");
    const std::uint8_t texelA[]{20, 180, 90, 255};
    const std::uint8_t texelB[]{240, 40, 180, 255};
    require(sprites.write(*sprite, texelA), "write initial sprite");

    SoftwareBackend inc;
    require(inc.resize(256, 192, FramebufferFormat::BGRA8), "incremental framebuffer");
    const Rgba8 clearA{15, 20, 25, 255};

    auto list = buildIncrementalScene(*sprite, 0, false, false);
    inc.renderIncremental(list, masks, sprites, clearA);
    require(inc.damagedRects().size() == 1, "first incremental frame damages full viewport");
    require(inc.damagedRects()[0].width == 256 && inc.damagedRects()[0].height == 192,
            "first frame damaged rect covers viewport");
    requireMatchesFreshRender(inc, list, masks, sprites, clearA, "first frame matches fresh render");

    inc.renderIncremental(list, masks, sprites, clearA);
    require(inc.damagedRects().empty(), "unchanged frame reports zero damaged rects");
    requireMatchesFreshRender(inc, list, masks, sprites, clearA, "unchanged frame matches fresh render");

    list = buildIncrementalScene(*sprite, 1, false, false);
    inc.renderIncremental(list, masks, sprites, clearA);
    require(inc.damagedRects().size() == 2, "hover move damages old and new tiles");
    requireMatchesFreshRender(inc, list, masks, sprites, clearA, "hover move matches fresh render");

    list = buildIncrementalScene(*sprite, -1, false, false);
    inc.renderIncremental(list, masks, sprites, clearA);
    require(inc.damagedRects().size() == 1, "deletion damages one tile");
    requireMatchesFreshRender(inc, list, masks, sprites, clearA, "deletion matches fresh render");

    list = buildIncrementalScene(*sprite, -1, true, false);
    inc.renderIncremental(list, masks, sprites, clearA);
    require(inc.damagedRects().size() == 1, "adjacent dirty tiles coalesce");
    require(inc.damagedRects()[0].x == 64 && inc.damagedRects()[0].width == 128,
            "coalesced translucent damage spans two horizontal tiles");
    requireMatchesFreshRender(inc, list, masks, sprites, clearA, "translucency matches fresh render");

    list = buildIncrementalScene(*sprite, -1, true, true);
    inc.renderIncremental(list, masks, sprites, clearA);
    require(inc.damagedRects().size() == 1, "rounded clip mutation localizes to one tile");
    requireMatchesFreshRender(inc, list, masks, sprites, clearA, "rounded clip matches fresh render");

    require(sprites.write(sprites.allocate(1, 1).value(), texelB), "append independent sprite");
    inc.renderIncremental(list, masks, sprites, clearA);
    require(inc.damagedRects().empty(), "fresh sprite leaves prior tile unchanged");

    require(sprites.write(*sprite, texelB), "in-place atlas write");
    inc.renderIncremental(list, masks, sprites, clearA);
    require(inc.damagedRects().size() == 1, "atlas write localizes damage to sprite tile");
    require(inc.damagedRects()[0].x == 128 && inc.damagedRects()[0].y == 0,
            "atlas write damage rect matches sprite tile");
    requireMatchesFreshRender(inc, list, masks, sprites, clearA, "atlas write matches fresh render");

    const Rgba8 clearB{40, 10, 30, 255};
    inc.renderIncremental(list, masks, sprites, clearB);
    require(inc.damagedRects().size() == 1, "clearColor change triggers full redraw");
    require(inc.damagedRects()[0].width == 256 && inc.damagedRects()[0].height == 192,
            "clearColor change damages full viewport");
    requireMatchesFreshRender(inc, list, masks, sprites, clearB, "clearColor change matches fresh render");
}

void testIncrementalCollapseAndFallback() {
    SkylineAtlas masks(AtlasFormat::R8), sprites(AtlasFormat::RGBA8);
    SoftwareBackend inc;
    require(inc.resize(512, 512, FramebufferFormat::RGBA8), "collapse framebuffer");
    const Rgba8 clear{10, 10, 10, 255};

    DrawList emptyList;
    inc.renderIncremental(emptyList, masks, sprites, clear);

    DrawList sparse;
    Painter sp(sparse);
    int added = 0;
    for (int ty = 0; ty < 6 && added < 17; ++ty) {
        for (int tx = ty % 2; tx < 6 && added < 17; tx += 2) {
            sp.fillRoundedRect({float(tx * 64 + 8), float(ty * 64 + 8), 16, 16}, {}, {200, 100, 50, 255});
            ++added;
        }
    }
    sp.fillRoundedRect({float(6 * 64 + 8), float(6 * 64 + 8), 16, 16}, {}, {200, 100, 50, 255});
    inc.renderIncremental(sparse, masks, sprites, clear);
    require(inc.damagedRects().size() == 1, "more than 16 disjoint dirty rects collapse to bounding rect");
    require(inc.damagedRects()[0].x == 0.0f, "collapsed bounding rect left");
    require(inc.damagedRects()[0].y == 0.0f, "collapsed bounding rect top");
    require(inc.damagedRects()[0].width == 448.0f, "collapsed bounding rect expands right for 18th tile");
    require(inc.damagedRects()[0].height == 448.0f, "collapsed bounding rect expands bottom for 18th tile");
    requireMatchesFreshRender(inc, sparse, masks, sprites, clear, "collapsed damage matches fresh render");

    DrawList big;
    Painter bp(big);
    bp.fillRoundedRect({0, 0, 512, 320}, {}, {30, 60, 90, 255});
    inc.renderIncremental(big, masks, sprites, clear);
    require(inc.damagedRects().size() == 1, ">40% dirty tiles falls back to full redraw");
    require(inc.damagedRects()[0].width == 512 && inc.damagedRects()[0].height == 512,
            "full fallback reports full viewport damage");
    requireMatchesFreshRender(inc, big, masks, sprites, clear, "full fallback matches fresh render");
}

bool inInnerBorderBox(unsigned x, unsigned y) {
    return x >= 4 && x < 12 && y >= 4 && y < 12;
}

void testTransparentInsetBorder() {
    DrawList list;
    Painter painter(list);
    painter.drawRoundedRect({2, 2, 12, 12}, {}, {0, 0, 0, 0}, 2.0f, {0, 0, 0, 0});
    require(list.prims().empty(), "fully transparent fill and border emits no primitive");

    const Rgba8 red{255, 0, 0, 255};
    const Rgba8 transparent{};
    painter.drawRoundedRect({2, 2, 12, 12}, {}, red, 2.0f, {0, 255, 0, 0});
    require(list.prims().size() == 1, "opaque fill with transparent border emits one primitive");
    require(list.prims()[0].param_8_8 == 512, "transparent border preserves 2px fixed width");
    require(list.prims()[0].aux_rgba == 0, "transparent border premultiplies to zero");

    SkylineAtlas masks(AtlasFormat::R8), sprites(AtlasFormat::RGBA8);
    SoftwareBackend backend;
    require(backend.resize(16, 16, FramebufferFormat::RGBA8), "transparent border framebuffer");
    backend.render(list, masks, sprites, transparent);
    for (unsigned y = 2; y < 14; ++y) {
        for (unsigned x = 2; x < 14; ++x) {
            const Rgba8 expected = inInnerBorderBox(x, y) ? red : transparent;
            require(pixel(backend, x, y) == expected, "transparent border carves outer 2px ring");
        }
    }
}

void requireFastMatchesRoundedRef(unsigned width, unsigned height, RectF outerRounded,
                                  RectF innerClip, RectF rect, const char* msg) {
    DrawList fastList;
    Painter fastPainter(fastList);
    fastPainter.pushClip(innerClip);
    fastPainter.fillRoundedRect(rect, {}, {220, 60, 40, 255});
    fastPainter.popClip();
    require(!fastList.clipHasRoundedAncestor(fastList.prims()[0].clip_id),
            "fast candidate uses rect clip");

    DrawList slowList;
    Painter slowPainter(slowList);
    slowPainter.pushClip(outerRounded, CornerRadii::uniform(1));
    slowPainter.pushClip(innerClip);
    slowPainter.fillRoundedRect(rect, {}, {220, 60, 40, 255});
    slowPainter.popClip();
    slowPainter.popClip();
    require(slowList.clipHasRoundedAncestor(slowList.prims()[0].clip_id),
            "reference uses rounded ancestor clip");

    SkylineAtlas masks(AtlasFormat::R8), sprites(AtlasFormat::RGBA8);
    SoftwareBackend fastBackend, slowBackend;
    require(fastBackend.resize(width, height, FramebufferFormat::RGBA8), "parity fast resize");
    require(slowBackend.resize(width, height, FramebufferFormat::RGBA8), "parity slow resize");
    const Rgba8 clear{10, 20, 30, 255};
    fastBackend.render(fastList, masks, sprites, clear);
    slowBackend.render(slowList, masks, sprites, clear);
    require(fastBackend.frameDigest() == slowBackend.frameDigest(), msg);
    require(std::ranges::equal(fastBackend.pixels(), slowBackend.pixels()), msg);
}

void testExtremeCoordInteriorParity() {
    requireFastMatchesRoundedRef(
        8, 8, {-100, -100, 300, 300}, {0, 0, 8, 8}, {0, 0, 8, 33554432.0f},
        "extreme coord fast path matches slow clipped reference");
    requireFastMatchesRoundedRef(
        8, 524289, {-100, -100, 300, 524500}, {0, 524288, 8, 1}, {0, 0.96875f, 8, 524288},
        "subpixel tall rect fast path matches rounded clip reference");
    requireFastMatchesRoundedRef(
        8388610, 1, {8388500.0f, -100.0f, 220.0f, 200.0f}, {8388608, 0, 2, 1}, {8388606, 0, 8, 1},
        "large viewport rect clip matches rounded ancestor reference");
}

void testAtlasMoveSemantics() {
    SkylineAtlas src(AtlasFormat::R8, 1);
    const auto r1 = src.allocate(2, 2);
    require(r1.has_value(), "allocate initial atlas region before move");
    const std::uint8_t bytes[]{10, 20, 30, 40};
    require(src.write(*r1, bytes), "write initial atlas region before move");
    const auto srcId = src.identity();

    SkylineAtlas moved(std::move(src));
    require(moved.identity() == srcId, "move ctor transfers atlas identity");
    require(src.identity() != srcId, "move ctor assigns fresh identity to moved-from source");
    require(moved.valid(*r1), "move ctor keeps moved region valid on destination");
    require(!src.valid(*r1), "move ctor invalidates old region on moved-from source");
    require(src.pageCount() == 0, "moved-from source has zero pages");

    const auto rReused = src.allocate(2, 2);
    require(rReused.has_value(), "reused moved-from source allocates new region");
    require(rReused->epoch > r1->epoch, "reused moved-from source preserves epoch monotonicity");
    require(!src.valid(*r1), "reused moved-from source rejects pre-move region");
    require(!src.write(*r1, bytes), "reused moved-from source rejects writes to pre-move region");
    require(src.valid(*rReused), "reused moved-from source accepts new region");

    SkylineAtlas dst(AtlasFormat::R8, 1);
    require(dst.allocate(2, 2).has_value(), "allocate dst page before overflow");
    const auto rDst = dst.allocate(2046, 2046);
    require(rDst.has_value(), "overflow dst to advance epoch");
    const auto dstId = dst.identity();
    const auto movedId = moved.identity();

    dst = std::move(moved);
    require(dst.identity() == movedId, "move assign transfers source identity");
    require(moved.identity() != movedId, "move assign gives moved-from source fresh identity");
    require(moved.identity() != dstId, "move assign fresh identity differs from old dst identity");
    require(dst.valid(*r1), "move assign keeps source region valid on dst");
    require(!dst.valid(*rDst), "move assign invalidates prior dst region");
    require(!moved.valid(*r1), "move assign invalidates old region on moved-from source");
    require(moved.pageCount() == 0, "move-assigned source has zero pages");

    const auto rMovedReused = moved.allocate(2, 2);
    require(rMovedReused.has_value(), "reused move-assigned source allocates new region");
    require(rMovedReused->epoch > r1->epoch, "reused move-assigned source keeps epoch monotonic");
    require(!moved.valid(*r1), "reused move-assigned source rejects pre-move region");
    require(moved.valid(*rMovedReused), "reused move-assigned source validates new region");

    const auto rDstNext = dst.allocate(2046, 2046);
    require(rDstNext.has_value(), "dst allocates replacement page after move assign");
    require(rDstNext->epoch > rDst->epoch, "dst keeps epoch monotonic across move assign");
    require(!dst.valid(*rDst), "prior dst region remains invalid after replacement");
    require(!dst.valid(*r1), "moved region becomes invalid after replacement");
}

void testAtlasCopySemantics() {
    SkylineAtlas src(AtlasFormat::R8, 1);
    const auto rSrc = src.allocate(2, 2);
    require(rSrc.has_value(), "allocate source region for copy test");
    const std::uint8_t srcBytes[]{11, 22, 33, 44};
    const std::uint8_t modBytes[]{99, 88, 77, 66};
    require(src.write(*rSrc, srcBytes), "write source region for copy test");

    SkylineAtlas copied(src);
    require(copied.identity() != src.identity(), "copy ctor assigns distinct identity");
    require(copied.valid(*rSrc), "copy ctor preserves region validity");
    require(copied.write(*rSrc, modBytes), "copy ctor storage is writable");
    require(src.pagePixels(rSrc->page)[0] == 11, "writing copy does not mutate source pixels");

    SkylineAtlas dst(AtlasFormat::R8, 1);
    require(dst.allocate(2, 2).has_value(), "allocate copy dst page");
    const auto rDstOld = dst.allocate(2046, 2046);
    require(rDstOld.has_value(), "advance copy dst epoch");
    const auto oldDstId = dst.identity();

    dst = src;
    require(dst.identity() != src.identity(), "copy assign produces identity distinct from source");
    require(dst.identity() != oldDstId, "copy assign produces fresh identity distinct from old dst");
    require(dst.valid(*rSrc), "copy assign preserves source region validity");
    require(!dst.valid(*rDstOld), "copy assign invalidates prior dst region");

    const auto rDstNext = dst.allocate(2046, 2046);
    require(rDstNext.has_value(), "copy dst allocates replacement page");
    require(rDstNext->epoch > rDstOld->epoch, "copy assign preserves destination epoch monotonicity");
    require(!dst.valid(*rDstOld), "old copy dst region stays invalid after replacement");
}

void testIncrementalMaskAtlasSwap() {
    SkylineAtlas masksDim(AtlasFormat::R8);
    SkylineAtlas masksBright(AtlasFormat::R8);
    SkylineAtlas sprites(AtlasFormat::RGBA8);
    const auto gDim = masksDim.allocate(1, 1);
    const auto gBright = masksBright.allocate(1, 1);
    require(gDim.has_value(), "allocate dim mask region");
    require(gBright.has_value(), "allocate bright mask region");
    const std::uint8_t dimByte[]{64};
    const std::uint8_t brightByte[]{255};
    require(masksDim.write(*gDim, dimByte), "write dim mask");
    require(masksBright.write(*gBright, brightByte), "write bright mask");

    require(masksDim.identity() != masksBright.identity(), "distinct mask atlases have unique identities");
    require(gDim->rect == gBright->rect, "identical glyph rect across mask atlases");
    require(gDim->page == gBright->page, "identical glyph page across mask atlases");
    require(gDim->epoch != gBright->epoch, "distinct mask atlases have unique page epochs");
    require(masksDim.pageMutationSerial(gDim->page) == masksBright.pageMutationSerial(gBright->page),
            "identical mutation serial across mask atlases");

    DrawList list;
    Painter painter(list);
    painter.fillRoundedRect({8, 8, 32, 32}, {}, {60, 80, 120, 255});
    painter.drawGlyph({136, 12, 32, 32}, *gDim, {255, 255, 255, 255});

    SoftwareBackend inc;
    require(inc.resize(256, 128, FramebufferFormat::RGBA8), "mask swap framebuffer");
    const Rgba8 clear{0, 0, 0, 255};
    inc.renderIncremental(list, masksDim, sprites, clear);
    require(pixel(inc, 144, 20) == Rgba8{64, 64, 64, 255}, "frame 1 renders dim glyph mask");

    inc.renderIncremental(list, masksBright, sprites, clear);
    require(inc.damagedRects().size() == 1, "mask atlas swap invalidates glyph tile");
    require(inc.damagedRects()[0].x == 128.0f, "mask atlas swap damage localized to glyph tile x");
    require(inc.damagedRects()[0].y == 0.0f, "mask atlas swap damage localized to glyph tile y");
    require(pixel(inc, 144, 20) == Rgba8{255, 255, 255, 255}, "frame 2 renders bright glyph after swap");
    requireMatchesFreshRender(inc, list, masksBright, sprites, clear, "mask swap matches fresh render");
}

void testIncrementalAtlasIdentitySwap() {
    SkylineAtlas masks(AtlasFormat::R8);
    SkylineAtlas spritesRed(AtlasFormat::RGBA8);
    SkylineAtlas spritesBlue(AtlasFormat::RGBA8);
    const auto rRed = spritesRed.allocate(1, 1);
    const auto rBlue = spritesBlue.allocate(1, 1);
    require(rRed.has_value(), "allocate red atlas region");
    require(rBlue.has_value(), "allocate blue atlas region");
    const Rgba8 red{220, 20, 30, 255};
    const Rgba8 blue{20, 60, 240, 255};
    const std::uint8_t redBytes[]{red.r, red.g, red.b, red.a};
    const std::uint8_t blueBytes[]{blue.r, blue.g, blue.b, blue.a};
    require(spritesRed.write(*rRed, redBytes), "write red atlas");
    require(spritesBlue.write(*rBlue, blueBytes), "write blue atlas");

    require(spritesRed.identity() != spritesBlue.identity(), "distinct atlases have unique identities");
    require(rRed->rect == rBlue->rect, "identical region rect across atlases");
    require(rRed->page == rBlue->page, "identical page index across atlases");
    require(rRed->epoch != rBlue->epoch, "distinct atlases have unique page epochs");
    require(spritesRed.pageMutationSerial(rRed->page) == spritesBlue.pageMutationSerial(rBlue->page),
            "identical mutation serial across atlases");

    const SkylineAtlas copiedBlue = spritesBlue;
    require(copiedBlue.identity() != spritesBlue.identity(), "copied atlas receives fresh identity");

    DrawList list;
    Painter painter(list);
    painter.fillRoundedRect({8, 8, 32, 32}, {}, {60, 80, 120, 255});
    painter.drawSprite({136, 12, 32, 32}, *rRed);

    SoftwareBackend inc;
    require(inc.resize(256, 128, FramebufferFormat::RGBA8), "atlas swap framebuffer");
    const Rgba8 clear{15, 20, 25, 255};
    inc.renderIncremental(list, masks, spritesRed, clear);
    require(pixel(inc, 144, 20) == red, "frame 1 renders red sprite");

    inc.renderIncremental(list, masks, spritesBlue, clear);
    require(inc.damagedRects().size() == 1, "atlas swap invalidates sprite tile");
    require(inc.damagedRects()[0].x == 128.0f, "atlas swap damage localized to sprite tile x");
    require(inc.damagedRects()[0].y == 0.0f, "atlas swap damage localized to sprite tile y");
    require(pixel(inc, 144, 20) == blue, "frame 2 renders blue sprite after atlas swap");
    requireMatchesFreshRender(inc, list, masks, spritesBlue, clear, "atlas swap matches fresh render");
}

DrawList buildClipMutationScene(RectF clipBox, CornerRadii radii) {
    DrawList list;
    Painter painter(list);
    painter.pushClip(clipBox, radii);
    painter.fillRoundedRect({0, 0, 64, 64}, {}, {200, 60, 90, 255});
    painter.popClip();
    painter.fillRoundedRect({136, 8, 32, 32}, {}, {40, 140, 200, 255});
    return list;
}

DrawList buildNestedClipMutationScene(RectF ancestorBox, CornerRadii ancestorRadii) {
    DrawList list;
    Painter painter(list);
    painter.pushClip(ancestorBox, ancestorRadii);
    painter.pushClip({12, 12, 40, 40});
    painter.fillRoundedRect({0, 0, 64, 64}, {}, {200, 60, 90, 255});
    painter.popClip();
    painter.popClip();
    painter.fillRoundedRect({136, 8, 32, 32}, {}, {40, 140, 200, 255});
    return list;
}

bool samePrimBytes(const DrawPrim& a, const DrawPrim& b) {
    return std::memcmp(&a, &b, sizeof(DrawPrim)) == 0;
}

void testIncrementalClipChainMutation() {
    SkylineAtlas masks(AtlasFormat::R8), sprites(AtlasFormat::RGBA8);
    SoftwareBackend inc;
    require(inc.resize(256, 192, FramebufferFormat::RGBA8), "clip mutation framebuffer");
    const Rgba8 clear{12, 16, 20, 255};

    const auto list1 = buildClipMutationScene({10, 10, 44, 44}, CornerRadii::uniform(4));
    inc.renderIncremental(list1, masks, sprites, clear);
    const auto digest1 = inc.frameDigest();

    const auto list2 = buildClipMutationScene({10, 10, 44, 44}, CornerRadii::uniform(18));
    require(list1.prims().size() == list2.prims().size(), "clip radius mutation keeps prim count");
    require(samePrimBytes(list1.prims()[0], list2.prims()[0]),
            "clip radius mutation keeps primitive bytes and clip_id unchanged");
    inc.renderIncremental(list2, masks, sprites, clear);
    require(inc.damagedRects().size() == 1, "clip radius mutation marks one tile dirty");
    require(inc.damagedRects()[0].x == 0.0f, "clip radius mutation localized to tile x=0");
    require(inc.damagedRects()[0].y == 0.0f, "clip radius mutation localized to tile y=0");
    require(inc.frameDigest() != digest1, "clip radius mutation updates rendered pixels");
    requireMatchesFreshRender(inc, list2, masks, sprites, clear, "clip radius mutation matches fresh render");

    const auto digest2 = inc.frameDigest();
    const auto list3 = buildClipMutationScene({14, 12, 36, 40}, CornerRadii::uniform(18));
    require(samePrimBytes(list2.prims()[0], list3.prims()[0]),
            "clip geometry mutation keeps primitive bytes and clip_id unchanged");
    inc.renderIncremental(list3, masks, sprites, clear);
    require(inc.damagedRects().size() == 1, "clip geometry mutation marks one tile dirty");
    require(inc.frameDigest() != digest2, "clip geometry mutation updates rendered pixels");
    requireMatchesFreshRender(inc, list3, masks, sprites, clear, "clip geometry mutation matches fresh render");

    const auto nested1 = buildNestedClipMutationScene({10, 10, 44, 44}, CornerRadii::uniform(2));
    inc.renderIncremental(nested1, masks, sprites, clear);
    const auto digestNested1 = inc.frameDigest();

    const auto nested2 = buildNestedClipMutationScene({10, 10, 44, 44}, CornerRadii::uniform(18));
    const auto childClipId = nested1.prims()[0].clip_id;
    require(samePrimBytes(nested1.prims()[0], nested2.prims()[0]),
            "ancestor clip mutation keeps primitive bytes and clip_id unchanged");
    require(nested1.clips()[childClipId] == nested2.clips()[childClipId],
            "ancestor clip mutation keeps child clip rect identical");
    require(nested1.clipParents()[childClipId] == nested2.clipParents()[childClipId],
            "ancestor clip mutation keeps child clip parent id identical");
    inc.renderIncremental(nested2, masks, sprites, clear);
    require(inc.damagedRects().size() == 1, "ancestor clip mutation marks one tile dirty");
    require(inc.damagedRects()[0].x == 0.0f, "ancestor clip mutation localized to tile x=0");
    require(inc.damagedRects()[0].y == 0.0f, "ancestor clip mutation localized to tile y=0");
    require(inc.frameDigest() != digestNested1, "ancestor clip mutation updates rendered pixels");
    requireMatchesFreshRender(inc, nested2, masks, sprites, clear,
                              "ancestor clip mutation matches fresh render");
}

void testAtlasUniquePageEpochsAcrossAssign() {
    SkylineAtlas copyA(AtlasFormat::R8, 1);
    SkylineAtlas copyB(AtlasFormat::R8, 1);
    const auto oldCopyA = copyA.allocate(2, 2);
    const auto regionCopyB = copyB.allocate(2, 2);
    require(oldCopyA.has_value() && regionCopyB.has_value(), "allocate initial regions for copy assign");
    require(oldCopyA->epoch != regionCopyB->epoch, "fresh atlases allocate distinct page epochs");
    copyA = copyB;
    require(!copyA.valid(*oldCopyA) && copyA.valid(*regionCopyB),
            "copy assign invalidates old A region and preserves B region");

    SkylineAtlas moveA(AtlasFormat::R8, 1);
    SkylineAtlas moveB(AtlasFormat::R8, 1);
    const auto oldMoveA = moveA.allocate(2, 2);
    const auto regionMoveB = moveB.allocate(2, 2);
    require(oldMoveA.has_value() && regionMoveB.has_value(), "allocate initial regions for move assign");
    require(oldMoveA->epoch != regionMoveB->epoch, "fresh atlases allocate distinct move epochs");
    moveA = std::move(moveB);
    require(!moveA.valid(*oldMoveA) && moveA.valid(*regionMoveB),
            "move assign invalidates old A region and preserves B region");
}

void testDamagedRectsOutwardRoundingAbove24Bit() {
    SkylineAtlas masks(AtlasFormat::R8), sprites(AtlasFormat::RGBA8);
    SoftwareBackend backend;
    require(backend.resize(16777217, 1, FramebufferFormat::RGBA8), "resize above 2^24 width");

    DrawList empty;
    backend.renderIncremental(empty, masks, sprites, {10, 20, 30, 255});
    require(backend.damagedRects().size() == 1, "initial wide frame has one damaged rect");
    const auto r0 = backend.damagedRects()[0];
    require(double(r0.x) <= 0.0 && double(r0.x) + double(r0.width) >= 16777217.0,
            "initial wide frame damage covers full width above 2^24");

    backend.renderIncremental(empty, masks, sprites, {40, 50, 60, 255});
    require(backend.damagedRects().size() == 1, "clearColor change on wide frame has one damaged rect");
    const auto r = backend.damagedRects()[0];
    require(double(r.x) <= 0.0 && double(r.x) + double(r.width) >= 16777217.0,
            "clearColor damage covers full width above 2^24");
    require(double(r.y) <= 0.0 && double(r.y) + double(r.height) >= 1.0,
            "clearColor damage covers full height");
}

std::uint8_t scalarOverChannel(std::uint8_t src, std::uint8_t dst, std::uint8_t srcA) {
    if (srcA == 0) return dst;
    if (srcA == 255) return src;
    const unsigned scaled = (unsigned(dst) * (255u - srcA) + 127u) / 255u;
    return static_cast<std::uint8_t>(std::min(255u, unsigned(src) + scaled));
}

Rgba8 scalarOverPixel(Rgba8 src, Rgba8 dst) {
    return {scalarOverChannel(src.r, dst.r, src.a),
            scalarOverChannel(src.g, dst.g, src.a),
            scalarOverChannel(src.b, dst.b, src.a),
            scalarOverChannel(src.a, dst.a, src.a)};
}

DrawPrim makeRawOverlayPrim(float w, float h, Rgba8 premul) {
    DrawPrim p{};
    p.kind = std::uint8_t(PrimKind::RoundedRect);
    p.x0 = -4.0f;
    p.y0 = -4.0f;
    p.x1 = w + 4.0f;
    p.y1 = h + 4.0f;
    p.fill_rgba = premul.pack();
    return p;
}

void verifyExhaustiveSimdFormat(FramebufferFormat fmt) {
    constexpr unsigned w = 263, h = 1;
    SkylineAtlas masks(AtlasFormat::R8), sprites(AtlasFormat::RGBA8);
    const auto region = sprites.allocate(w, h);
    require(region.has_value(), "allocate exhaustive blend sprite");
    std::vector<std::uint8_t> dstBytes;
    dstBytes.reserve(std::size_t(w) * 4);
    for (unsigned x = 0; x < w; ++x) {
        dstBytes.push_back(static_cast<std::uint8_t>(x & 255u));
        dstBytes.push_back(static_cast<std::uint8_t>((255u - (x & 255u)) & 255u));
        dstBytes.push_back(static_cast<std::uint8_t>((x * 7u) & 255u));
        dstBytes.push_back(255u);
    }
    require(sprites.write(*region, dstBytes), "write exhaustive blend sprite");

    SoftwareBackend sw;
    require(sw.resize(w, h, fmt), "resize exhaustive blend framebuffer");
    DrawList list;
    for (unsigned a = 0; a <= 255; ++a) {
        list.clear();
        Painter(list).drawSprite({0, 0, float(w), float(h)}, *region, {255, 255, 255, 255}, 0);
        const Rgba8 src{static_cast<std::uint8_t>(a), static_cast<std::uint8_t>(a / 2),
                        255u, static_cast<std::uint8_t>(a)};
        list.append(makeRawOverlayPrim(float(w), float(h), src));
        sw.render(list, masks, sprites, {});
        for (unsigned x = 0; x < w; ++x) {
            const Rgba8 dst{dstBytes[x * 4], dstBytes[x * 4 + 1], dstBytes[x * 4 + 2],
                            dstBytes[x * 4 + 3]};
            Rgba8 expected = scalarOverPixel(src, dst);
            if (fmt == FramebufferFormat::BGRA8) std::swap(expected.r, expected.b);
            require(pixel(sw, x, 0) == expected, "SIMD span blend mismatch vs scalar");
        }
    }
}

void testExhaustiveSimdBlendIdentity() {
    verifyExhaustiveSimdFormat(FramebufferFormat::RGBA8);
    verifyExhaustiveSimdFormat(FramebufferFormat::BGRA8);
}

struct ComplexSceneAssets {
    SkylineAtlas masks{AtlasFormat::R8};
    SkylineAtlas sprites{AtlasFormat::RGBA8};
    AtlasRegion glyph{};
    AtlasRegion sprite{};

    ComplexSceneAssets() {
        glyph = masks.allocate(16, 16).value();
        sprite = sprites.allocate(16, 16).value();
        std::vector<std::uint8_t> maskBytes(256);
        std::vector<std::uint8_t> spriteBytes(1024);
        for (unsigned y = 0; y < 16; ++y) {
            for (unsigned x = 0; x < 16; ++x) {
                const unsigned idx = y * 16 + x;
                maskBytes[idx] = (x + y) % 3 == 0 ? 0 : static_cast<std::uint8_t>((x * 13 + y * 9) % 256);
                spriteBytes[idx * 4 + 0] = static_cast<std::uint8_t>(x * 14);
                spriteBytes[idx * 4 + 1] = static_cast<std::uint8_t>(y * 14);
                spriteBytes[idx * 4 + 2] = static_cast<std::uint8_t>(220 - x * 6);
                spriteBytes[idx * 4 + 3] = 210;
            }
        }
        require(masks.write(glyph, maskBytes), "write complex glyph");
        require(sprites.write(sprite, spriteBytes), "write complex sprite");
    }
};

void populateComplexPrimitives(Painter& painter, const ComplexSceneAssets& assets, int variant) {
    painter.fillRoundedRect({0, 0, 320, 256}, {}, {24, 30, 42, 255});
    painter.fillRoundedRect({-8, -8, 180, 160}, CornerRadii::uniform(6.5f), {46, 72, 110, 255});
    painter.drawRoundedRect({60, 40, 220, 180}, {12.25f, 8.5f, 14.75f, 6.25f},
                            {70, 96, 130, 255}, 3.5f, {240, 190, 60, 255});
    painter.strokeRoundedRect({12, 12, 296, 232}, CornerRadii::uniform(10.5f), 2.0f,
                              {200, 220, 255, 220});
    painter.strokeRoundedRect({70, 50, 180, 140}, {4.5f, 9.25f, 6.75f, 11.5f}, 1.5f,
                              {255, 120, 80, 255});
    painter.fillRoundedRect({20, 24, 240, 96}, CornerRadii::uniform(5.25f), {220, 60, 90, 128});
    painter.drawRoundedRect({40, 90, 240, 120}, CornerRadii::uniform(7.5f),
                            {40, 180, 140, 160}, 2.5f, {255, 255, 200, 230});
    painter.fillVerticalGradient({16, 140, 140, 96}, {5.5f, 8.25f, 6.5f, 4.75f},
                                 {30, 120, 210, 255}, {180, 60, 160, 255});
    painter.fillVerticalGradient({164, 140, 140, 96}, CornerRadii::uniform(9.25f),
                                 {250, 200, 40, 190}, {60, 220, 180, 90});
    painter.drawShadow({110, 80, 100, 72}, CornerRadii::uniform(8.5f), {3, 4}, 4.5f, {0, 0, 0, 150});
    painter.drawCapsule({18, 220}, {300, 36}, 4.25f, {255, 245, 180, 210});
    painter.drawGlyph({32, 32, 16, 16}, assets.glyph, {245, 245, 250, 255}, StemDarkening);
    painter.drawGlyph({56, 32, 16, 16}, assets.glyph, {255, 210, 120, 180}, 0);
    painter.drawGlyph({84, 32, 24, 24}, assets.glyph, {140, 230, 255, 255}, Bilinear | StemDarkening);
    painter.drawSprite({120, 28, 16, 16}, assets.sprite, {255, 255, 255, 255}, 0);
    painter.drawSprite({148, 28, 28, 24}, assets.sprite, {240, 220, 255, 220}, Bilinear);
    painter.pushClip({20, 16, 280, 224});
    painter.fillRoundedRect({float(180 + variant * 12), 18, 96, 80}, CornerRadii::uniform(4),
                            {220, 120, 40, 255});
    painter.popClip();
    painter.pushClip({200, 150, 100, 90}, CornerRadii::uniform(18));
    painter.fillRoundedRect({190, 140, 120, 110}, {}, {90, 210, 110, 200});
    painter.popClip();
}

void verifyComplexFormatParity(const ComplexSceneAssets& assets, FramebufferFormat fmt) {
    constexpr unsigned w = 320, h = 256;
    const Rgba8 clear{11, 17, 29, 255};
    DrawList fastList, slowList, altList;
    {
        Painter fp(fastList);
        populateComplexPrimitives(fp, assets, 0);
    }
    {
        Painter sp(slowList);
        sp.pushClip({-1000, -1000, 3000, 3000}, CornerRadii::uniform(1));
        populateComplexPrimitives(sp, assets, 0);
        sp.popClip();
    }
    {
        Painter ap(altList);
        populateComplexPrimitives(ap, assets, 1);
    }

    SoftwareBackend refSw, fastSw, incSw;
    require(refSw.resize(w, h, fmt) && fastSw.resize(w, h, fmt) && incSw.resize(w, h, fmt),
            "resize complex parity backends");
    refSw.render(slowList, assets.masks, assets.sprites, clear);
    fastSw.render(fastList, assets.masks, assets.sprites, clear);
    require(fastSw.frameDigest() == refSw.frameDigest(), "optimized digest matches scalar reference");
    require(std::ranges::equal(fastSw.pixels(), refSw.pixels()),
            "optimized pixels match scalar reference");

    for (std::size_t workers : {std::size_t(1), std::size_t(2), std::size_t(4)}) {
        nuski::ThreadPool pool(workers);
        SoftwareBackend mtSw;
        require(mtSw.resize(w, h, fmt), "resize MT backend");
        mtSw.setThreadPool(&pool);
        mtSw.render(fastList, assets.masks, assets.sprites, clear);
        require(mtSw.frameDigest() == refSw.frameDigest(), "MT render digest matches reference");
        require(std::ranges::equal(mtSw.pixels(), refSw.pixels()), "MT render pixels match reference");
        mtSw.renderIncremental(fastList, assets.masks, assets.sprites, clear);
        mtSw.renderIncremental(altList, assets.masks, assets.sprites, clear);
        requireMatchesFreshRender(mtSw, altList, assets.masks, assets.sprites, clear,
                                  "MT incremental matches fresh render");
    }

    incSw.renderIncremental(fastList, assets.masks, assets.sprites, clear);
    require(incSw.frameDigest() == refSw.frameDigest(), "1T incremental frame 0 matches reference");
    incSw.renderIncremental(altList, assets.masks, assets.sprites, clear);
    requireMatchesFreshRender(incSw, altList, assets.masks, assets.sprites, clear,
                              "1T incremental frame 1 matches fresh render");
}

void testThreadPoolQueueOverflowFallback(const ComplexSceneAssets& assets) {
    constexpr unsigned w = 512, h = 512;
    const Rgba8 clear{15, 22, 33, 255};
    DrawList list;
    {
        Painter p(list);
        populateComplexPrimitives(p, assets, 0);
        p.fillRoundedRect({0, 260, 512, 240}, CornerRadii::uniform(12), {40, 90, 140, 255});
    }
    SoftwareBackend serialSw, tinyPoolSw;
    require(serialSw.resize(w, h, FramebufferFormat::BGRA8), "resize serial overflow backend");
    require(tinyPoolSw.resize(w, h, FramebufferFormat::BGRA8), "resize tiny pool backend");
    serialSw.render(list, assets.masks, assets.sprites, clear);

    nuski::ThreadPool tinyPool(1, 1);
    tinyPoolSw.setThreadPool(&tinyPool);
    tinyPoolSw.render(list, assets.masks, assets.sprites, clear);
    require(tinyPoolSw.frameDigest() == serialSw.frameDigest(),
            "queue-full fallback digest matches serial");
    require(std::ranges::equal(tinyPoolSw.pixels(), serialSw.pixels()),
            "queue-full fallback pixels match serial");
}

void testDrawRangeParity(const ComplexSceneAssets& assets) {
    constexpr unsigned w = 320, h = 256;
    const Rgba8 clear{14, 19, 28, 255};
    DrawList list, empty;
    {
        Painter p(list);
        populateComplexPrimitives(p, assets, 0);
    }
    SoftwareBackend fullSw, rangeSw;
    require(fullSw.resize(w, h, FramebufferFormat::RGBA8), "resize full drawRange backend");
    require(rangeSw.resize(w, h, FramebufferFormat::RGBA8), "resize split drawRange backend");
    fullSw.render(list, assets.masks, assets.sprites, clear);

    rangeSw.renderIncremental(empty, assets.masks, assets.sprites, clear);
    rangeSw.renderIncremental(empty, assets.masks, assets.sprites, clear);
    require(rangeSw.damagedRects().empty(), "clean frame has empty damagedRects before drawRange");
    const std::size_t mid = list.prims().size() / 2;
    rangeSw.drawRange(list, 0, mid, assets.masks, assets.sprites);
    rangeSw.drawRange(list, mid, list.prims().size() + 10, assets.masks, assets.sprites);
    require(rangeSw.damagedRects().empty(), "drawRange does not mutate damagedRects");
    require(rangeSw.frameDigest() == fullSw.frameDigest(), "drawRange split digest matches full render");
    require(std::ranges::equal(rangeSw.pixels(), fullSw.pixels()),
            "drawRange split pixels match full render");

    SoftwareBackend clearSw;
    require(clearSw.resize(w, h, FramebufferFormat::RGBA8), "resize clear drawRange backend");
    clearSw.render(empty, assets.masks, assets.sprites, clear);

    rangeSw.renderIncremental(empty, assets.masks, assets.sprites, clear);
    rangeSw.renderIncremental(empty, assets.masks, assets.sprites, clear);
    require(rangeSw.damagedRects().empty(), "clean frame has empty damagedRects before overlay drawRange");

    DrawList overlay;
    Painter(overlay).fillRoundedRect({24, 24, 96, 64}, {}, {240, 80, 40, 255});
    rangeSw.drawRange(overlay, 0, 0, assets.masks, assets.sprites);
    rangeSw.renderIncremental(empty, assets.masks, assets.sprites, clear);
    require(rangeSw.damagedRects().empty(), "empty drawRange preserves incremental cache");
    rangeSw.drawRange(overlay, overlay.prims().size(), overlay.prims().size() + 4,
                      assets.masks, assets.sprites);
    rangeSw.renderIncremental(empty, assets.masks, assets.sprites, clear);
    require(rangeSw.damagedRects().empty(), "out-of-range drawRange preserves incremental cache");

    rangeSw.drawRange(overlay, 0, overlay.prims().size(), assets.masks, assets.sprites);
    require(rangeSw.damagedRects().empty(), "drawRange overlay does not mutate damagedRects");
    require(rangeSw.frameDigest() != clearSw.frameDigest(), "drawRange overlay visibly mutates framebuffer");

    rangeSw.renderIncremental(empty, assets.masks, assets.sprites, clear);
    require(rangeSw.damagedRects().size() == 1, "post-drawRange renderIncremental emits full-frame damage");
    require(rangeSw.damagedRects()[0].x == 0.0f, "post-drawRange full-frame damage x");
    require(rangeSw.damagedRects()[0].y == 0.0f, "post-drawRange full-frame damage y");
    require(rangeSw.damagedRects()[0].width == float(w), "post-drawRange full-frame damage width");
    require(rangeSw.damagedRects()[0].height == float(h), "post-drawRange full-frame damage height");
    require(rangeSw.frameDigest() == clearSw.frameDigest(),
            "post-drawRange renderIncremental clears overlay digest");
    require(std::ranges::equal(rangeSw.pixels(), clearSw.pixels()),
            "post-drawRange renderIncremental clears overlay pixels");
}

void testReentrantSingleWorkerThreadPool(const ComplexSceneAssets& assets) {
    constexpr unsigned w = 512, h = 512;
    const Rgba8 clear{15, 22, 33, 255};
    DrawList list;
    {
        Painter p(list);
        populateComplexPrimitives(p, assets, 0);
        p.fillRoundedRect({0, 260, 512, 240}, CornerRadii::uniform(12), {40, 90, 140, 255});
    }
    SoftwareBackend serialSw;
    require(serialSw.resize(w, h, FramebufferFormat::BGRA8), "resize serial reentrant backend");
    serialSw.render(list, assets.masks, assets.sprites, clear);

    struct RenderSnapshot {
        std::uint64_t digest{};
        std::vector<std::uint8_t> pixels;
    };
    nuski::ThreadPool singleWorker(1);
    auto fut = singleWorker.submit([&]() -> RenderSnapshot {
        SoftwareBackend reentrantSw;
        require(reentrantSw.resize(w, h, FramebufferFormat::BGRA8), "resize reentrant backend");
        reentrantSw.setThreadPool(&singleWorker);
        reentrantSw.render(list, assets.masks, assets.sprites, clear);
        return {reentrantSw.frameDigest(),
                std::vector<std::uint8_t>(reentrantSw.pixels().begin(), reentrantSw.pixels().end())};
    });
    require(fut.wait_for(std::chrono::seconds(2)) == std::future_status::ready,
            "reentrant 1-worker ThreadPool render must not deadlock");
    const RenderSnapshot snapshot = fut.get();
    require(snapshot.digest == serialSw.frameDigest(), "reentrant render digest matches serial");
    require(std::ranges::equal(snapshot.pixels, serialSw.pixels()),
            "reentrant render pixels match serial");
}

void testParallelIncrementalDirtyTiles(const ComplexSceneAssets& assets) {
    constexpr unsigned w = 512, h = 512;
    const Rgba8 clear{12, 18, 28, 255};
    DrawList frame0, frame1;
    {
        Painter p(frame0);
        p.fillRoundedRect({0, 0, 512, 512}, {}, {20, 28, 40, 255});
        populateComplexPrimitives(p, assets, 0);
    }
    {
        Painter p(frame1);
        p.fillRoundedRect({0, 0, 512, 512}, {}, {20, 28, 40, 255});
        populateComplexPrimitives(p, assets, 0);
        // Dirty exactly 18 tiles (3x6 = 18): >= 16 parallel threshold and <= 25 full-redraw cutoff.
        for (unsigned ty = 0; ty < 6; ++ty) {
            for (unsigned tx = 0; tx < 3; ++tx) {
                const Rgba8 fill = ((tx + ty) % 2 == 0)
                                       ? Rgba8{210, 90, 50, 255}
                                       : Rgba8{50, 180, 220, 180};
                p.fillRoundedRect({float(tx * 64 + 8), float(ty * 64 + 8), 48.0f, 48.0f},
                                  CornerRadii::uniform(6.0f), fill);
            }
        }
    }

    nuski::ThreadPool pool(4);
    SoftwareBackend sw;
    require(sw.resize(w, h, FramebufferFormat::BGRA8), "resize parallel incremental backend");
    sw.setThreadPool(&pool);
    sw.renderIncremental(frame0, assets.masks, assets.sprites, clear);
    sw.renderIncremental(frame1, assets.masks, assets.sprites, clear);

    require(sw.damagedRects().size() == 1, "18-tile incremental coalesces to localized damage rect");
    const RectF dmg = sw.damagedRects()[0];
    require(dmg.x == 0.0f, "18-tile incremental damage x");
    require(dmg.y == 0.0f, "18-tile incremental damage y");
    require(dmg.width == 192.0f, "18-tile incremental damage width is localized");
    require(dmg.height == 384.0f, "18-tile incremental damage height is localized");
    requireMatchesFreshRender(sw, frame1, assets.masks, assets.sprites, clear,
                              "parallel incremental 18-tile render matches fresh render");
}

void testDifferentialParityAndThreadPool() {
    ComplexSceneAssets assets;
    verifyComplexFormatParity(assets, FramebufferFormat::RGBA8);
    verifyComplexFormatParity(assets, FramebufferFormat::BGRA8);
    testThreadPoolQueueOverflowFallback(assets);
    testReentrantSingleWorkerThreadPool(assets);
    testParallelIncrementalDirtyTiles(assets);
    testDrawRangeParity(assets);
}

void testResizeUnchangedPreservesCache() {
    SkylineAtlas masks(AtlasFormat::R8), sprites(AtlasFormat::RGBA8);
    SoftwareBackend sw;
    require(sw.resize(256, 192, FramebufferFormat::BGRA8), "initial resize");
    const Rgba8 clear{10, 20, 30, 255};

    DrawList frame1, frame2;
    Painter(frame1).fillRoundedRect({8, 8, 40, 40}, {}, {200, 80, 60, 255});
    Painter(frame2).fillRoundedRect({8, 8, 40, 40}, {}, {200, 80, 60, 255});
    Painter(frame2).fillRoundedRect({136, 72, 32, 32}, {}, {60, 200, 120, 255});

    sw.renderIncremental(frame1, masks, sprites, clear);
    require(sw.resize(256, 192, FramebufferFormat::BGRA8), "unchanged resize returns true");
    sw.renderIncremental(frame1, masks, sprites, clear);
    require(sw.damagedRects().empty(), "unchanged resize preserves incremental damage cache");

    require(sw.resize(256, 192, FramebufferFormat::BGRA8), "second unchanged resize returns true");
    sw.renderIncremental(frame2, masks, sprites, clear);
    require(sw.damagedRects().size() == 1, "unchanged resize preserves partial tile damage");
    require(sw.damagedRects()[0].width == 64.0f && sw.damagedRects()[0].height == 64.0f,
            "partial damage stays localized to single tile after unchanged resize");
    requireMatchesFreshRender(sw, frame2, masks, sprites, clear,
                              "partial render after unchanged resize matches fresh");

    require(sw.resize(256, 192, FramebufferFormat::RGBA8), "format change invalidates cache");
    sw.renderIncremental(frame2, masks, sprites, clear);
    require(sw.damagedRects().size() == 1 && sw.damagedRects()[0].width == 256.0f &&
                sw.damagedRects()[0].height == 192.0f,
            "format change triggers full frame damage");
    requireMatchesFreshRender(sw, frame2, masks, sprites, clear,
                              "render after format change matches fresh");
}

} // namespace

int main() {
    testClips();
    testAtlasPacking();
    testAtlasHistory();
    testAtlasFences();
    testPngRoundTrip();
    testDynamicPng();
    testPngColorTypes();
    testPngQrPattern();
    for (PngByte depth : std::array<PngByte, 4>{1, 2, 4, 8}) {
        checkPngSamples(depth, false);
        checkPngSamples(depth, true);
    }
    testPngWideSamples();
    testPngAlphaSamples();
    testPngRejections();
    testSvgShapes();
    testSvgInlineStyles();
    testSvgPath();
    testPathCoverage();
    testSdf();
    testRoundedStroke();
    testSoftwareBackend();
    testClipInterningAndAncestry();
    testPainterRoundedAndGradient();
    testPartialAtlasWrite();
    testAtlasReadPinAndSerial();
    testAtlasLruEviction();
    testRectClipFastPathParity();
    testIncrementalCoreMutations();
    testIncrementalCollapseAndFallback();
    testTransparentInsetBorder();
    testExtremeCoordInteriorParity();
    testAtlasMoveSemantics();
    testAtlasCopySemantics();
    testIncrementalAtlasIdentitySwap();
    testIncrementalMaskAtlasSwap();
    testIncrementalClipChainMutation();
    testAtlasUniquePageEpochsAcrossAssign();
    testDamagedRectsOutwardRoundingAbove24Bit();
    testExhaustiveSimdBlendIdentity();
    testDifferentialParityAndThreadPool();
    testResizeUnchangedPreservesCache();
}
