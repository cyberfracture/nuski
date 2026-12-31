// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "nuski/gpu/gpu_presenter.h"
#include "nuski/gfx/painter.h"
#include "nuski/gfx/software_backend.h"
#include "nuski/ui/overlays.h"
#include "nuski/window/window.h"
#include "../src/gpu/frame_ring.h"
#include "../src/gpu/submission.h"

#ifdef NUSKI_D3D12_PARITY_TEST
#include "../src/gpu/d3d12_rects.h"
#endif

#ifdef NUSKI_VULKAN_PARITY_TEST
#include "nuski/core/fs.h"
#include <fstream>
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ranges>
#include <stdexcept>
#include <string_view>

namespace {
using namespace nuski;
using namespace nuski::gfx;
constexpr unsigned width = 256, height = 192;
constexpr Rgba8 clear{17, 34, 51, 255};

void require(bool condition, const char* message) {
    if (condition) return;
    std::fprintf(stderr, "%s\n", message);
    std::exit(1);
}

void writeMask(SkylineAtlas& atlas, AtlasRegion region, unsigned seed) {
    std::vector<std::uint8_t> data;
    const auto r = region.rect;
    data.reserve(std::size_t(r.width) * r.height);
    for (unsigned y = 0; y < r.height; ++y) {
        for (unsigned x = 0; x < r.width; ++x) {
            const bool cell = ((x / 4 + y / 4 + seed) & 1u) != 0;
            data.push_back(cell ? 240 : 28);
        }
    }
    require(atlas.write(region, data), "mask write failed");
}

void writeCheckerSprite(SkylineAtlas& atlas, AtlasRegion region, unsigned seed) {
    std::vector<std::uint8_t> data;
    const auto r = region.rect;
    data.reserve(std::size_t(r.width) * r.height * 4);
    for (unsigned y = 0; y < r.height; ++y) {
        for (unsigned x = 0; x < r.width; ++x) {
            const bool on = ((x / 4 + y / 4 + seed) & 1u) != 0;
            const std::uint8_t red = on ? std::uint8_t(40 + seed * 60) : 20;
            const std::uint8_t grn = on ? 220 : std::uint8_t(30 + seed * 50);
            const std::uint8_t blu = on ? std::uint8_t(210 - seed * 50) : 210;
            data.insert(data.end(), {red, grn, blu, 240});
        }
    }
    require(atlas.write(region, data), "sprite write failed");
}

void writeUniqueOpaqueSprite(SkylineAtlas& atlas, AtlasRegion region, unsigned seed) {
    std::vector<std::uint8_t> data;
    const auto r = region.rect;
    data.reserve(std::size_t(r.width) * r.height * 4);
    for (unsigned y = 0; y < r.height; ++y) {
        for (unsigned x = 0; x < r.width; ++x) {
            const auto red = std::uint8_t(24 + (seed % 3) * 72 + x * 4);
            const auto grn = std::uint8_t(20 + y * 12 + (seed / 3) * 17);
            const auto blu = std::uint8_t(224 - (seed % 3) * 64 - x * 2);
            data.insert(data.end(), {red, grn, blu, 255});
        }
    }
    require(atlas.write(region, data), "opaque sprite write failed");
}

struct Scene {
    DrawList list;
    SkylineAtlas masks{AtlasFormat::R8}, sprites{AtlasFormat::RGBA8};
    AtlasRegion glyph{}, sprite{};

    void textures(unsigned phase) {
        std::vector<std::uint8_t> coverage, colors;
        for (unsigned y = 0; y < 32; ++y) {
            for (unsigned x = 0; x < 32; ++x) {
                coverage.push_back(std::uint8_t((x * 7 + y * 3 + phase) % 256));
                colors.insert(colors.end(), {std::uint8_t(x * 6), std::uint8_t(y * 6),
                                             std::uint8_t(180 - phase), 224});
            }
        }
        require(masks.write(glyph, coverage), "mask upload or frame fence release failed");
        require(sprites.write(sprite, colors), "sprite upload or frame fence release failed");
    }

