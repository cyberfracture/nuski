// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/gfx/atlas.h>
#include <nuski/gfx/painter.h>
#include <nuski/gfx/software_backend.h>
#include <nuski/ui/app_chrome.h>
#include <nuski/ui/ui_context.h>

#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <optional>
#include <source_location>
#include <string>
#include <vector>

#ifndef NUSKI_TEST_FONT
#define NUSKI_TEST_FONT "tests/fixtures/test_sans.ttf"
#endif

using namespace nuski;
using namespace nuski::ui;

namespace {

void check(bool ok, std::source_location at = std::source_location::current()) {
    if (ok) return;
    std::cerr << at.file_name() << ':' << at.line() << '\n';
    std::abort();
}

std::vector<std::uint8_t> solidRgba(unsigned w, unsigned h, gfx::Rgba8 c) {
    std::vector<std::uint8_t> buf(std::size_t(w) * h * 4u);
    for (std::size_t i = 0; i < buf.size(); i += 4u) {
        buf[i] = c.r;
        buf[i + 1] = c.g;
        buf[i + 2] = c.b;
        buf[i + 3] = c.a;
    }
    return buf;
}

gfx::Rgba8 atlasTexel(const gfx::SkylineAtlas& atlas, gfx::AtlasRegion r, unsigned dx, unsigned dy) {
    const unsigned stride = atlas.pageSize(r.page);
    const auto pixels = atlas.pagePixels(r.page);
    const std::size_t off = (std::size_t(r.rect.y + dy) * stride + std::size_t(r.rect.x + dx)) * 4u;
    return {pixels[off], pixels[off + 1], pixels[off + 2], pixels[off + 3]};
}

gfx::Rgba8 fbPixel(const gfx::SoftwareBackend& fb, unsigned x, unsigned y) {
    const auto pixels = fb.pixels();
    const std::size_t off = (std::size_t(y) * fb.width() + x) * 4u;
    return {pixels[off], pixels[off + 1], pixels[off + 2], pixels[off + 3]};
}

void testMaxPagesClamping() {
    gfx::SkylineAtlas atlas(gfx::AtlasFormat::RGBA8);
    check(atlas.maxPages() == 4u);

    atlas.setMaxPages(1u);
    check(atlas.maxPages() == 4u);
    for (unsigned i = 0; i < 6u; ++i) {
        auto r = atlas.allocateStreaming(1800u, 1800u);
        check(r.has_value());
    }
    check(atlas.pageCount() == 4u);

    atlas.setMaxPages(6u);
    check(atlas.maxPages() == 6u);
    for (unsigned i = 0; i < 3u; ++i) check(atlas.allocateStreaming(1800u, 1800u).has_value());
    check(atlas.pageCount() == 6u);

    atlas.setMaxPages(99u);
    check(atlas.maxPages() == 8u);
    check(atlas.maxPages() * gfx::SkylineAtlas::maxSize <= 16384u);
    for (unsigned i = 0; i < 4u; ++i) check(atlas.allocateStreaming(1800u, 1800u).has_value());
    check(atlas.pageCount() == 8u);

    SpriteAtlasCache sprites;
    sprites.setMaxPages(2u);
    check(sprites.atlas.maxPages() == 4u);
    sprites.setMaxPages(7u);
    check(sprites.atlas.maxPages() == 7u);
    sprites.setMaxPages(32u);
    check(sprites.atlas.maxPages() == 8u);
}

void testPartitioningAndReset() {
    gfx::SkylineAtlas atlas(gfx::AtlasFormat::RGBA8, 4u);
    const auto staticReg = atlas.allocate(32u, 32u);
    check(staticReg.has_value());
    check(!atlas.pageStreaming(staticReg->page));
    check(!atlas.resetStreamingPageIfUnpinned(staticReg->page));

    const auto staticBytes = solidRgba(32u, 32u, {12, 34, 56, 255});
    check(atlas.write(*staticReg, staticBytes));

    const auto streamA = atlas.allocateStreaming(128u, 128u);
    check(streamA.has_value());
    check(streamA->page != staticReg->page);
    check(atlas.pageStreaming(streamA->page));

    const auto streamB = atlas.allocateStreaming(128u, 128u, streamA->page);
    check(streamB.has_value());
    check(streamB->page != streamA->page);
    check(streamB->page != staticReg->page);
    check(atlas.pageStreaming(streamB->page));

    check(atlas.pinPageForRead(streamA->page, 501u));
    check(atlas.pageReadPinned(streamA->page));
    check(!atlas.resetStreamingPageIfUnpinned(streamA->page));

    atlas.releaseFrameFence(501u);
    check(!atlas.pageReadPinned(streamA->page));
    atlas.clearDirty(streamA->page);
    const auto oldEpoch = streamA->epoch;
    check(atlas.resetStreamingPageIfUnpinned(streamA->page));
    check(atlas.pageEpoch(streamA->page) > oldEpoch);
    check(!atlas.valid(*streamA));
    check(atlas.dirtyRect(streamA->page) == gfx::AtlasRect{0, 0, 2048, 2048});
    check(atlas.valid(*staticReg));
    check(atlasTexel(atlas, *staticReg, 0u, 0u) == gfx::Rgba8{12, 34, 56, 255});
}

void verifyOneStreamingFrame(SpriteAtlasCache& sprites, unsigned frame,
                             std::optional<gfx::AtlasRegion>& prevRegion,
                             std::uint64_t& prevFence) {
    const gfx::Rgba8 frameColor{std::uint8_t((frame * 37u) & 255u),
                                std::uint8_t((frame * 73u + 19u) & 255u),
                                std::uint8_t((frame * 11u + 90u) & 255u), 255};
    const auto pixels = solidRgba(200u, 150u, frameColor);
    const auto region = sprites.updateStreaming("holo/hero", 200u, 150u, pixels);
    check(region.has_value() && sprites.atlas.valid(*region));
    check(sprites.atlas.pageStreaming(region->page));
    check(region->rect.width == 200u && region->rect.height == 150u);
    check(atlasTexel(sprites.atlas, *region, 199u, 149u) == frameColor);
    if (prevRegion) {
        check(sprites.atlas.pageReadPinned(prevRegion->page));
        check(region->page != prevRegion->page);
    }
    const std::uint64_t nextFence = 1000u + frame;
    check(sprites.atlas.pinPageForRead(region->page, nextFence));
    if (prevFence) sprites.atlas.releaseFrameFence(prevFence);
    prevRegion = *region;
    prevFence = nextFence;
}

void test300FramesAlternatingReadFences() {
    SpriteAtlasCache sprites;
    sprites.setMaxPages(6u);
    const gfx::Image iconA{24u, 24u, solidRgba(24u, 24u, {200, 40, 80, 255})};
    const gfx::Image iconB{48u, 48u, solidRgba(48u, 48u, {40, 180, 220, 255})};
    const auto regA = sprites.get("chrome/icon_a", iconA);
    const auto regB = sprites.get("chrome/icon_b", iconB);
    check(regA.has_value() && regB.has_value());
    check(!sprites.atlas.pageStreaming(regA->page));

    std::optional<gfx::AtlasRegion> prevRegion;
    std::uint64_t prevFence = 0;
    for (unsigned frame = 0; frame < 300u; ++frame) {
        verifyOneStreamingFrame(sprites, frame, prevRegion, prevFence);
    }
    if (prevFence) sprites.atlas.releaseFrameFence(prevFence);

    check(sprites.atlas.valid(*regA) && sprites.atlas.valid(*regB));
    check(sprites.find("chrome/icon_a")->epoch == regA->epoch);
    check(sprites.find("chrome/icon_b")->epoch == regB->epoch);
    check(atlasTexel(sprites.atlas, *regA, 10u, 10u) == gfx::Rgba8{200, 40, 80, 255});
    check(atlasTexel(sprites.atlas, *regB, 20u, 20u) == gfx::Rgba8{40, 180, 220, 255});
    check(sprites.atlas.pageCount() <= 4u);
}

void testPinnedExhaustionFallback() {
    SpriteAtlasCache sprites;
    sprites.setMaxPages(4u);
    const auto staticIcon = sprites.get("static/logo", {16u, 16u, solidRgba(16u, 16u, {9, 8, 7, 255})});
    check(staticIcon.has_value());

    const auto initial = solidRgba(1900u, 1900u, {10, 200, 30, 255});
    const auto r0 = sprites.updateStreaming("big/vp0", 1900u, 1900u, initial);
    const auto r1 = sprites.updateStreaming("big/vp1", 1900u, 1900u, initial);
    const auto r2 = sprites.updateStreaming("big/vp2", 1900u, 1900u, initial);
    check(r0 && r1 && r2);
    check(sprites.atlas.pinPageForRead(r0->page, 91u));
    check(sprites.atlas.pinPageForRead(r1->page, 92u));
    check(sprites.atlas.pinPageForRead(r2->page, 93u));

    const auto nextPixels = solidRgba(1900u, 1900u, {250, 10, 10, 255});
    const auto fallback = sprites.updateStreaming("big/vp0", 1900u, 1900u, nextPixels);
    check(fallback.has_value());
    check(fallback->page == r0->page && fallback->epoch == r0->epoch);
    check(atlasTexel(sprites.atlas, *fallback, 0u, 0u) == gfx::Rgba8{10, 200, 30, 255});
    check(sprites.atlas.valid(*staticIcon));

    sprites.atlas.releaseFrameFence(92u);
    const auto recovered = sprites.updateStreaming("big/vp0", 1900u, 1900u, nextPixels);
    check(recovered.has_value());
    check(atlasTexel(sprites.atlas, *recovered, 0u, 0u) == gfx::Rgba8{250, 10, 10, 255});
    sprites.atlas.releaseFrameFence(91u);
    sprites.atlas.releaseFrameFence(93u);
}

void test60ContinuousResizeTicks() {
    SpriteAtlasCache sprites;
    sprites.setMaxPages(6u);
    const auto staticReg = sprites.get("static/pin", {32u, 32u, solidRgba(32u, 32u, {77, 88, 99, 255})});
    check(staticReg.has_value());

    std::uint64_t prevFence = 0;
    std::array<gfx::AtlasRect, 2> seenOrigins{};
    unsigned slotReallocs = 0;
    for (unsigned tick = 0; tick < 60u; ++tick) {
        const unsigned w = 240u + tick;
        const unsigned h = 176u + tick;
        const auto buf = solidRgba(w, h, {std::uint8_t(tick + 1u), 120, 200, 255});
        const auto region = sprites.updateStreaming("resize/vp", w, h, buf);
        check(region.has_value() && sprites.atlas.valid(*region));
        check(region->rect.width == w && region->rect.height == h);
        const unsigned parity = tick & 1u;
        const gfx::AtlasRect origin{region->rect.x, region->rect.y, 0, 0};
        if (origin != seenOrigins[parity]) {
            seenOrigins[parity] = origin;
            ++slotReallocs;
        }
        const std::uint64_t fence = 3000u + tick;
        check(sprites.atlas.pinPageForRead(region->page, fence));
        if (prevFence) sprites.atlas.releaseFrameFence(prevFence);
        prevFence = fence;
    }
    if (prevFence) sprites.atlas.releaseFrameFence(prevFence);

    // 240..299 crosses only the 256px width boundary and 192px height boundary:
    // 2 ping-pong slots * at most 3 bucket pairs <= 6 total slot allocations across 60 ticks.
    check(slotReallocs <= 6u);
    check(sprites.atlas.valid(*staticReg));
    check(sprites.find("static/pin")->epoch == staticReg->epoch);
}

void testReleaseStreaming() {
    SpriteAtlasCache sprites;
    const auto bufA = solidRgba(120u, 90u, {30, 60, 90, 255});
    const auto bufB = solidRgba(120u, 90u, {90, 60, 30, 255});
    const auto rA = sprites.updateStreaming("desk/a", 120u, 90u, bufA);
    const auto rB = sprites.updateStreaming("desk/b", 120u, 90u, bufB);
    check(rA.has_value() && rB.has_value());
    const unsigned pagesBefore = sprites.atlas.pageCount();

    sprites.releaseStreaming("desk/missing");
    sprites.releaseStreaming("desk/a");
    check(sprites.atlas.valid(*rB));

    sprites.releaseStreaming("desk/b");
    check(!sprites.atlas.valid(*rB));

    const auto rC = sprites.updateStreaming("desk/c", 120u, 90u, bufA);
    check(rC.has_value());
    check(rC->rect.x == 1u && rC->rect.y == 1u);
    check(sprites.atlas.pageCount() == pagesBefore);
}

void testPaintBevelStyles(gfx::FontFace face) {
    UiContext c(std::move(face));
    c.setCompactDesktop(true);
    c.setButtonStyle(ButtonStylePreset::Square);
    c.setInterfaceStyle(InterfaceStyle::Desktop);

    gfx::DrawList list;
    gfx::Painter p(list);
    paintBevel(p, c, {2.f, 2.f, 16.f, 12.f}, BevelStyle::Raised);
    paintBevel(p, c, {22.f, 2.f, 16.f, 12.f}, BevelStyle::Sunken);
    paintBevel(p, c, {42.f, 2.f, 16.f, 12.f}, BevelStyle::ThinRaised);
    paintBevel(p, c, {62.f, 2.f, 16.f, 12.f}, BevelStyle::ThinSunken);
    paintBevel(p, c, {82.f, 2.f, 16.f, 12.f}, BevelStyle::Etched);
    paintBevel(p, c, {102.f, 2.f, 16.f, 12.f}, BevelStyle::WindowFrame);

    gfx::SoftwareBackend fb;
    check(fb.resize(128u, 20u, gfx::FramebufferFormat::RGBA8));
    fb.render(list, c.glyphs.atlas, c.sprites.atlas, {0xD4, 0xD0, 0xC8, 255});

    constexpr gfx::Rgba8 hiBright{0xFF, 0xFF, 0xFF, 255};
    constexpr gfx::Rgba8 hiSoft{0xE4, 0xE1, 0xDA, 255};
    constexpr gfx::Rgba8 shMid{0x80, 0x80, 0x80, 255};
    constexpr gfx::Rgba8 shDark{0x40, 0x40, 0x40, 255};

    check(fbPixel(fb, 2u, 2u) == hiBright && fbPixel(fb, 3u, 3u) == hiSoft);
    check(fbPixel(fb, 17u, 13u) == shDark && fbPixel(fb, 16u, 12u) == shMid);
    check(fbPixel(fb, 22u, 2u) == shMid && fbPixel(fb, 23u, 3u) == shDark);
    check(fbPixel(fb, 37u, 13u) == hiBright && fbPixel(fb, 36u, 12u) == hiSoft);
    check(fbPixel(fb, 42u, 2u) == hiBright && fbPixel(fb, 57u, 13u) == shMid);
    check(fbPixel(fb, 62u, 2u) == shMid && fbPixel(fb, 77u, 13u) == hiBright);
    check(fbPixel(fb, 82u, 2u) == shMid && fbPixel(fb, 83u, 3u) == hiBright);
    check(fbPixel(fb, 102u, 2u) == hiSoft && fbPixel(fb, 103u, 3u) == hiBright);
}

void testStatusBarSegmentWell(gfx::FontFace face) {
    UiContext c(std::move(face));
    c.setCompactDesktop(true);
    c.setButtonStyle(ButtonStylePreset::Square);
    c.setInterfaceStyle(InterfaceStyle::Desktop);

    StatusBar bar;
    bar.setSegment("mode", "DEMO");
    bar.setSegment("fps", "60 FPS", true);

    gfx::DrawList baseList;
    c.RenderFrame(bar, baseList, 360.f, 24.f, 1.f);
    const std::size_t baseCount = baseList.prims().size();

    bar.setSegmentWell("mode", false);
    gfx::DrawList noopList;
    c.RenderFrame(bar, noopList, 360.f, 24.f, 1.f);
    check(noopList.prims().size() == baseCount);
    check(std::memcmp(baseList.prims().data(), noopList.prims().data(),
                      baseList.prims().size_bytes()) == 0);

    bar.setSegmentWell("mode", true);
    gfx::DrawList wellList;
    c.RenderFrame(bar, wellList, 360.f, 24.f, 1.f);
    check(wellList.prims().size() == baseCount + 4u);

    bar.setSegment("mode", "LIVE");
    gfx::DrawList updatedList;
    c.RenderFrame(bar, updatedList, 360.f, 24.f, 1.f);
    check(updatedList.prims().size() >= baseCount + 4u);

    bar.setSegmentWell("mode", false);
    bar.setSegment("mode", "DEMO");
    gfx::DrawList restoredList;
    c.RenderFrame(bar, restoredList, 360.f, 24.f, 1.f);
    check(restoredList.prims().size() == baseCount);
}

} // namespace

int main() {
    auto face = gfx::FontFace::loadFile(NUSKI_TEST_FONT);
    check(face.has_value());
    testMaxPagesClamping();
    testPartitioningAndReset();
    test300FramesAlternatingReadFences();
    testPinnedExhaustionFallback();
    test60ContinuousResizeTicks();
    testReleaseStreaming();
    testPaintBevelStyles(*face);
    testStatusBarSegmentWell(*face);
    return 0;
}