    Scene() {
        glyph = masks.allocate(32, 32).value();
        sprite = sprites.allocate(32, 32).value();
        textures(0);
        Painter painter(list);
        constexpr CornerRadii corners{20, 16, 12, 8};
        constexpr RectF box{24, 20, 208, 148};
        painter.drawShadow(box, corners, {1, 4}, 5, {0, 0, 0, 160});
        painter.fillVerticalGradient(box, corners, {32, 80, 120, 255}, {96, 144, 184, 255});
        painter.strokeRoundedRect(box, corners, 3, {244, 164, 24, 255});
        painter.pushClip({38, 36, 180, 112}, CornerRadii::uniform(26));
        painter.pushClip({42, 34, 168, 116}, {8, 38, 32, 8});
        painter.fillRoundedRect({34, 30, 190, 130}, {}, {32, 32, 32, 255});
        painter.drawGlyph({64, 56, 32, 32}, glyph, {220, 196, 140, 255}, Bilinear | StemDarkening);
        painter.drawSprite({136, 56, 32, 32}, sprite);
        painter.drawCapsule({36, 136}, {224, 110}, 7.5f, {92, 200, 160, 255});
        painter.popClip();
        painter.popClip();
    }
};

struct AtlasScene {
    DrawList list;
    SkylineAtlas masks{AtlasFormat::R8};
    SkylineAtlas sprites{AtlasFormat::RGBA8};
};

DrawList buildDeepClipList() {
    DrawList list;
    Painter painter(list);
    for (unsigned i = 0; i < 17; ++i) {
        const float inset = float(i);
        painter.pushClip({12 + inset, 12 + inset, 232 - 2 * inset, 168 - 2 * inset},
                         CornerRadii::uniform(6));
    }
    painter.fillRoundedRect({36, 36, 184, 120}, CornerRadii::uniform(12), {220, 88, 64, 255});
    for (unsigned i = 0; i < 17; ++i) painter.popClip();
    return list;
}

AtlasScene buildMixedFilterScene() {
    AtlasScene s;
    const auto g0 = s.masks.allocate(16, 16).value();
    const auto g1 = s.masks.allocate(16, 16).value();
    const auto sp0 = s.sprites.allocate(16, 16).value();
    const auto sp1 = s.sprites.allocate(16, 16).value();
    writeMask(s.masks, g0, 0);
    writeMask(s.masks, g1, 1);
    writeCheckerSprite(s.sprites, sp0, 0);
    writeCheckerSprite(s.sprites, sp1, 1);
    Painter painter(s.list);
    painter.drawSprite({16, 16, 48, 48}, sp0, {255, 255, 255, 255}, 0);
    painter.drawSprite({80, 16, 48, 48}, sp1, {255, 255, 255, 255}, Bilinear);
    painter.drawGlyph({144, 16, 48, 48}, g0, {240, 210, 120, 255}, 0);
    painter.drawGlyph({16, 84, 48, 48}, g1, {120, 220, 240, 255}, Bilinear | StemDarkening);
    return s;
}

AtlasRegion allocateOnPage(SkylineAtlas& atlas, unsigned expectedPage) {
    const auto region = atlas.allocate(16, 16).value();
    require(region.page == expectedPage, "unexpected atlas page index");
    if (expectedPage < 2) {
        require(atlas.allocate(1004, 16).has_value(), "shelf filler allocation failed");
        require(atlas.allocate(996, 996).has_value(), "page filler allocation failed");
        require(atlas.pinPageForRead(expectedPage, 9001), "pinPageForRead failed");
    }
    return region;
}

AtlasScene buildThreePageScene() {
    AtlasScene s;
    const auto p0 = allocateOnPage(s.sprites, 0);
    const auto p1 = allocateOnPage(s.sprites, 1);
    const auto p2 = allocateOnPage(s.sprites, 2);
    s.sprites.releaseFrameFence(9001);
    require(s.sprites.pageCount() == 3, "expected 3-page atlas");
    writeCheckerSprite(s.sprites, p0, 0);
    writeCheckerSprite(s.sprites, p1, 1);
    writeCheckerSprite(s.sprites, p2, 2);
    Painter painter(s.list);
    painter.drawSprite({16, 16, 48, 48}, p0, {255, 255, 255, 255}, 0);
    painter.drawSprite({80, 16, 48, 48}, p1, {255, 255, 255, 255}, 0);
    painter.drawSprite({144, 16, 48, 48}, p2, {255, 255, 255, 255}, 0);
    painter.drawSprite({16, 88, 48, 48}, p0, {255, 255, 255, 255}, Bilinear);
    painter.drawSprite({80, 88, 48, 48}, p1, {255, 255, 255, 255}, Bilinear);
    painter.drawSprite({144, 88, 48, 48}, p2, {255, 255, 255, 255}, Bilinear);
    return s;
}

AtlasScene buildThreePageExactNearestScene() {
    AtlasScene s;
    const auto p0 = allocateOnPage(s.sprites, 0);
    const auto p1 = allocateOnPage(s.sprites, 1);
    const auto p2 = allocateOnPage(s.sprites, 2);
    s.sprites.releaseFrameFence(9001);
    require(s.sprites.pageCount() == 3, "expected 3-page atlas");
    writeUniqueOpaqueSprite(s.sprites, p0, 0);
    writeUniqueOpaqueSprite(s.sprites, p1, 1);
    writeUniqueOpaqueSprite(s.sprites, p2, 2);
    Painter painter(s.list);
    painter.drawSprite({16, 16, 16, 16}, p0, {255, 255, 255, 255}, 0);
    painter.drawSprite({64, 16, 16, 16}, p1, {255, 255, 255, 255}, 0);
    painter.drawSprite({112, 16, 16, 16}, p2, {255, 255, 255, 255}, 0);
    return s;
}

AtlasScene buildCombinedRectAndGradientScene() {
    AtlasScene s;
    Painter painter(s.list);
    painter.drawRoundedRect({16, 16, 104, 72}, {16, 12, 16, 12},
                            {48, 120, 190, 255}, 4.0f, {244, 180, 48, 255});
    painter.drawRoundedRect({136, 16, 104, 72}, CornerRadii::uniform(20),
                            {180, 64, 96, 220}, 2.5f, {255, 240, 220, 255});
    painter.fillVerticalGradient({16, 104, 224, 72}, {12, 12, 20, 20},
                                 {32, 160, 140, 255}, {96, 48, 180, 255});
    return s;
}

window::NativeSurfaceHandle headless() {
    window::NativeSurfaceHandle h;
    h.widthPx = width;
    h.heightPx = height;
    return h;
}

void verifySoftwareReadback(window::Presenter& presenter, const DrawList& list,
                            SkylineAtlas& masks, SkylineAtlas& sprites, unsigned w, unsigned h) {
    SoftwareBackend reference;
    require(reference.resize(w, h, FramebufferFormat::RGBA8), "RGBA resize failed");
    reference.render(list, masks, sprites, clear);
    std::vector<std::uint8_t> pixels;
    unsigned rw{}, rh{};
    require(presenter.readbackRgba(pixels, rw, rh), "software readback failed");
    require(rw == w && rh == h, "software dimensions changed");
    require(std::ranges::equal(pixels, reference.pixels()), "software RGBA mismatch");
}

void hybrid(window::RendererPolicy policy, Scene& scene) {
    auto presenter = gpu::createPresenter(headless(), policy);
    require(!presenter->isGpu(), "eager GPU startup");
    if (policy == window::RendererPolicy::Software)
        require(!presenter->upgradeToGpu(), "software policy allowed GPU upgrade");
    auto result = presenter->present(scene.list, scene.masks, scene.sprites, clear);
    require(result.ok && !result.usedGpu, "software frame zero failed");
    SoftwareBackend reference;
    require(reference.resize(width, height), "reference resize failed");
    reference.render(scene.list, scene.masks, scene.sprites, clear);
    require(result.frameDigest == 0, "hybrid computed a digest during present");
    require(reference.frameDigest() == presenter->frameDigest(), "BGRA digest mismatch");
    require(reference.frameDigest() == presenter->frameDigest(), "cached BGRA digest mismatch");
    verifySoftwareReadback(*presenter, scene.list, scene.masks, scene.sprites, width, height);
    require(presenter->resize(19, 11, 1), "hybrid resize failed");
    require(presenter->present({}, scene.masks, scene.sprites, clear).ok, "clear failed");
    verifySoftwareReadback(*presenter, {}, scene.masks, scene.sprites, 19, 11);
    require(reference.resize(19, 11), "digest resize failed");
    reference.render({}, scene.masks, scene.sprites, clear);
    require(reference.frameDigest() == presenter->frameDigest(), "stale hybrid digest");
}

void testSubmissionTracking(Scene& scene) {
    auto presenter = gpu::createPresenter(headless(), window::RendererPolicy::Software);
    gpu::detail::markGpuFrameSubmitted();
    require(presenter->present(scene.list, scene.masks, scene.sprites, clear).ok, "software draw failed");
    require(!gpu::detail::gpuFrameSubmitted(), "software inherited stale GPU submission");
    require(presenter->resize(0, 0, 1), "pause failed");
    gpu::detail::markGpuFrameSubmitted();
    require(presenter->present({}, scene.masks, scene.sprites, clear).ok, "paused draw failed");
    require(!gpu::detail::gpuFrameSubmitted(), "paused frame inherited stale GPU submission");
}

void testReentrantDrain() {
    gpu::FrameRing<2> ring;
    int calls = 0;
    ring.retire(0, [&] {
        ++calls;
        ring.retire(0, [&] { ++calls; });
        throw std::runtime_error("retirement failed");
    });
    ring.retire(0, [&] { ++calls; });
    try {
        ring.drainSlot(0);
        require(false, "cleanup exception swallowed");
    } catch (const std::runtime_error&) {
        require(calls == 2, "original cleanup batch did not finish");
    }
    ring.drainSlot(0);
    ring.drainAll();
    require(calls == 3, "cleanup repeated or lost a re-entrant retirement");
}

void testFrameRing() {
    testReentrantDrain();
    gpu::FrameRing<2> ring;
    std::vector<int> released;
    require(ring.index() == 0 && ring.fence(0) == 0, "unexpected initial slot");
    {
        auto frame = ring.acquire();
        ring.retire(0, [&] { released.push_back(1); });
        ring.retire(0, [&] { released.push_back(2); });
        frame.commit(11);
        frame.commit(99);
        require(ring.fence(0) == 11, "double commit changed the submission fence");
    }
    require(ring.index() == 1 && ring.fence(1) == 0, "second slot not available");
    {
        auto frame = ring.acquire();
        ring.retire(1, [&] { released.push_back(3); });
        frame.commit(12);
    }
    require(ring.index() == 0 && ring.fence(0) == 11 && released.empty(), "early slot recycling");
    {
        auto abandoned = ring.acquire();
        require(released == std::vector<int>{1, 2}, "slot retirement order");
        ring.retire(0, [&] { released.push_back(4); });
        // Recording failed before submission.
    }
    require(ring.index() == 0 && ring.fence(0) == 0 && ring.fence(1) == 12, "failed frame advanced ring");
    {
        auto retry = ring.acquire();
        require(released.size() == 2, "retry released resources before the previous fence");
        ring.retire(0, [&] { released.push_back(5); });
        retry.commit(13);
    }
    require(ring.fence(0) == 13 && released.size() == 2, "slot retry failed");
    ring.drainSlot(1);
    require(released == std::vector<int>{1, 2, 3, 4}, "abandoned retirement lost or reordered");
    ring.drainAll();
    ring.drainAll();
    require(released == std::vector<int>{1, 2, 3, 4, 5}, "drain order or rollback failed");
    require(ring.fence(0) == 0 && ring.fence(1) == 0, "drain left pending fences");
}

void testFrameValidation(Scene& scene) {
    auto deep = buildDeepClipList();
    bool caughtUnsupported = false;
    try {
        gpu::detail::Frame frame(deep, scene.masks, scene.sprites);
    } catch (const gpu::detail::FrameUnsupportedError&) {
        caughtUnsupported = true;
    }
    require(caughtUnsupported, "clip depth 17 did not throw FrameUnsupportedError");

    auto mixed = buildMixedFilterScene();
    gpu::detail::Frame mixedFrame(mixed.list, mixed.masks, mixed.sprites);
    require(mixedFrame.prims.size() == mixed.list.prims().size(), "mixed frame prim count");

    auto paged = buildThreePageScene();
    gpu::detail::Frame pagedFrame(paged.list, paged.masks, paged.sprites);
    require(pagedFrame.prims[2].atlas_page == 2, "atlas_page corrupted");
    require(pagedFrame.prims[2].p1 == paged.list.prims()[2].p1, "page-local UV mutated");
}

bool coversRegion(AtlasRect upload, AtlasRect region) {
    return upload.x <= region.x && upload.y <= region.y &&
           upload.x + upload.width >= region.x + region.width &&
           upload.y + upload.height >= region.y + region.height;
}

void testTrackerOverflow() {
    SkylineAtlas atlas{AtlasFormat::R8};
    const auto slot = atlas.allocate(4, 4).value();
    gpu::detail::AtlasLayout layout(atlas);
    gpu::detail::AtlasUploadTracker tracker;
    tracker.markUploaded(layout);
    for (unsigned i = 0; i < 64; ++i) {
        writeMask(atlas, slot, i);
        atlas.clearDirty(0);
    }
    require(tracker.dirtyForPage(layout, 0, false) == AtlasRect{0, 0, 6, 6},
            "all 64 changes fit the upload history");
    writeMask(atlas, slot, 64);
    require(tracker.dirtyForPage(layout, 0, false) == AtlasRect{0, 0, 1024, 1024},
            "lagging presenter needs full page after history overflow");
}

void testTrackerCoherence() {
    SkylineAtlas masks{AtlasFormat::R8};
    SkylineAtlas sprites{AtlasFormat::RGBA8, 1};
    const auto regX = sprites.allocate(16, 16).value();
    const auto regY = sprites.allocate(16, 16).value();
    const auto regZ = sprites.allocate(16, 16).value();
    writeUniqueOpaqueSprite(sprites, regX, 0);
    writeUniqueOpaqueSprite(sprites, regY, 1);
    DrawList list;
    Painter painter(list);
    painter.drawSprite({16, 16, 16, 16}, regX, {255, 255, 255, 255}, 0);
    painter.drawSprite({64, 16, 16, 16}, regY, {255, 255, 255, 255}, 0);
    gpu::detail::AtlasUploadTracker trackerA, trackerB;
    {
        gpu::detail::Frame f(list, masks, sprites);
        require(trackerA.dirtyForPage(f.sprites, 0, true).width == SkylineAtlas::initialSize,
                "trackerA initial upload was not full page");
        f.uploaded();
        trackerA.markUploaded(f.sprites);
    }
    {
        gpu::detail::Frame f(list, masks, sprites);
        require(trackerB.dirtyForPage(f.sprites, 0, true).width == SkylineAtlas::initialSize,
                "trackerB initial upload was not full page");
        f.uploaded();
        trackerB.markUploaded(f.sprites);
    }
    writeUniqueOpaqueSprite(sprites, regX, 2);
    {
        gpu::detail::Frame f(list, masks, sprites);
        const auto incA = trackerA.dirtyForPage(f.sprites, 0, false);
        require(!incA.empty() && incA.width < SkylineAtlas::initialSize,
                "single-presenter upload was not incremental");
        f.uploaded();
        trackerA.markUploaded(f.sprites);
    }
    writeUniqueOpaqueSprite(sprites, regY, 4);
    {
        gpu::detail::Frame f(list, masks, sprites);
        const auto incB = trackerB.dirtyForPage(f.sprites, 0, false);
        require(incB.width < SkylineAtlas::initialSize && coversRegion(incB, regX.rect) &&
                coversRegion(incB, regY.rect), "peer upload must cover both edits incrementally");
        f.uploaded();
        trackerB.markUploaded(f.sprites);
    }
    writeUniqueOpaqueSprite(sprites, regZ, 5);
    {
        gpu::detail::Frame f(list, masks, sprites);
        const auto incB = trackerB.dirtyForPage(f.sprites, 0, false);
        require(!incB.empty() && incB.width < SkylineAtlas::initialSize,
                "subsequent single-presenter upload did not stay incremental");
        f.uploaded();
        trackerB.markUploaded(f.sprites);
    }
    {
        gpu::detail::Frame f(list, masks, sprites);
        require(trackerB.dirtyForPage(f.sprites, 0, false).empty(),
                "unchanged page requested redundant upload");
    }
}

void testPresentResultStatus() {
    using window::PresentResult;
    using window::PresentStatus;
    require(PresentResult{}.status == PresentStatus::Failed,
            "default PresentResult status must be Failed");
    require(PresentResult{false, false, 0}.status == PresentStatus::Failed,
            "failed PresentResult status must be Failed");
    require(PresentResult{true, false, 42}.status == PresentStatus::Ok,
            "ok PresentResult status must be Ok");
    require(PresentResult{false, false, 0, PresentStatus::FrameUnsupported}.status ==
                PresentStatus::FrameUnsupported,
            "explicit FrameUnsupported status must be preserved");
}

void testFramePinRelease() {
    SkylineAtlas masks{AtlasFormat::R8, 1};
    SkylineAtlas sprites{AtlasFormat::RGBA8, 1};
    const auto reg = sprites.allocate(16, 16).value();
    std::vector<std::uint8_t> data(16u * 16u * 4u, 255);
    require(sprites.write(reg, data), "initial sprite write failed");
    DrawList list;
    Painter(list).drawSprite({16, 16, 16, 16}, reg, {255, 255, 255, 255}, 0);
    {
        gpu::detail::Frame unused({}, masks, sprites);
        require(sprites.write(reg, data), "unused atlas page was unnecessarily pinned");
    }
    {
        gpu::detail::Frame used(list, masks, sprites);
        require(!sprites.write(reg, data), "used atlas page was not read-pinned during Frame");
    }
    require(sprites.write(reg, data), "read pin leaked after Frame destruction");
    const auto big = sprites.allocate(1500, 1500);
    require(big.has_value() && big->page == 0, "1500x1500 growth blocked after Frame destruction");
    require(sprites.pageSize(0) == SkylineAtlas::maxSize, "atlas did not grow to maxSize");
}

void hybridFallbackAndMixed(Scene& scene) {
    auto presenter = gpu::createPresenter(headless(), window::RendererPolicy::HybridAuto);
    auto deep = buildDeepClipList();
    auto r0 = presenter->present(deep, scene.masks, scene.sprites, clear);
    require(r0.ok && !r0.usedGpu, "hybrid clip depth 17 frame failed");
    verifySoftwareReadback(*presenter, deep, scene.masks, scene.sprites, width, height);

    auto r1 = presenter->present(scene.list, scene.masks, scene.sprites, clear);
    require(r1.ok && !r1.usedGpu, "hybrid recovery frame failed");
    verifySoftwareReadback(*presenter, scene.list, scene.masks, scene.sprites, width, height);

    auto mixed = buildMixedFilterScene();
    auto r2 = presenter->present(mixed.list, mixed.masks, mixed.sprites, clear);
    require(r2.ok && !r2.usedGpu, "hybrid mixed filter frame failed");
    verifySoftwareReadback(*presenter, mixed.list, mixed.masks, mixed.sprites, width, height);
}

void hybridRapidResize(Scene& scene) {
    auto presenter = gpu::createPresenter(headless(), window::RendererPolicy::HybridAuto);
    constexpr struct { unsigned w, h; } sizes[] = {
        {256, 192}, {256, 192}, {128, 96}, {311, 173}, {64, 48}, {256, 192},
    };
    for (auto s : sizes) {
        require(presenter->resize(s.w, s.h, 1), "hybrid rapid resize failed");
        auto res = presenter->present(scene.list, scene.masks, scene.sprites, clear);
        require(res.ok && !res.usedGpu, "hybrid rapid resize present failed");
        verifySoftwareReadback(*presenter, scene.list, scene.masks, scene.sprites, s.w, s.h);
    }
}

void copyDamageRect(std::vector<std::uint8_t>& dst, std::span<const std::uint8_t> src,
                    unsigned w, unsigned h, RectF rect) {
    const unsigned x0 = unsigned(std::clamp(std::floor(double(rect.x)), 0.0, double(w)));
    const unsigned y0 = unsigned(std::clamp(std::floor(double(rect.y)), 0.0, double(h)));
    const unsigned x1 = unsigned(std::clamp(std::ceil(double(rect.x) + double(rect.width)), 0.0, double(w)));
    const unsigned y1 = unsigned(std::clamp(std::ceil(double(rect.y) + double(rect.height)), 0.0, double(h)));
    if (x1 <= x0 || y1 <= y0) return;
    const std::size_t rowBytes = std::size_t(x1 - x0) * 4;
    for (unsigned y = y0; y < y1; ++y) {
        const std::size_t off = (std::size_t(y) * w + x0) * 4;
        std::memcpy(dst.data() + off, src.data() + off, rowBytes);
    }
}

class RecordingWindowSink final : public window::Window {
public:
    explicit RecordingWindowSink(window::NativeSurfaceHandle h) : handle_(h) {}

    window::NativeSurfaceHandle surfaceHandle() const noexcept override { return handle_; }
    std::uint32_t logicalWidth() const noexcept override { return handle_.widthPx; }
    std::uint32_t logicalHeight() const noexcept override { return handle_.heightPx; }
    std::uint32_t physicalWidth() const noexcept override { return handle_.widthPx; }
    std::uint32_t physicalHeight() const noexcept override { return handle_.heightPx; }
    float scale() const noexcept override { return handle_.scale; }
    void setTitle(std::string_view) override {}
    void setCursor(window::CursorShape) override {}
    void setImeCursorRect(gfx::RectF) override {}
    void show() override {}
    void hide() override {}
    void close() override {}
    bool isClosed() const noexcept override { return false; }
    void requestFrame() override {}
    void activate(std::string_view) override {}
    void requestActivationToken(std::string_view, std::function<void(std::string)>) override {}
    void setClipboardText(std::string_view) override {}
    std::string clipboardText() const override { return {}; }
    void setEventCallback(EventCallback) override {}
    void injectEvent(const window::InputEvent&) override {}

    bool commitSoftwarePixels(std::span<const std::uint8_t> bytes, std::uint32_t,
                              std::uint32_t) override {
        ++fullCommits;
        lastDamage.clear();
        framebuffer.assign(bytes.begin(), bytes.end());
        return true;
    }

    bool commitSoftwarePixels(std::span<const std::uint8_t> bytes, std::uint32_t w,
                              std::uint32_t h, std::span<const gfx::RectF> damage) override {
        ++damageCommits;
        lastDamage.assign(damage.begin(), damage.end());
        if (throwOnNextDamageCommit) {
            throwOnNextDamageCommit = false;
            throw std::runtime_error("simulated damage commit failure");
        }
        if (framebuffer.size() != bytes.size()) {
            framebuffer.assign(bytes.begin(), bytes.end());
            return true;
        }
        for (const auto& rect : damage) copyDamageRect(framebuffer, bytes, w, h, rect);
        return true;
    }

    unsigned fullCommits{};
    unsigned damageCommits{};
    bool throwOnNextDamageCommit{};
    std::vector<gfx::RectF> lastDamage;
    std::vector<std::uint8_t> framebuffer;

private:
    window::NativeSurfaceHandle handle_;
};

void verifySinkMatchesBgra(const std::vector<std::uint8_t>& sinkPixels, const DrawList& list,
                           SkylineAtlas& masks, SkylineAtlas& sprites, unsigned w, unsigned h) {
    SoftwareBackend ref;
    require(ref.resize(w, h, FramebufferFormat::BGRA8), "BGRA ref resize failed");
    ref.render(list, masks, sprites, clear);
    require(std::ranges::equal(sinkPixels, ref.pixels()), "hybrid sink BGRA pixels mismatch");
}

void requireSingleTileDamage(const RecordingWindowSink& sink, const char* msg) {
    require(sink.lastDamage.size() == 1, msg);
    require(sink.lastDamage[0].width == 64.0f, msg);
    require(sink.lastDamage[0].height == 64.0f, msg);
}

window::NativeSurfaceHandle surfaceHandle(window::SurfaceKind kind) {
    return {kind, nullptr, nullptr, 0, width, height, 1.0f};
}

void verifyHybridIncrementalPolicy(window::RendererPolicy policy,
                                   window::SurfaceKind kind = window::SurfaceKind::Headless) {
    SkylineAtlas masks{AtlasFormat::R8}, sprites{AtlasFormat::RGBA8};
    DrawList listA, listB;
    Painter(listA).fillRoundedRect({8, 8, 40, 40}, {}, {80, 120, 200, 255});
    Painter(listB).fillRoundedRect({8, 8, 40, 40}, {}, {80, 120, 200, 255});
    Painter(listB).fillRoundedRect({136, 72, 32, 32}, {}, {240, 180, 40, 255});

    RecordingWindowSink sink(surfaceHandle(kind));
    auto presenter = gpu::createPresenter(sink.surfaceHandle(), policy, &sink);
    require(!presenter->isGpu(), "incremental test expects software mode");

    const auto r0 = presenter->present(listA, masks, sprites, clear);
    require(r0.ok, "incremental frame 0 failed");
    require(!r0.usedGpu, "incremental frame 0 used GPU");
    require(sink.damageCommits == 1, "frame 0 did not use incremental commit");
    require(sink.fullCommits == 0, "frame 0 unexpectedly used full commit");
    require(sink.lastDamage.size() == 1, "frame 0 damage rect count");
    require(sink.lastDamage[0].width == float(width), "frame 0 damage width");
    require(sink.lastDamage[0].height == float(height), "frame 0 damage height");
    verifySinkMatchesBgra(sink.framebuffer, listA, masks, sprites, width, height);

    const auto r1 = presenter->present(listA, masks, sprites, clear);
    require(r1.ok, "unchanged frame failed");
    require(!r1.usedGpu, "unchanged frame used GPU");
    require(sink.damageCommits == 2, "unchanged frame commit count");
    require(sink.lastDamage.empty(), "unchanged frame delivered non-empty damage");

    const auto r2 = presenter->present(listB, masks, sprites, clear);
    require(r2.ok, "partial update frame failed");
    require(!r2.usedGpu, "partial update frame used GPU");
    require(sink.damageCommits == 3, "partial update commit count");
    requireSingleTileDamage(sink, "partial update localized to 64x64 tile");
    verifySinkMatchesBgra(sink.framebuffer, listB, masks, sprites, width, height);

    require(presenter->resize(width, height, 1.0f), "unchanged hybrid resize failed");
    const auto r3 = presenter->present(listA, masks, sprites, clear);
    require(r3.ok, "post-noop-resize partial frame failed");
    require(!r3.usedGpu, "post-noop-resize partial frame used GPU");
    requireSingleTileDamage(sink, "unchanged resize preserved incremental partial damage");
    verifySinkMatchesBgra(sink.framebuffer, listA, masks, sprites, width, height);
}

void verifyFullCommitSurface(window::SurfaceKind kind) {
    SkylineAtlas masks{AtlasFormat::R8}, sprites{AtlasFormat::RGBA8};
    DrawList listA, listB;
    Painter(listA).fillRoundedRect({8, 8, 40, 40}, {}, {80, 120, 200, 255});
    Painter(listB).fillRoundedRect({8, 8, 40, 40}, {}, {80, 120, 200, 255});
    Painter(listB).fillRoundedRect({136, 72, 32, 32}, {}, {240, 180, 40, 255});

    RecordingWindowSink sink(surfaceHandle(kind));
    auto presenter = gpu::createPresenter(sink.surfaceHandle(), window::RendererPolicy::Software, &sink);
    require(!presenter->isGpu(), "full-commit surface test expects software mode");

    const auto r0 = presenter->present(listA, masks, sprites, clear);
    require(r0.ok, "full-commit frame 0 failed");
    require(!r0.usedGpu, "full-commit frame 0 used GPU");
    require(sink.fullCommits == 1, "frame 0 must use 3-arg full commit");
    require(sink.damageCommits == 0, "frame 0 must not use 4-arg damage commit");
    verifySinkMatchesBgra(sink.framebuffer, listA, masks, sprites, width, height);

    const auto r1 = presenter->present(listA, masks, sprites, clear);
    require(r1.ok, "full-commit unchanged frame failed");
    require(sink.fullCommits == 2, "unchanged frame must use 3-arg full commit");
    require(sink.damageCommits == 0, "unchanged frame must not use 4-arg damage commit");

    const auto r2 = presenter->present(listB, masks, sprites, clear);
    require(r2.ok, "full-commit partial update frame failed");
    require(sink.fullCommits == 3, "partial update must use 3-arg full commit");
    require(sink.damageCommits == 0, "partial update must not use 4-arg damage commit");
    verifySinkMatchesBgra(sink.framebuffer, listB, masks, sprites, width, height);

    require(presenter->resize(width, height, 1.0f), "full-commit unchanged resize failed");
    const auto r3 = presenter->present(listA, masks, sprites, clear);
    require(r3.ok, "full-commit post-resize frame failed");
    require(sink.fullCommits == 4, "post-resize frame must use 3-arg full commit");
    require(sink.damageCommits == 0, "post-resize frame must not use 4-arg damage commit");
    verifySinkMatchesBgra(sink.framebuffer, listA, masks, sprites, width, height);
}

void verifyHybridThrowingSinkRecovery() {
    SkylineAtlas masks{AtlasFormat::R8}, sprites{AtlasFormat::RGBA8};
    DrawList listA, listB, listC;
    Painter(listA).fillRoundedRect({8, 8, 40, 40}, {}, {80, 120, 200, 255});
    Painter(listB).fillRoundedRect({8, 8, 40, 40}, {}, {80, 120, 200, 255});
    Painter(listB).fillRoundedRect({136, 72, 32, 32}, {}, {240, 180, 40, 255});
    Painter(listC).fillRoundedRect({8, 8, 40, 40}, {}, {80, 120, 200, 255});
    Painter(listC).fillRoundedRect({136, 72, 32, 32}, {}, {240, 180, 40, 255});
    Painter(listC).fillRoundedRect({200, 136, 32, 32}, {}, {60, 210, 140, 255});

    RecordingWindowSink sink(surfaceHandle(window::SurfaceKind::Wayland));
    auto presenter = gpu::createPresenter(sink.surfaceHandle(), window::RendererPolicy::Software, &sink);
    require(!presenter->isGpu(), "throwing-sink test expects software mode");

    const auto rA = presenter->present(listA, masks, sprites, clear);
    require(rA.ok && !rA.usedGpu, "throwing-sink frame A failed");
    require(sink.damageCommits == 1, "throwing-sink frame A commit count");
    verifySinkMatchesBgra(sink.framebuffer, listA, masks, sprites, width, height);

    sink.throwOnNextDamageCommit = true;
    bool caught = false;
    try {
        (void)presenter->present(listB, masks, sprites, clear);
    } catch (const std::runtime_error&) {
        caught = true;
    }
    require(caught, "throwing-sink frame B did not throw");
    require(!sink.throwOnNextDamageCommit, "throwing-sink flag was not cleared");
    requireSingleTileDamage(sink, "throwing-sink frame B should have attempted single-tile damage");
    verifySinkMatchesBgra(sink.framebuffer, listA, masks, sprites, width, height);

    const auto rC = presenter->present(listC, masks, sprites, clear);
    require(rC.ok && !rC.usedGpu, "throwing-sink frame C failed");
    require(sink.damageCommits == 3, "throwing-sink frame C commit count");
    require(sink.fullCommits == 0, "throwing-sink frame C unexpectedly used full commit");
    require(sink.lastDamage.size() == 1, "throwing-sink frame C must emit single full-frame damage rect");
    require(sink.lastDamage[0].x == 0.0f, "throwing-sink frame C full-frame damage x");
    require(sink.lastDamage[0].y == 0.0f, "throwing-sink frame C full-frame damage y");
    require(sink.lastDamage[0].width == float(width), "throwing-sink frame C full-frame damage width");
    require(sink.lastDamage[0].height == float(height), "throwing-sink frame C full-frame damage height");
    verifySinkMatchesBgra(sink.framebuffer, listC, masks, sprites, width, height);

    const auto rD = presenter->present(listC, masks, sprites, clear);
    require(rD.ok && !rD.usedGpu, "throwing-sink post-recovery cache re-prime frame failed");
    require(sink.damageCommits == 4, "throwing-sink post-recovery re-prime commit count");
    verifySinkMatchesBgra(sink.framebuffer, listC, masks, sprites, width, height);

    const auto rE = presenter->present(listC, masks, sprites, clear);
    require(rE.ok && !rE.usedGpu, "throwing-sink post-recovery unchanged frame failed");
    require(sink.damageCommits == 5, "throwing-sink post-recovery unchanged commit count");
    require(sink.lastDamage.empty(), "throwing-sink recovery did not clear softwareStale");
}

void testHybridSoftwareIncrementalDamage() {
    verifyHybridIncrementalPolicy(window::RendererPolicy::Software);
    verifyHybridIncrementalPolicy(window::RendererPolicy::HybridAuto);
    verifyHybridIncrementalPolicy(window::RendererPolicy::Software, window::SurfaceKind::Wayland);
    verifyFullCommitSurface(window::SurfaceKind::Cocoa);
    verifyFullCommitSurface(window::SurfaceKind::Xcb);
    verifyFullCommitSurface(window::SurfaceKind::Win32);
    verifyHybridThrowingSinkRecovery();
}

void compareSize(std::span<const std::uint8_t> cpu, std::span<const std::uint8_t> gpu,
                 unsigned w, unsigned h) {
    require(cpu.size() == gpu.size() && cpu.size() == std::size_t(w) * h * 4,
            "pixel buffer length mismatch");
    for (std::size_t i = 0; i < cpu.size(); ++i) {
        if (std::abs(int(cpu[i]) - gpu[i]) <= 1) continue;
        std::fprintf(stderr, "Pixel (%zu, %zu) channel %zu CPU %d GPU %d\n",
                     i / 4 % w, i / 4 / w, i % 4, cpu[i], gpu[i]);
        require(false, "pixel exceeds 1 LSB parity tolerance");
    }
}

std::vector<std::uint8_t> parityAt(window::Presenter& presenter, const DrawList& list,
                                   SkylineAtlas& masks, SkylineAtlas& sprites,
                                   unsigned w, unsigned h) {
    SoftwareBackend sw;
    require(sw.resize(w, h, FramebufferFormat::RGBA8), "software resize failed");
    sw.render(list, masks, sprites, clear);
    auto result = presenter.present(list, masks, sprites, clear);
    require(result.ok && result.usedGpu, "offscreen GPU render failed");
    for (unsigned i = 0; i < masks.pageCount(); ++i)
        require(masks.dirtyRect(i).empty(), "mask dirty upload pending");
    for (unsigned i = 0; i < sprites.pageCount(); ++i)
        require(sprites.dirtyRect(i).empty(), "sprite dirty upload pending");
    unsigned rw{}, rh{};
    std::vector<std::uint8_t> pixels;
    require(presenter.readbackRgba(pixels, rw, rh), "GPU readback failed");
    require(rw == w && rh == h, "GPU readback dimensions changed");
    compareSize(sw.pixels(), pixels, w, h);
    return pixels;
}

std::vector<std::uint8_t> renderGpu(window::Presenter& presenter, const DrawList& list,
                                    AtlasScene& atlas, Rgba8 background) {
    auto result = presenter.present(list, atlas.masks, atlas.sprites, background);
    require(result.ok && result.usedGpu, "expected offscreen GPU frame");
    unsigned w{}, h{};
    std::vector<std::uint8_t> pixels;
    require(presenter.readbackRgba(pixels, w, h), "offscreen readback failed");
    require(w == width && h == height && pixels.size() == width * height * 4, "bad readback size");
    require(result.frameDigest == gpu::detail::digest(pixels), "direct readback digest mismatch");
    return pixels;
}

void testMixedSolidRuns(window::Presenter& presenter, Scene& scene) {
    DrawList list;
    Painter p(list);
    p.fillRoundedRect({1, 1, 120, 90}, CornerRadii::uniform(8), {13, 22, 31, 128});
    p.fillRoundedRect({-10, -8, 280, 220}, {}, {18, 43, 78, 255});
    list.pushClip({4, 10, 190, 154});
    for (int i = 0; i < 36; ++i)
        p.fillRoundedRect({float(i * 6), 0, 7, 82}, {}, {std::uint8_t(i * 7), 140, 13, 255});
    p.fillVerticalGradient({8, 24, 199, 92}, CornerRadii::uniform(6),
                           {30, 155, 140, 178}, {205, 71, 62, 76});
    for (int i = 0; i < 25; ++i)
        p.fillRoundedRect({float(i * 7), 67, 4, 120}, {}, {22, 15, std::uint8_t(i * 10), 255});
    list.popClip();
    p.fillRoundedRect({.5f, 80, 96, 54}, {}, {24, 31, 243, 147});
    parityAt(presenter, list, scene.masks, scene.sprites, width, height);
}

Rgba8 rectOptimizationColor(unsigned index) {
    return {std::uint8_t((19u + index * 67u) % 253u),
            std::uint8_t((91u + index * 43u) % 241u),
            std::uint8_t((163u + index * 79u) % 227u), 255};
}

void appendPlainRect(DrawList& list, float x0, float y0, float x1, float y1,
                     Rgba8 color, float scale, bool reference) {
    DrawPrim prim{};
    prim.x0 = x0 * scale;
    prim.y0 = y0 * scale;
    prim.x1 = x1 * scale;
    prim.y1 = y1 * scale;
    prim.fill_rgba = color.premultiply().pack();
    prim.kind = static_cast<std::uint8_t>(PrimKind::RoundedRect);
    if (reference) prim.flags = Bilinear;
    list.append(prim);
}

void appendPlainRectRun(DrawList& list, float x, float y, float scale,
                        bool reference, unsigned salt) {
    for (unsigned i = 0; i < 24; ++i) {
        const float col = float(i % 6), row = float(i / 6);
        const float left = x + col * 16.0f;
        const float top = y + row * 8.0f;
        appendPlainRect(list, left, top, left + 20.0f, top + 12.0f,
                        rectOptimizationColor(salt + i), scale, reference);
    }
}

DrawList buildRectOptimizationScene(float scale, bool reference, Rgba8 cover) {
    DrawList list;
    list.reserve(64, 2);
    appendPlainRect(list, 0, 0, float(width), float(height), cover, 1.0f, reference);
    appendPlainRectRun(list, 4, 4, scale, reference, 0);
    Painter painter(list);
    painter.fillVerticalGradient({16 * scale, 28 * scale, 92 * scale, 40 * scale},
                                 CornerRadii::uniform(8 * scale),
                                 {250, 90, 30, 172}, {20, 180, 220, 128});
    list.pushClip({12 * scale, 40 * scale, 94 * scale, 24 * scale});
    appendPlainRect(list, 0.25f, 38.75f, 112, 62, {186, 38, 171, 255}, scale, reference);
    list.popClip();
    appendPlainRectRun(list, 8, 48, scale, reference, 32);
    appendPlainRect(list, 112.25f, 8.75f, 112.75f, 89, {42, 218, 76, 255}, scale, reference);
    return list;
}

void resetRectOptimizationFrame(window::Presenter& presenter, float scale) {
    require(presenter.resize(0, 0, scale), "rect optimization pause failed");
    require(presenter.resize(width, height, scale), "rect optimization resize failed");
}

// Rectangle shaders ignore the atlas-only Bilinear bit. Plain-only planners
// reject flagged rectangles, so the reference scene uses identical geometry
// through the general SDF path without backend hooks.
void testRectFillAndClearOptimization(window::Presenter& presenter) {
    constexpr Rgba8 backgrounds[]{{9, 18, 31, 255}, {226, 219, 202, 255}};
    constexpr Rgba8 covers[]{{24, 94, 136, 255}, {198, 62, 92, 255}};
    AtlasScene atlas;
    for (float scale : {1.0f, 1.25f, 1.5f, 2.0f}) {
        for (unsigned bg = 0; bg < 2; ++bg) {
            const auto optimizedList = buildRectOptimizationScene(scale, false, covers[bg]);
            resetRectOptimizationFrame(presenter, scale);
            const auto optimized = renderGpu(presenter, optimizedList, atlas, backgrounds[bg]);
            const auto referenceList = buildRectOptimizationScene(scale, true, covers[bg]);
            resetRectOptimizationFrame(presenter, scale);
            const auto reference = renderGpu(presenter, referenceList, atlas, backgrounds[bg]);
            require(optimized == reference, "optimized rectangle readback differs byte-for-byte");
        }
    }
}

// An atlas filtering flag is inert for plain rectangles but forces the
// general pipeline. Compare the two paths on the same device, including AA.
DrawList disjointLayer(unsigned step, bool reference) {
    DrawList list;
    for (unsigned i = 0; i < 48; ++i) {
        const unsigned row = (i / 8 + step) % 6;
        const auto fraction = [](unsigned n) { return float(n % 256u) / 256.f; };
        DrawPrim p{};
        p.x0 = float((i % 8) * 32) + fraction(11 * i + 17 * step);
        p.y0 = float(row * 32) + fraction(27 * row + 19 * step);
        p.x1 = p.x0 + 29.f + fraction(37 * i);
        p.y1 = p.y0 + 28.f + fraction(41 * step);
        p.fill_rgba = Rgba8{std::uint8_t(11 * step + i), std::uint8_t(i * 23),
                            std::uint8_t(i * 7 + step * 37), 255}.pack();
        if (reference) p.flags = Bilinear;
        list.append(p);
    }
    return list;
}

void checkLayer(const std::vector<std::uint8_t>& expected, const std::vector<std::uint8_t>& actual,
                const char* layer, unsigned step) {
    require(expected.size() == actual.size(), "layer readback size changed");
    const auto diff = std::ranges::mismatch(expected, actual);
    if (diff.in1 == expected.end()) return;
    const auto offset = std::size_t(diff.in1 - expected.begin());
    std::fprintf(stderr, "%s step %u pixel (%zu, %zu) channel %zu expected %u, got %u\n",
                 layer, step, offset / 4 % width, offset / 4 / width, offset % 4,
                 unsigned(*diff.in1), unsigned(*diff.in2));
    std::exit(1);
}

void testDisjointLayer(window::Presenter& presenter) {
    AtlasScene atlas;
    for (unsigned step = 0; step < 17; ++step) {
        Rgba8 bg{std::uint8_t(step * 15), std::uint8_t(255 - step), std::uint8_t(37 * step), 255};
        auto expected = renderGpu(presenter, disjointLayer(step, true), atlas, bg);
        auto actual = renderGpu(presenter, disjointLayer(step, false), atlas, bg);
        checkLayer(expected, actual, "disjoint layer", step);
    }
}

DrawList columnLayer(unsigned step, bool reference) {
    DrawList list;
    for (unsigned i = 0; i < 64; ++i) {
        const auto f = [](unsigned x) { return float(x % 256) / 256.f; };
        DrawPrim p{};
        p.x0 = float(i * 4) + f(i * 27 + 9 * step);
        p.x1 = float(i * 4 + 3) + f(step * 31 + i * 33);
        p.y0 = float(i % 4) + f(i * 19 + step);
        p.y1 = float(128 + i) + f(step * 17 + i);
        p.fill_rgba = Rgba8{std::uint8_t(17 * step + i), std::uint8_t(i * 37),
                            std::uint8_t(9 * i + step * 29), 255}.pack();
        if (reference) p.flags = Bilinear;
        list.append(p);
    }
    return list;
}

void testColumns(window::Presenter& presenter) {
    AtlasScene atlas;
    for (unsigned step = 0; step < 19; ++step) {
        Rgba8 bg{std::uint8_t(13 * step), std::uint8_t(255 - step), std::uint8_t(37 * step), 255};
        auto expected = renderGpu(presenter, columnLayer(step, true), atlas, bg);
        auto actual = renderGpu(presenter, columnLayer(step, false), atlas, bg);
        checkLayer(expected, actual, "column layer", step);
    }
}

#ifdef NUSKI_D3D12_PARITY_TEST
void testWarpBlend() {
    gpu::detail::forceWarpForParity = true;
    auto presenter = gpu::createGpuPresenter(headless(), true);
    require(presenter && presenter->isGpu(), "WARP presenter creation failed");
    testDisjointLayer(*presenter);
    testColumns(*presenter);
}
#endif

void testAtlasCopyReuse(window::Presenter& presenter) {
    AtlasScene scene;
    const auto glyph = scene.masks.allocate(21, 23).value();
    const auto icon = scene.sprites.allocate(45, 47).value();
    const auto large = scene.sprites.allocate(151, 133).value();
    Painter painter(scene.list);
    painter.drawGlyph({2, 2, 21, 23}, glyph, {255, 255, 255, 255}, 0);
    painter.drawSprite({40, 4, 45, 47}, icon, {255, 255, 255, 255}, 0);
    painter.drawSprite({90, 4, 151, 133}, large, {255, 255, 255, 255}, 0);
    // Mix two small copies at different aligned offsets with a copy larger
    // than the entire staging buffer. Revisit both command slots repeatedly.
    for (unsigned i = 0; i < 9; ++i) {
        writeMask(scene.masks, glyph, i);
        writeCheckerSprite(scene.sprites, icon, i);
        if (i % 3 == 0) writeCheckerSprite(scene.sprites, large, i);
        parityAt(presenter, scene.list, scene.masks, scene.sprites, width, height);
    }
}

void testQuantizedShading(window::Presenter& presenter) {
    AtlasScene scene;
    auto glyph = scene.masks.allocate(256, 1).value();
    std::vector<std::uint8_t> ramp(256);
    for (unsigned i = 0; i < ramp.size(); ++i) ramp[i] = std::uint8_t(i);
    require(scene.masks.write(glyph, ramp), "glyph coverage ramp write failed");
    Painter painter(scene.list);
    painter.drawGlyph({0, 0, 256, 1}, glyph, {255, 255, 255, 255}, StemDarkening);
    painter.drawGlyph({0, 1, 256, 1}, glyph, {255, 255, 255, 255}, StemDarkening | Bilinear);
    // Halfway between 0 and 1, software rounds up before darkening.
    painter.drawGlyph({-0.5f, 2, 256, 1}, glyph, {255, 255, 255, 255}, StemDarkening | Bilinear);
    painter.fillVerticalGradient({0, 4, 8, 5}, {}, {0, 0, 0, 255}, {254, 254, 254, 255});
    auto pixels = renderGpu(presenter, scene.list, scene, {});
    for (unsigned i = 0; i < 2 * width * 4; ++i)
        require(pixels[i] == glyphStemDarkening[i / 4 % 256], "darkened glyph byte mismatch");
    require(pixels[(2 * width) * 4] == glyphStemDarkening[1], "fractional stem coverage mismatch");
    // The first pixel center maps to t=26/256, giving 26 instead of 25.
    constexpr std::uint8_t expected[]{26, 76, 127, 178, 228};
    for (unsigned row = 0; row < 5; ++row) {
        auto base = ((row + 4) * width + 3) * 4;
        for (unsigned c = 0; c < 3; ++c)
            require(pixels[base + c] == expected[row], "5px gradient byte mismatch");
    }
}

DrawList damageScene(unsigned step) {
    DrawList list;
    Painter painter(list);
    painter.fillVerticalGradient({0, 0, width, height}, {}, {10, 20, 30, 200}, {90, 140, 220, 220});
    painter.pushClip({8, 8, 240, 176}, CornerRadii::uniform(step >= 4 ? 30.f : 12.f));
    painter.fillRoundedRect({26, 28, 176, 96}, {}, {200, 50, 90, 112});
    if (step < 3) {
        float x = step == 0 ? 16.f : 166.25f;
        painter.fillRoundedRect({x, 19, 42, 42}, CornerRadii::uniform(8), {45, 240, 180, 170});
        painter.drawCapsule({x, 42}, {x + 32, 52}, 4, {255, 255, 255, 160});
    }
    painter.popClip();
    return list;
}

void testIncrementalReadback(window::Presenter& incremental) {
    AtlasScene atlas;
    auto full = gpu::createGpuPresenter(headless(), true);
    require(bool(full), "full GPU presenter creation failed");
    for (unsigned step = 0; step < 6; ++step) {
        auto list = damageScene(step);
        auto background = step == 5 ? Rgba8{} : clear;
        auto actual = renderGpu(incremental, list, atlas, background);
        // Discard the reference backing before each frame, including the unchanged frame.
        require(full->resize(width + 1, height, 1) && full->resize(width, height, 1),
                "reference backing resize failed");
        auto expected = renderGpu(*full, list, atlas, background);
        require(actual == expected, "incremental GPU readback differs from full replay");
    }
}

DrawList distantRects(Rgba8 left, Rgba8 right) {
    DrawList list;
    Painter painter(list);
    painter.fillRoundedRect({8, 12, 36, 28}, {}, left);
    // The center must survive both clears without another blend.
    painter.fillRoundedRect({104, 76, 48, 40}, {}, {90, 190, 120, 128});
    painter.fillRoundedRect({196, 144, 48, 32}, {}, right);
    return list;
}

void testDistantDamage(window::Presenter& incremental) {
    AtlasScene atlas;
    constexpr Rgba8 red{238, 36, 60, 170}, blue{22, 76, 234, 170};
    renderGpu(incremental, distantRects(red, blue), atlas, clear);
    const auto changed = distantRects(blue, red);
    const auto actual = renderGpu(incremental, changed, atlas, clear);
    auto fresh = gpu::createGpuPresenter(headless(), true);
    require(bool(fresh), "fresh GPU presenter creation failed");
    require(actual == renderGpu(*fresh, changed, atlas, clear),
            "two distant translucent updates differ from full replay");
}

#ifdef NUSKI_VULKAN_PARITY_TEST
std::vector<std::uint8_t> renderCachedFrame(bool expectReload) {
    auto presenter = gpu::createGpuPresenter(headless(), true);
    require(bool(presenter), "pipeline cache presenter creation failed");
    require((gpu::detail::pipelineCacheBytesForParity() > 0) == expectReload,
            expectReload ? "saved pipeline cache did not reload" : "unexpected pipeline cache reload");
    AtlasScene atlas;
    return renderGpu(*presenter, damageScene(0), atlas, clear);
}

void testPipelineCache() {
    namespace fs = std::filesystem;
    const char* previous = std::getenv("XDG_CACHE_HOME");
    const bool hadCacheHome = previous != nullptr;
    const std::string saved = hadCacheHome ? previous : "";
    const auto root = fs::temp_directory_path() / ("nuski-cache-" + core::uuidV4());
    require(fs::create_directory(root), "cache test directory creation failed");
    require(setenv("XDG_CACHE_HOME", root.c_str(), 1) == 0, "cache isolation failed");

    // Destruction saves the cache. Each subsequent frame uses a new device.
    const auto original = renderCachedFrame(false);
    const auto dir = root / "nuski";
    require(fs::is_directory(dir) && !fs::is_empty(dir), "pipeline cache was not saved");
    const auto path = fs::directory_iterator(dir)->path();
    std::string blob(fs::file_size(path), '\0');
    require(!blob.empty(), "empty pipeline cache file");
    require(bool(std::ifstream(path, std::ios::binary).read(blob.data(), blob.size())),
            "pipeline cache read failed");
    require(renderCachedFrame(true) == original, "cached pipeline changed rendering");

    // Damage the shader key and driver data independently, preserving the file size.
    for (auto index : {std::size_t(0), blob.size() - 1}) {
        blob[index] ^= 1;
        require(core::AtomicFile::write(path, blob), "pipeline cache corruption failed");
        require(renderCachedFrame(false) == original, "corrupt cache recovery changed rendering");
        blob[index] ^= 1;
    }
    require(renderCachedFrame(true) == original, "repaired pipeline cache did not reload");
    require(core::AtomicFile::write(path, "short"), "pipeline cache truncation failed");
    require(renderCachedFrame(false) == original, "truncated cache recovery changed rendering");

    const int restored = hadCacheHome ? setenv("XDG_CACHE_HOME", saved.c_str(), 1)
                                      : unsetenv("XDG_CACHE_HOME");
    require(restored == 0, "cache directory restoration failed");
    fs::remove_all(root);
}
#endif

void testThreePageAtlas(window::Presenter& presenter) {
    auto paged = buildThreePageScene();
    parityAt(presenter, paged.list, paged.masks, paged.sprites, width, height);
}

// Nine full-size pages exceed the height limit of a 16,384-pixel texture.
// Sample every layer, modify only the last one, then return to smaller atlases.
void testLargeGlyphAtlas(window::Presenter& presenter) {
    SkylineAtlas masks{AtlasFormat::R8, 16}, sprites{AtlasFormat::RGBA8};
    DrawList list;
    Painter painter(list);
    std::array<AtlasRegion, 9> glyphs{};
    std::vector<std::uint8_t> pixels(1100 * 1100);
    for (unsigned i = 0; i < glyphs.size(); ++i) {
        glyphs[i] = masks.allocate(1100, 1100).value();
        require(glyphs[i].page == i, "large glyph should occupy a separate page");
        std::ranges::fill(pixels, std::uint8_t(24 * (i + 1)));
        require(masks.write(glyphs[i], pixels), "large mask write failed");
        painter.drawGlyph({float(i * 26), 8, 22, 22}, glyphs[i], {255, 255, 255, 255}, Bilinear);
    }
    const auto before = parityAt(presenter, list, masks, sprites, width, height);
    std::ranges::fill(pixels, std::uint8_t(32));
    require(masks.write(glyphs.back(), pixels), "last layer stayed pinned");
    const auto after = parityAt(presenter, list, masks, sprites, width, height);
    require(before != after, "last layer update was lost");
}

void testThreePageExactNearest(window::Presenter& presenter) {
    auto paged = buildThreePageExactNearestScene();
    SoftwareBackend sw;
    require(sw.resize(width, height, FramebufferFormat::RGBA8), "software resize failed");
    sw.render(paged.list, paged.masks, paged.sprites, clear);
    auto gpuPixels = parityAt(presenter, paged.list, paged.masks, paged.sprites, width, height);
    require(std::ranges::equal(sw.pixels(), gpuPixels), "exact nearest sprite mismatch");
}

void testSharedAtlasCoherence() {
    auto presenterA = gpu::createGpuPresenter(headless(), true);
    auto presenterB = gpu::createGpuPresenter(headless(), true);
    require(presenterA && presenterA->isGpu(), "presenter A init failed");
    require(presenterB && presenterB->isGpu(), "presenter B init failed");
    SkylineAtlas masks{AtlasFormat::R8};
    SkylineAtlas sprites{AtlasFormat::RGBA8};
    const auto regX = sprites.allocate(16, 16).value();
    const auto regY = sprites.allocate(16, 16).value();
    writeUniqueOpaqueSprite(sprites, regX, 0);
    writeUniqueOpaqueSprite(sprites, regY, 1);
    DrawList list;
    Painter painter(list);
    painter.drawSprite({16, 16, 16, 16}, regX, {255, 255, 255, 255}, 0);
    painter.drawSprite({64, 16, 16, 16}, regY, {255, 255, 255, 255}, 0);
    parityAt(*presenterA, list, masks, sprites, width, height);
    parityAt(*presenterB, list, masks, sprites, width, height);

    writeUniqueOpaqueSprite(sprites, regX, 2);
    parityAt(*presenterA, list, masks, sprites, width, height);
    writeUniqueOpaqueSprite(sprites, regY, 4);
    auto gpuB = parityAt(*presenterB, list, masks, sprites, width, height);

    SoftwareBackend sw;
    require(sw.resize(width, height, FramebufferFormat::RGBA8), "software resize failed");
    sw.render(list, masks, sprites, clear);
    require(std::ranges::equal(gpuB, sw.pixels()), "shared atlas whole-buffer parity failed");
}

void testPostPresentAtlasGrowthAndOverwrite() {
    SkylineAtlas masks{AtlasFormat::R8, 1};
    SkylineAtlas sprites{AtlasFormat::RGBA8, 1};
    const auto maskReg = masks.allocate(16, 16).value();
    const auto spriteReg = sprites.allocate(16, 16).value();
    writeMask(masks, maskReg, 0);
    writeUniqueOpaqueSprite(sprites, spriteReg, 0);
    DrawList list;
    Painter painter(list);
    painter.drawGlyph({16, 16, 16, 16}, maskReg, {240, 210, 120, 255}, 0);
    painter.drawSprite({64, 16, 16, 16}, spriteReg, {255, 255, 255, 255}, 0);

    auto presenter = gpu::createGpuPresenter(headless(), true);
    require(presenter && presenter->isGpu(), "growth test presenter init failed");
    parityAt(*presenter, list, masks, sprites, width, height);

    writeMask(masks, maskReg, 1);
    writeUniqueOpaqueSprite(sprites, spriteReg, 1);
    const auto bigMask = masks.allocate(1500, 1500);
    require(bigMask.has_value() && bigMask->page == 0, "post-present 1500x1500 mask growth failed");
    require(masks.pageSize(0) == SkylineAtlas::maxSize, "mask atlas did not grow to 2048");
    parityAt(*presenter, list, masks, sprites, width, height);

    presenter.reset();
    writeUniqueOpaqueSprite(sprites, spriteReg, 2);
    const auto bigSprite = sprites.allocate(1500, 1500);
    require(bigSprite.has_value() && bigSprite->page == 0, "post-destroy 1500x1500 sprite growth failed");
    require(sprites.pageSize(0) == SkylineAtlas::maxSize, "sprite atlas did not grow to 2048");
}

void testClipFallbackRecovery(Scene& scene) {
    RecordingWindowSink sink(headless());
    auto lazy = gpu::createPresenter(sink.surfaceHandle(), window::RendererPolicy::HybridAuto, &sink);
    auto deep = buildDeepClipList();
    const auto primed = lazy->present(deep, scene.masks, scene.sprites, clear);
    require(primed.ok && !primed.usedGpu, "initial software prime failed");
    require(sink.damageCommits == 1, "initial software prime must use 4-arg damage commit");
    require(sink.fullCommits == 0, "Headless software prime must not use 3-arg full commit");

    require(lazy->upgradeToGpu() && lazy->isGpu(), "hybrid upgrade failed");
    auto pixels = parityAt(*lazy, scene.list, scene.masks, scene.sprites, width, height);
    require(gpu::detail::gpuFrameSubmitted(), "GPU submission went unrecorded");
    require(lazy->frameDigest() == gpu::detail::digest(pixels), "hybrid GPU digest mismatch");
    std::fill(sink.framebuffer.begin(), sink.framebuffer.end(), std::uint8_t{0xAA});

    auto fallback = lazy->present(deep, scene.masks, scene.sprites, clear);
    require(fallback.ok && !fallback.usedGpu, "clip depth 17 did not fall back to software");
    require(lazy->isGpu(), "single-frame fallback permanently killed GPU presenter");
    require(sink.damageCommits == 2, "GPU-to-software transition must use 4-arg damage commit");
    require(sink.fullCommits == 0, "Headless GPU-to-software transition must not use 3-arg full commit");
    require(sink.lastDamage.size() == 1, "GPU-to-software transition must emit single full-frame damage rect");
    require(sink.lastDamage[0].x == 0.0f, "GPU-to-software full-frame damage x");
    require(sink.lastDamage[0].y == 0.0f, "GPU-to-software full-frame damage y");
    require(sink.lastDamage[0].width == float(width), "GPU-to-software full-frame damage width");
    require(sink.lastDamage[0].height == float(height), "GPU-to-software full-frame damage height");
    verifySinkMatchesBgra(sink.framebuffer, deep, scene.masks, scene.sprites, width, height);
    verifySoftwareReadback(*lazy, deep, scene.masks, scene.sprites, width, height);

    parityAt(*lazy, scene.list, scene.masks, scene.sprites, width, height);
}

void testRapidResize(window::Presenter& presenter, Scene& scene) {
    constexpr struct { unsigned w, h; } sizes[] = {
        {320, 200}, {320, 200}, {160, 120}, {97, 73}, {256, 192}, {192, 144}, {256, 192},
    };
    for (auto s : sizes) {
        require(presenter.resize(s.w, s.h, 1), "rapid GPU resize failed");
        parityAt(presenter, scene.list, scene.masks, scene.sprites, s.w, s.h);
        parityAt(presenter, scene.list, scene.masks, scene.sprites, s.w, s.h);
    }
}

void checkClippedPixels(std::span<const std::uint8_t> pixels, Rgba8 ink) {
    auto pixel = [&](unsigned x, unsigned y) {
        const auto i = (y * width + x) * 4;
        return Rgba8{pixels[i], pixels[i + 1], pixels[i + 2], pixels[i + 3]};
    };
    require(pixel(82, 18) == ink && pixel(81, 18) == clear, "fractional clip edge");
    require(pixel(192, 22) == clear, "disjoint primitive leaked");
    require(pixel(20, 20) != clear && pixel(21, 20) == clear, "subpixel glyph coverage");
    require(pixel(24, 24) != clear && pixel(24, 25) == clear, "subpixel sprite coverage");
    require(pixel(26, 26) == clear && pixel(27, 27) == clear, "sprite between pixel centers leaked");
    require(pixel(225, 80) == ink, "rounded clip interior lost");
    require(pixel(209, 80) == clear, "outer clip left edge leaked");
    require(pixel(246, 80) == clear, "middle clip right edge leaked");
    require(pixel(225, 110) == clear, "inner clip bottom edge leaked");
    require(pixel(210, 60) == clear && pixel(245, 60) == clear, "rounded clip corners leaked");
}

void testClippedQuads(window::Presenter* presenter, Scene& scene) {
    DrawList list;
    Painter painter(list);
    constexpr Rgba8 ink{244, 132, 64, 255};
    constexpr auto corners = CornerRadii::uniform(14);

    painter.pushClip({82.25f, 18.5f, 36.5f, 15.25f});
    painter.fillRoundedRect({-4096, -32768, 8192, 65536}, corners, ink);
    // DrawList rejects disjoint bounds on append. Move this test instance
    // afterwards so a fully clipped on-screen quad reaches the vertex shader.
    painter.fillRoundedRect({90, 20, 8, 8}, {}, ink);
    auto& hidden = const_cast<DrawPrim&>(list.prims().back());
    hidden.x0 += 100;
    hidden.x1 += 100;
    painter.popClip();

    painter.drawGlyph({20.25f, 20.25f, 0.5f, 0.5f}, scene.glyph, ink, 0);
    painter.drawSprite({24.125f, 24.125f, 0.75f, 0.75f}, scene.sprite);
    painter.drawSprite({26.6f, 26.6f, 0.8f, 0.8f}, scene.sprite);

    // Rounded clips keep their local bounds. Walking both parents narrows
    // the leaf to [210, 246) x [60, 110) before corner coverage.
    painter.pushClip({210, 56, 42, 64}, corners);
    painter.pushClip({204, 60, 42, 68}, corners);
    painter.pushClip({198, 46, 56, 64}, corners);
    painter.fillRoundedRect({180, 36, 90, 100}, {}, ink);
    painter.popClip();
    painter.popClip();
    painter.popClip();

    painter.pushClip({46.25f, 50.25f, 148.5f, 82.5f}, corners);
    painter.pushClip({49.5f, 51.5f, 142, 78});
    painter.drawGlyph({39.25f, 46.75f, 64, 48}, scene.glyph, ink, 0);
    painter.drawSprite({136.75f, 46.25f, 64, 48}, scene.sprite);
    painter.drawCapsule({12, 111}, {223, 121}, 6.5f, ink);
    painter.popClip();
    painter.popClip();

    painter.pushClip({44, 149, 168, 19});
    painter.drawShadow({33, 153, 186, 22}, corners, {0, 1}, 4, {0, 0, 0, 190});
    painter.popClip();
    painter.fillRoundedRect({-28, 5, 44, 32}, corners, ink);
    painter.drawSprite({260, 12, 32, 32}, scene.sprite);
    painter.drawCapsule({10, -31}, {218, -14}, 4, ink);
    if (presenter) {
        const auto pixels = parityAt(*presenter, list, scene.masks, scene.sprites,
                                     width, height);
        checkClippedPixels(pixels, ink);
    } else {
        SoftwareBackend sw;
        require(sw.resize(width, height, FramebufferFormat::RGBA8), "clipped reference resize failed");
        sw.render(list, scene.masks, scene.sprites, clear);
        checkClippedPixels(sw.pixels(), ink);
    }
}

void testButtonChrome(window::Presenter& presenter) {
    using namespace ui;
    auto font = FontFace::loadFile(NUSKI_TEST_FONT);
    require(font.has_value(), "button parity font unavailable");
    UiContext ctx(*font);
    DrawList list;
    FlexBox row(Direction::Row, 6, 4);
    row.align = Align::Center;
    auto& save = row.emplace<Button>("Save", ButtonVariant::Primary);
    row.emplace<Button>("Sync").setLoading(true);
    row.emplace<Button>("Add", ButtonVariant::Outline).buttonSize = ButtonSize::Compact;
    row.emplace<ToggleButton>("Pin", true, ButtonVariant::Ghost);
    row.emplace<Button>("Edit", ButtonVariant::AccentText).hovered = true;
    row.emplace<Button>("Delete", ButtonVariant::Danger).states.pressed = true;
    row.emplace<SplitButton>("Run", [](PopupMenu& menu) { menu.addItem("all", "Run all"); });
    ctx.RenderFrame(row, list, 520, 49);
    ctx.focus(&save, FocusReason::Keyboard);
    for (float scale : {1.f, 1.25f, 1.5f, 2.f}) {
        const auto w = unsigned(520 * scale), h = unsigned(std::ceil(49 * scale));
        require(presenter.resize(w, h, scale), "button frame resize failed");
        for (auto theme : {Theme::Daylight, Theme::Midnight, Theme::SolarizedDark}) {
            ctx.theme = themeTokens(theme);
            ctx.RenderFrame(row, list, 520, 49, scale);
            parityAt(presenter, list, ctx.glyphs.atlas, ctx.sprites.atlas, w, h);
        }
    }
}

Rgba8 npotCheckerColor(unsigned x, unsigned y) {
    constexpr Rgba8 palette[3]{{44, 88, 68, 255}, {214, 224, 194, 255}, {92, 132, 176, 255}};
    return palette[(x * 3u + y * 5u + ((x + y) & 1u)) % 3u];
}

AtlasRegion writePoisonSprite(SkylineAtlas& atlas, unsigned w, unsigned h) {
    const auto reg = atlas.allocate(w, h).value();
    std::vector<std::uint8_t> poison(std::size_t(w) * h * 4);
    for (std::size_t i = 0; i < poison.size(); i += 4) {
        poison[i] = 255;
        poison[i + 1] = 0;
        poison[i + 2] = 255;
        poison[i + 3] = 255;
    }
    require(atlas.write(reg, poison), "poison sprite write failed");
    return reg;
}

AtlasRegion writeNpotTiledSprite(SkylineAtlas& atlas, unsigned tileW, unsigned tileH,
                                 unsigned repsX = 1, unsigned repsY = 1) {
    const unsigned w = tileW * repsX, h = tileH * repsY;
    const auto reg = atlas.allocate(w, h).value();
    std::vector<std::uint8_t> pixels;
    pixels.reserve(std::size_t(w) * h * 4);
    for (unsigned y = 0; y < h; ++y) {
        for (unsigned x = 0; x < w; ++x) {
            const auto c = npotCheckerColor(x % tileW, y % tileH);
            pixels.insert(pixels.end(), {c.r, c.g, c.b, c.a});
        }
    }
    require(atlas.write(reg, pixels), "NPOT tiled sprite write failed");
    return reg;
}

AtlasRegion writeSplitCardSprite(SkylineAtlas& atlas) {
    constexpr unsigned w = 40, h = 56;
    const auto reg = atlas.allocate(w, h).value();
    std::vector<std::uint8_t> pixels;
    pixels.reserve(std::size_t(w) * h * 4);
    for (unsigned y = 0; y < h; ++y) {
        const Rgba8 c = y < h / 2 ? Rgba8{228, 172, 44, 255} : Rgba8{36, 76, 168, 255};
        for (unsigned x = 0; x < w; ++x) {
            pixels.insert(pixels.end(), {c.r, c.g, c.b, c.a});
        }
    }
    require(atlas.write(reg, pixels), "split card sprite write failed");
    return reg;
}

Rgba8 readRgbaAt(std::span<const std::uint8_t> pixels, unsigned x, unsigned y) {
    const std::size_t i = (std::size_t(y) * width + x) * 4;
    return {pixels[i], pixels[i + 1], pixels[i + 2], pixels[i + 3]};
}

void verifyNoMagentaBleed(std::span<const std::uint8_t> pixels) {
    for (std::size_t i = 0; i < pixels.size(); i += 4) {
        const bool magenta = pixels[i] > 235 && pixels[i + 1] < 20 && pixels[i + 2] > 235;
        require(!magenta, "atlas neighbor magenta bled into tiled or rounded sprite");
    }
}

void verifyExactNearestNpot(std::span<const std::uint8_t> pixels,
                            unsigned bx, unsigned by, unsigned bw, unsigned bh) {
    for (unsigned y = 0; y < bh; ++y) {
        for (unsigned x = 0; x < bw; ++x) {
            require(readRgbaAt(pixels, bx + x, by + y) == npotCheckerColor(x % 13u, y % 17u),
                    "NPOT nearest tile repeat pixel mismatch");
        }
    }
}

void verifyToroidalBilinearSeam(SkylineAtlas& masks, SkylineAtlas& sprites,
                                AtlasRegion tile1x1, AtlasRegion tile2x2) {
    DrawList tiledList, predupList;
    Painter(tiledList).drawSpriteEx({16, 16, 52, 68}, tile1x1,
                                    {.flags = Bilinear, .tileWidth = 26.0f, .tileHeight = 34.0f});
    Painter(predupList).drawSprite({16, 16, 52, 68}, tile2x2, {255, 255, 255, 255}, Bilinear);
    SoftwareBackend swTiled, swPredup;
    require(swTiled.resize(width, height, FramebufferFormat::RGBA8), "seam swTiled resize failed");
    require(swPredup.resize(width, height, FramebufferFormat::RGBA8), "seam swPredup resize failed");
    swTiled.render(tiledList, masks, sprites, clear);
    swPredup.render(predupList, masks, sprites, clear);
    for (unsigned y = 20; y < 80; ++y) {
        for (unsigned x = 20; x < 64; ++x) {
            const auto a = readRgbaAt(swTiled.pixels(), x, y);
            const auto b = readRgbaAt(swPredup.pixels(), x, y);
            const bool close = std::abs(int(a.r) - b.r) <= 1 && std::abs(int(a.g) - b.g) <= 1 &&
                               std::abs(int(a.b) - b.b) <= 1 && std::abs(int(a.a) - b.a) <= 1;
            require(close, "toroidal bilinear tile seam diverged from seamless reference");
        }
    }
}

void testNpotTiledParity(window::Presenter* presenter) {
    AtlasScene s;
    (void)writePoisonSprite(s.sprites, 13, 17);
    const auto tile1x1 = writeNpotTiledSprite(s.sprites, 13, 17, 1, 1);
    (void)writePoisonSprite(s.sprites, 13, 17);
    const auto tile2x2 = writeNpotTiledSprite(s.sprites, 13, 17, 2, 2);
    verifyToroidalBilinearSeam(s.masks, s.sprites, tile1x1, tile2x2);

    Painter painter(s.list);
    painter.drawSpriteEx({8, 8, 91, 85}, tile1x1,
                         {.flags = 0, .tileWidth = 13.0f, .tileHeight = 17.0f});
    painter.drawSpriteEx({112, 10, 132, 82}, tile1x1,
                         {.flags = Bilinear, .tileWidth = 21.5f, .tileHeight = 25.25f});
    painter.drawSpriteEx({96, 114, 116, 68}, tile1x1,
                         {.tint = {245, 250, 255, 240}, .flags = Bilinear,
                          .rotationRadians = 0.37f, .cornerRadius = 14.0f,
                          .tileWidth = 19.0f, .tileHeight = 23.0f});

    std::vector<std::uint8_t> pixels;
    if (presenter) {
        require(presenter->resize(width, height, 1.0f), "NPOT parity resize failed");
        pixels = parityAt(*presenter, s.list, s.masks, s.sprites, width, height);
    } else {
        SoftwareBackend sw;
        require(sw.resize(width, height, FramebufferFormat::RGBA8), "NPOT sw resize failed");
        sw.render(s.list, s.masks, s.sprites, clear);
        pixels.assign(sw.pixels().begin(), sw.pixels().end());
    }
    verifyNoMagentaBleed(pixels);
    verifyExactNearestNpot(pixels, 8, 8, 91, 85);
}

void checkRotatedCardPixels(std::span<const std::uint8_t> pixels) {
    constexpr Rgba8 amber{228, 172, 44, 255};
    constexpr Rgba8 navy{36, 76, 168, 255};
    constexpr Rgba8 green{56, 168, 116, 255};
    constexpr Rgba8 coral{230, 90, 50, 255};
    require(readRgbaAt(pixels, 210, 60) == amber, "clockwise +90 deg top half must move right");
    require(readRgbaAt(pixels, 182, 60) == navy, "clockwise +90 deg bottom half must move left");
    require(readRgbaAt(pixels, 74, 98) == clear, "rotated opaque rect leaked unrotated interior");
    require(readRgbaAt(pixels, 108, 86) == green, "rotated opaque rect clipped top apex");
    require(readRgbaAt(pixels, 42, 44) == coral, "DrawList::append culled rotated corner in clip");
}

void testRotatedPrimsParity(window::Presenter* presenter, Scene& scene) {
    AtlasScene s;
    (void)writePoisonSprite(s.sprites, 16, 16);
    const auto splitCard = writeSplitCardSprite(s.sprites);
    (void)writePoisonSprite(s.sprites, 16, 16);
    const auto glyph = s.masks.allocate(24, 24).value();
    writeMask(s.masks, glyph, 2);

    Painter painter(s.list);
    // Unrotated box [10, 26] x [12, 76] is disjoint from clip [34, 58] x [30, 58],
    // while +90 deg rotated box [-14, 50] x [36, 52] pokes into the clip.
    painter.pushClip({34, 30, 24, 28});
    painter.fillRoundedRectRotated({10, 12, 16, 64}, CornerRadii::uniform(3),
                                   {230, 90, 50, 255}, 1.5707963f);
    painter.popClip();

    painter.drawSpriteEx({176, 32, 40, 56}, splitCard,
                         {.flags = Bilinear, .rotationRadians = 1.5707963f, .cornerRadius = 8.0f});
    painter.fillRoundedRectRotated({72, 96, 72, 72}, CornerRadii::uniform(6),
                                   {56, 168, 116, 255}, 0.7853982f);
    painter.drawShadowRotated({12, 86, 48, 68}, CornerRadii::uniform(9),
                              {3.0f, 5.0f}, 5.5f, {0, 0, 0, 170}, -0.34f);
    painter.drawSpriteEx({12, 86, 48, 68}, splitCard,
                         {.tint = {245, 240, 255, 240}, .flags = Bilinear,
                          .rotationRadians = -0.34f, .cornerRadius = 9.0f});
    painter.drawRoundedRectRotated({166, 114, 68, 52}, {10, 6, 10, 6},
                                   {80, 110, 190, 210}, 2.5f, {250, 210, 90, 255}, 0.48f);
    painter.drawGlyph({120, 16, 28, 28}, glyph, {240, 220, 150, 255}, Bilinear | StemDarkening);
    auto& rotGlyph = const_cast<DrawPrim&>(s.list.prims().back());
    rotGlyph.flags = static_cast<std::uint16_t>(rotGlyph.flags | Rotated);
    rotGlyph.reserved = (std::uint32_t(6270u) << 16u) | 15137u; // ~22.5 deg in Q1.14

    std::vector<std::uint8_t> pixels;
    if (presenter) {
        require(presenter->resize(width, height, 1.0f), "rotated prims parity resize failed");
        pixels = parityAt(*presenter, s.list, s.masks, s.sprites, width, height);
    } else {
        SoftwareBackend sw;
        require(sw.resize(width, height, FramebufferFormat::RGBA8), "rotated sw resize failed");
        sw.render(s.list, s.masks, s.sprites, clear);
        pixels.assign(sw.pixels().begin(), sw.pixels().end());
    }
    (void)scene;
    verifyNoMagentaBleed(pixels);
    checkRotatedCardPixels(pixels);
}

DrawList buildRotatedSweepFrame(AtlasRegion card, AtlasRegion felt, unsigned step) {
    DrawList list;
    Painter painter(list);
    painter.drawSpriteEx({0, 0, float(width), 28.0f}, felt,
                         {.flags = Bilinear, .tileWidth = 17.0f, .tileHeight = 19.0f});
    painter.fillRoundedRectRotated({12, 136, 36, 36}, CornerRadii::uniform(6),
                                   {70, 120, 180, 220}, 0.25f);
    if (step >= 8) return list;
    const unsigned pose = step >= 4 ? step - 1 : step;
    const float x = 18.0f + float(pose) * 26.5f;
    const float y = 20.0f + float(pose) * 13.25f;
    const float angle = -0.75f + float(pose) * 0.31f;
    const RectF box{x, y, 44.0f, 62.0f};
    painter.drawShadowRotated(box, CornerRadii::uniform(8), {3.0f, 4.0f}, 5.0f,
                              {0, 0, 0, 165}, angle);
    painter.drawSpriteEx(box, card,
                         {.flags = Bilinear, .rotationRadians = angle, .cornerRadius = 8.0f});
    painter.drawRoundedRectRotated(box, CornerRadii::uniform(8), {0, 0, 0, 0},
                                   1.5f, {245, 235, 210, 240}, angle);
    return list;
}

void testRotatedDamageSweepSoftware() {
    AtlasScene s;
    const auto felt = writeNpotTiledSprite(s.sprites, 13, 17);
    const auto card = writeSplitCardSprite(s.sprites);
    SoftwareBackend inc, full;
    require(inc.resize(width, height, FramebufferFormat::RGBA8), "sweep inc resize failed");
    require(full.resize(width, height, FramebufferFormat::RGBA8), "sweep full resize failed");
    for (unsigned step = 0; step <= 8; ++step) {
        const auto list = buildRotatedSweepFrame(card, felt, step);
        inc.renderIncremental(list, s.masks, s.sprites, clear);
        if (step == 4) {
            require(inc.damagedRects().empty(), "unchanged rotated frame emitted damage");
        }
        full.render(list, s.masks, s.sprites, clear);
        require(std::ranges::equal(inc.pixels(), full.pixels()),
                "software incremental rotated sweep left damage ghost across 64x64 tiles");
    }
}

void testRotatedDamageSweepGpu(window::Presenter& incremental) {
    require(incremental.resize(width, height, 1.0f), "sweep GPU resize failed");
    AtlasScene s;
    const auto felt = writeNpotTiledSprite(s.sprites, 13, 17);
    const auto card = writeSplitCardSprite(s.sprites);
    auto fresh = gpu::createGpuPresenter(headless(), true);
    require(bool(fresh), "fresh GPU presenter for rotated sweep failed");
    for (unsigned step = 0; step <= 8; ++step) {
        const auto list = buildRotatedSweepFrame(card, felt, step);
        const auto actual = renderGpu(incremental, list, s, clear);
        require(fresh->resize(width + 1, height, 1.0f) && fresh->resize(width, height, 1.0f),
                "fresh GPU presenter reset resize failed");
        const auto expected = renderGpu(*fresh, list, s, clear);
        require(actual == expected, "GPU incremental rotated sweep left damage ghost");
        SoftwareBackend sw;
        require(sw.resize(width, height, FramebufferFormat::RGBA8), "sweep parity sw resize");
        sw.render(list, s.masks, s.sprites, clear);
        compareSize(sw.pixels(), actual, width, height);
    }
}

int hardware(Scene& scene) {
    auto info = gpu::queryGpuInfo();
    if (!info.available) {
        auto fallback = gpu::createPresenter(headless(), window::RendererPolicy::GpuFirst);
        require(!fallback->isGpu(), "unexpected hardware or CPU ICD selected");
        require(fallback->present(scene.list, scene.masks, scene.sprites, clear).ok, "fallback failed");
        std::puts("No supported hardware GPU. Software fallback passed.");
#ifdef NUSKI_VULKAN_PARITY_TEST
        gpu::detail::allowCpuIcdForParity();
        info = gpu::queryGpuInfo();
#endif
        if (!info.available) return 77;
    }
    std::printf("Checking %s\n", info.deviceName.c_str());
#ifdef NUSKI_VULKAN_PARITY_TEST
    testPipelineCache();
#endif
    auto presenter = gpu::createGpuPresenter(headless(), true);
    require(presenter && presenter->isGpu(), "detected GPU failed initialization");
    parityAt(*presenter, scene.list, scene.masks, scene.sprites, width, height);
    scene.textures(64);
    parityAt(*presenter, scene.list, scene.masks, scene.sprites, width, height);

    testMixedSolidRuns(*presenter, scene);
    testRectFillAndClearOptimization(*presenter);
    testDisjointLayer(*presenter);
    testColumns(*presenter);
    testAtlasCopyReuse(*presenter);
    testQuantizedShading(*presenter);
    testIncrementalReadback(*presenter);
    testDistantDamage(*presenter);
    testClippedQuads(presenter.get(), scene);
    auto mixed = buildMixedFilterScene();
    parityAt(*presenter, mixed.list, mixed.masks, mixed.sprites, width, height);
    testThreePageAtlas(*presenter);
    testLargeGlyphAtlas(*presenter);
    testThreePageExactNearest(*presenter);
    testSharedAtlasCoherence();
    testPostPresentAtlasGrowthAndOverwrite();

    auto combined = buildCombinedRectAndGradientScene();
    parityAt(*presenter, combined.list, combined.masks, combined.sprites, width, height);
    testNpotTiledParity(presenter.get());
    testRotatedPrimsParity(presenter.get(), scene);
    testRotatedDamageSweepGpu(*presenter);
    testClipFallbackRecovery(scene);
    testRapidResize(*presenter, scene);
    testButtonChrome(*presenter);
    return 0;
}
} // namespace

int main(int argc, char** argv) {
#ifdef NUSKI_D3D12_PARITY_TEST
    if (argc == 2 && std::string_view(argv[1]) == "--warp") {
        testWarpBlend();
        return 0;
    }
#endif
    Scene scene;
    if (argc == 2 && std::string_view(argv[1]) == "--hybrid") {
        testFrameRing();
        testClippedQuads(nullptr, scene);
        testPresentResultStatus();
        testSubmissionTracking(scene);
        hybrid(window::RendererPolicy::Software, scene);
        hybrid(window::RendererPolicy::HybridAuto, scene);
        testFrameValidation(scene);
        testTrackerCoherence();
        testTrackerOverflow();
        testFramePinRelease();
        hybridFallbackAndMixed(scene);
        hybridRapidResize(scene);
        testHybridSoftwareIncrementalDamage();
        testNpotTiledParity(nullptr);
        testRotatedPrimsParity(nullptr, scene);
        testRotatedDamageSweepSoftware();
        return 0;
    }
    return hardware(scene);
}
