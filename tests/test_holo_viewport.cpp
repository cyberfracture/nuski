// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/agent/audits.h>
#include <nuski/gfx/software_backend.h>
#include <nuski/holo/viewport.h>
#include <nuski/ui/layout.h>

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <source_location>
#include <vector>

#ifndef NUSKI_TEST_FONT
#define NUSKI_TEST_FONT "tests/fixtures/test_sans.ttf"
#endif

using namespace nuski;
using namespace nuski::holo;

namespace {

void check(bool ok, std::source_location at = std::source_location::current()) {
    if (ok) return;
    std::cerr << at.file_name() << ':' << at.line() << '\n';
    std::abort();
}

void drawPaneScene(HoloFb& fb, const ViewportState& st, unsigned paneIndex, unsigned frame) {
    const float t = static_cast<float>(frame) * 0.08f;
    if (paneIndex % 3u == 0u) {
        renderParametricMesh3D(fb, ParametricMesh::Torus, st.orbit, t, st.palette);
    } else if (paneIndex % 3u == 1u) {
        PlanetDesc planet{};
        planet.banded = true;
        std::array<RingSample, 16> rings{};
        for (std::size_t i = 0; i < rings.size(); ++i) {
            rings[i] = {1.35f + 0.06f * static_cast<float>(i), 0.7f, 0.35f};
        }
        renderPlanetaryRings3D(fb, st.orbit, planet, rings, 1.72f, st.palette);
    } else {
        std::array<float, 64> grid{};
        for (unsigned r = 0; r < 8u; ++r) {
            for (unsigned c = 0; c < 8u; ++c) {
                grid[r * 8u + c] = static_cast<float>(r + c) / 14.0f;
            }
        }
        HeightfieldDesc hf{};
        hf.values = grid.data();
        hf.rows = 8u;
        hf.cols = 8u;
        hf.transectRow = static_cast<int>(frame % 8u);
        renderHeightfield3D(fb, st.orbit, hf, st.palette);
    }
    fb.drawMicroText(6, 6, "PANE " + std::to_string(paneIndex), st.palette.text);
}

std::vector<HoloViewport*> buildSixPaneWall(ui::GridBox& grid, unsigned& frameRef) {
    std::vector<HoloViewport*> panes;
    panes.reserve(6);
    for (unsigned i = 0; i < 6u; ++i) {
        auto& vp = grid.emplace<HoloViewport>([i, &frameRef](HoloFb& fb, const ViewportState& st) {
            drawPaneScene(fb, st, i, frameRef);
        });
        vp.semanticId = "wall/pane_" + std::to_string(i);
        vp.palettePreset = static_cast<PalettePreset>(i % 6u);
        vp.postFx.scanlines = (i == 0u);
        vp.postFx.afterglow = (i == 1u);
        vp.postFx.loupe = (i == 2u);
        panes.push_back(&vp);
    }
    return panes;
}

void pinUsedPages(gfx::SkylineAtlas& atlas, const std::vector<HoloViewport*>& panes,
                  std::uint64_t fence) {
    for (const HoloViewport* vp : panes) {
        if (auto r = vp->lastRegion()) {
            atlas.pinPageForRead(r->page, fence);
        }
    }
}

bool hasNonBgPixels(const gfx::SoftwareBackend& sw, gfx::Rgba8 bg) {
    const auto px = sw.pixels();
    for (std::size_t i = 0; i + 3u < px.size(); i += 4u) {
        if (px[i] != bg.r || px[i + 1] != bg.g || px[i + 2] != bg.b) return true;
    }
    return false;
}

void testSixPaneDualFenceStress() {
    auto font = gfx::FontFace::loadFile(NUSKI_TEST_FONT);
    check(font.has_value());
    ui::UiContext ctx(*font);

    // Seed a static Win98-style icon on static page 0 before streaming begins.
    gfx::Image icon{32, 32, std::vector<std::uint8_t>(32u * 32u * 4u, 220u)};
    auto staticReg = ctx.sprites.get("win98:static_icon", icon);
    check(staticReg.has_value());
    const unsigned staticPage = staticReg->page;
    const std::uint64_t staticEpoch = ctx.sprites.atlas.pageEpoch(staticPage);
    const std::uint64_t staticContentEpoch = ctx.sprites.atlas.pageContentEpoch(staticPage);

    ui::GridBox wall({ui::GridTrack::fr(1.0f), ui::GridTrack::fr(1.0f), ui::GridTrack::fr(1.0f)},
                     {ui::GridTrack::fr(1.0f), ui::GridTrack::fr(1.0f)});
    wall.semanticId = "wall/root";
    unsigned frame = 0;
    auto panes = buildSixPaneWall(wall, frame);

    gfx::DrawList dl;
    gfx::SoftwareBackend sw;
    std::uint64_t prevFence = 0;

    // 48 frames including 24 continuous 1px/frame resize ticks under active dual read-fences.
    for (frame = 1; frame <= 48u; ++frame) {
        for (HoloViewport* vp : panes) vp->invalidate();
        const float w = 640.0f + (frame <= 24u ? static_cast<float>(frame) * 3.0f : 72.0f);
        const float h = 360.0f + (frame <= 24u ? static_cast<float>(frame) * 2.0f : 48.0f);
        ctx.RenderFrame(wall, dl, w, h, 1.0f);
        for (const HoloViewport* vp : panes) {
            check(vp->lastRegion().has_value());
            check(ctx.sprites.atlas.valid(*vp->lastRegion()));
        }
        const std::uint64_t curFence = frame;
        pinUsedPages(ctx.sprites.atlas, panes, curFence);
        if (prevFence != 0u) {
            ctx.sprites.atlas.releaseFrameFence(prevFence);
        }
        prevFence = curFence;
    }
    if (prevFence != 0u) ctx.sprites.atlas.releaseFrameFence(prevFence);

    // Static page must have zero evictions and zero content-epoch invalidations!
    check(ctx.sprites.atlas.valid(*staticReg));
    check(ctx.sprites.atlas.pageEpoch(staticPage) == staticEpoch);
    check(ctx.sprites.atlas.pageContentEpoch(staticPage) == staticContentEpoch);
    check(ctx.sprites.atlas.pageCount() <= 8u);

    sw.resize(712, 408, gfx::FramebufferFormat::RGBA8);
    sw.render(dl, ctx.glyphs.atlas, ctx.sprites.atlas);
    check(hasNonBgPixels(sw, ui::UiContext::rgba(ctx.theme.window)));
}

void testInteractiveOrbitZoomClick() {
    auto font = gfx::FontFace::loadFile(NUSKI_TEST_FONT);
    check(font.has_value());
    ui::UiContext ctx(*font);

    HoloViewport vp([](HoloFb& fb, const ViewportState& st) {
        fb.drawTargetReticle(static_cast<float>(fb.width()) * 0.5f,
                             static_cast<float>(fb.height()) * 0.5f,
                             st.palette.primary, st.palette.accent, 14.0f, true);
    });
    vp.semanticId = "test/vp";
    bool clicked = false;
    vp.onClicked = [&](float nx, float ny, ui::MouseButton) {
        clicked = (nx >= 0.0f && nx <= 1.0f && ny >= 0.0f && ny <= 1.0f);
    };

    gfx::DrawList dl;
    ctx.RenderFrame(vp, dl, 320.0f, 200.0f, 1.0f);
    const float yaw0 = vp.orbit.yaw;
    const float fov0 = vp.orbit.fovScale;

    // Click without drag fires onClicked.
    ctx.dispatch(vp, window::PointerButtonEvent{160.0f, 100.0f, ui::MouseButton::Left, true, 0});
    ctx.dispatch(vp, window::PointerButtonEvent{160.0f, 100.0f, ui::MouseButton::Left, false, 0});
    check(clicked);

    // Drag orbits camera.
    ctx.dispatch(vp, window::PointerButtonEvent{100.0f, 100.0f, ui::MouseButton::Left, true, 0});
    ctx.dispatch(vp, window::PointerMoveEvent{145.0f, 82.0f, 0});
    ctx.dispatch(vp, window::PointerButtonEvent{145.0f, 82.0f, ui::MouseButton::Left, false, 0});
    check(vp.orbit.yaw != yaw0);

    // Wheel up (deltaY < 0) zooms in; wheel down (deltaY > 0) zooms out.
    ctx.dispatch(vp, window::ScrollEvent{160.0f, 100.0f, 0.0f, -48.0f, 0});
    check(vp.orbit.fovScale > fov0);
    const float fovZoomedIn = vp.orbit.fovScale;
    ctx.dispatch(vp, window::ScrollEvent{160.0f, 100.0f, 0.0f, 48.0f, 0});
    check(vp.orbit.fovScale < fovZoomedIn);
    ctx.dispatch(vp, window::ScrollEvent{160.0f, 100.0f, 0.0f, 48.0f, 0});
    check(vp.orbit.fovScale < fov0);

    // Same directional wheel convention in interactive geo mode.
    vp.interactiveGeo = true;
    const double geoZoom0 = vp.geo.zoom;
    ctx.dispatch(vp, window::ScrollEvent{160.0f, 100.0f, 0.0f, -48.0f, 0});
    check(vp.geo.zoom > geoZoom0);
    const double geoZoomIn = vp.geo.zoom;
    ctx.dispatch(vp, window::ScrollEvent{160.0f, 100.0f, 0.0f, 48.0f, 0});
    check(vp.geo.zoom < geoZoomIn);
    ctx.dispatch(vp, window::ScrollEvent{160.0f, 100.0f, 0.0f, 48.0f, 0});
    check(vp.geo.zoom < geoZoom0);
    vp.interactiveGeo = false;

    // Right-click resets camera.
    ctx.dispatch(vp, window::PointerButtonEvent{160.0f, 100.0f, ui::MouseButton::Right, true, 0});
    check(vp.orbit.yaw == yaw0);
    check(vp.orbit.fovScale == fov0);
}

std::size_t countPrims(const gfx::DrawList& dl, gfx::PrimKind kind) noexcept {
    std::size_t n = 0;
    const auto target = static_cast<std::uint8_t>(kind);
    for (const auto& prim : dl.prims()) {
        if (prim.kind == target) ++n;
    }
    return n;
}

const gfx::DrawPrim* findFirstSpritePrim(const gfx::DrawList& dl) noexcept {
    const auto target = static_cast<std::uint8_t>(gfx::PrimKind::SpriteRgba);
    for (const auto& prim : dl.prims()) {
        if (prim.kind == target) return &prim;
    }
    return nullptr;
}

bool primBoxesOverlap(const gfx::DrawPrim& a, const gfx::DrawPrim& b) noexcept {
    return a.x0 < b.x1 && a.x1 > b.x0 && a.y0 < b.y1 && a.y1 > b.y0;
}

void populateSampleAnnotations(HoloFb& fb, AnnotationList& ann) {
    fb.fillBg({255, 255, 255});
    const Color ink{22, 29, 47, 255};
    const Color muted{90, 102, 125, 255};
    const Color accent{36, 87, 181, 255};
    const Color paper{255, 255, 255, 255};

    ann.addRule(16.0f, 24.0f, 304.0f, 24.0f, muted, 0.75f);
    ann.addLeader(40.0f, 120.0f, 92.0f, 84.0f, accent, 0.85f, false);
    ann.addLeader(200.0f, 140.0f, 260.0f, 90.0f, muted, 0.85f, true);

    ann.addMarker(40.0f, 120.0f, 3.0f, AnnotationMarker::HollowCircle, ink, paper);
    ann.addMarker(92.0f, 84.0f, 2.8f, AnnotationMarker::SolidDot, paper, accent);
    ann.addMarker(150.0f, 110.0f, 3.5f, AnnotationMarker::Diamond, ink, paper);
    ann.addMarker(200.0f, 140.0f, 4.0f, AnnotationMarker::Crosshair, accent, paper);
    ann.addMarker(260.0f, 90.0f, 3.0f, AnnotationMarker::Square, ink, paper);

    ann.addLabel(16.0f, 8.0f, "24.5\xc2\xb0" "C", ink, 10.5f, AnnotationAlign::Left,
                 static_cast<std::uint8_t>(AnnotBold | AnnotHalo), paper, 0.0f, 0);
    ann.addLabel(160.0f, 8.0f, "12.3 \xc2\xb5m", accent, 10.0f, AnnotationAlign::Center,
                 AnnotPill, paper, 0.0f, 1);
    ann.addLabel(304.0f, 8.0f, "\xe2\x88\x92" "4.2 dB", muted, 10.0f, AnnotationAlign::Right,
                 static_cast<std::uint8_t>(AnnotClip | AnnotMono), paper, 72.0f, 1);
}

void testAnnotatedOverlayAndCachedRetention() {
    auto font = gfx::FontFace::loadFile(NUSKI_TEST_FONT);
    check(font.has_value());
    ui::UiContext ctx(*font);

    HoloViewport vp;
    vp.semanticId = "test/annotated";
    unsigned renderCalls = 0;
    vp.onRenderAnnotated = [&](HoloFb& fb, AnnotationList& ann, const ViewportState&) {
        ++renderCalls;
        populateSampleAnnotations(fb, ann);
    };

    gfx::DrawList dl1;
    ctx.RenderFrame(vp, dl1, 320.0f, 200.0f, 1.0f);
    check(renderCalls == 1u);
    check(vp.uploadCount() == 1u);
    check(!vp.annotations().empty());
    check(vp.annotations().labels.size() == 3u);
    check(vp.annotations().leaders.size() == 2u);
    check(vp.annotations().rules.size() == 1u);
    check(vp.annotations().markers.size() == 5u);
    check(vp.annotations().textOf(vp.annotations().labels[0]) == "24.5\xc2\xb0" "C");
    check(vp.annotations().textOf(vp.annotations().labels[1]) == "12.3 \xc2\xb5m");
    check(vp.annotations().textOf(vp.annotations().labels[2]) == "\xe2\x88\x92" "4.2 dB");

    const std::size_t glyphs1 = countPrims(dl1, gfx::PrimKind::GlyphMask);
    const std::size_t capsules1 = countPrims(dl1, gfx::PrimKind::Capsule);
    check(glyphs1 > 0u);
    check(capsules1 > 0u);

    // Paint a second time without invalidate(): cached frame must retain & replay annotations.
    gfx::DrawList dl2;
    ctx.RenderFrame(vp, dl2, 320.0f, 200.0f, 1.0f);
    check(renderCalls == 1u);
    check(vp.uploadCount() == 1u);
    check(vp.annotations().labels.size() == 3u);
    check(vp.annotations().textOf(vp.annotations().labels[0]) == "24.5\xc2\xb0" "C");
    check(countPrims(dl2, gfx::PrimKind::GlyphMask) == glyphs1);
    check(countPrims(dl2, gfx::PrimKind::Capsule) == capsules1);

    gfx::SoftwareBackend sw;
    sw.resize(320, 200, gfx::FramebufferFormat::RGBA8);
    sw.render(dl2, ctx.glyphs.atlas, ctx.sprites.atlas);
    check(hasNonBgPixels(sw, {255, 255, 255, 255}));

    // Invalidation clears & rebuilds annotations cleanly without duplication or capacity loss.
    const std::size_t arenaCapBefore = vp.annotations().textArena.capacity();
    vp.invalidate();
    gfx::DrawList dl3;
    ctx.RenderFrame(vp, dl3, 320.0f, 200.0f, 1.0f);
    check(renderCalls == 2u);
    check(vp.annotations().labels.size() == 3u);
    check(vp.annotations().textArena.capacity() >= arenaCapBefore);
}

void verifyNonOverlappingPills(const gfx::DrawList& dl, gfx::RectF bounds) {
    std::vector<gfx::DrawPrim> pills;
    for (const auto& prim : dl.prims()) {
        if (prim.kind == static_cast<std::uint8_t>(gfx::PrimKind::RoundedRect)) {
            pills.push_back(prim);
        }
    }
    check(pills.size() >= 4u);
    check(pills.size() < 10u);
    // Priority-0 label is placed first into preferred NE slot (right and above center).
    check(pills[0].x0 > 160.0f && pills[0].y1 < 100.0f);
    for (std::size_t i = 0; i < pills.size(); ++i) {
        check(pills[i].x0 >= bounds.x && pills[i].y0 >= bounds.y);
        check(pills[i].x1 <= bounds.right() && pills[i].y1 <= bounds.bottom());
        for (std::size_t j = i + 1u; j < pills.size(); ++j) {
            check(!primBoxesOverlap(pills[i], pills[j]));
        }
    }
}

void testImhofAnchoredCollisionPlacement() {
    auto font = gfx::FontFace::loadFile(NUSKI_TEST_FONT);
    check(font.has_value());
    ui::UiContext ctx(*font);

    AnnotationList list;
    const Color ink{20, 26, 40, 255};
    const Color paper{255, 255, 255, 255};
    // Insert lower-priority label first to verify priority-0 sorting wins NE slot.
    list.addAnchoredLabel(160.0f, 100.0f, "PK-LOW", ink, paper, 10.0f, 2, 6.0f, AnnotPill);
    list.addAnchoredLabel(160.0f, 100.0f, "PK-TOP", ink, paper, 10.0f, 0, 6.0f, AnnotPill);
    for (unsigned i = 0; i < 8u; ++i) {
        list.addAnchoredLabel(160.0f, 100.0f, "PK-" + std::to_string(i), ink, paper,
                              10.0f, 1, 6.0f, AnnotPill);
    }

    const gfx::RectF bounds{0.0f, 0.0f, 320.0f, 200.0f};
    gfx::DrawList dl;
    gfx::Painter painter(dl);
    renderAnnotations(painter, ctx, list, bounds, 320u, 200u);

    verifyNonOverlappingPills(dl, bounds);
    check(countPrims(dl, gfx::PrimKind::Capsule) >= 3u);

    // Corner anchor in an offset viewport must map & stay strictly inside viewportBounds.
    const gfx::RectF offsetBounds{40.0f, 30.0f, 320.0f, 200.0f};
    AnnotationList cornerList;
    cornerList.addAnchoredLabel(314.0f, 194.0f, "EDGE", ink, paper, 10.0f, 0, 6.0f, AnnotPill);
    gfx::DrawList cornerDl;
    gfx::Painter cornerPainter(cornerDl);
    renderAnnotations(cornerPainter, ctx, cornerList, offsetBounds, 320u, 200u);
    check(countPrims(cornerDl, gfx::PrimKind::RoundedRect) == 1u);
    for (const auto& prim : cornerDl.prims()) {
        if (prim.kind == static_cast<std::uint8_t>(gfx::PrimKind::RoundedRect)) {
            check(prim.x0 >= offsetBounds.x && prim.y0 >= offsetBounds.y &&
                  prim.x1 <= offsetBounds.right() && prim.y1 <= offsetBounds.bottom());
        }
    }
}

void testCrispNearestWhenNative() {
    auto font = gfx::FontFace::loadFile(NUSKI_TEST_FONT);
    check(font.has_value());
    ui::UiContext ctx(*font);

    HoloViewport vp;
    vp.semanticId = "test/crisp";
    vp.onRenderAnnotated = [](HoloFb& fb, AnnotationList&, const ViewportState&) {
        fb.fillBg({255, 255, 255});
    };

    // 1:1 native match at scale 1.0 selects nearest filter (Bilinear flag clear).
    gfx::DrawList dlNative1x;
    ctx.RenderFrame(vp, dlNative1x, 320.0f, 200.0f, 1.0f);
    const auto* sp1 = findFirstSpritePrim(dlNative1x);
    check(sp1 != nullptr);
    check((sp1->flags & gfx::Bilinear) == 0u);

    // 1:1 native match at HiDPI scale 2.0 also selects nearest filter.
    gfx::DrawList dlNative2x;
    ctx.RenderFrame(vp, dlNative2x, 320.0f, 200.0f, 2.0f);
    const auto* sp2 = findFirstSpritePrim(dlNative2x);
    check(sp2 != nullptr);
    check((sp2->flags & gfx::Bilinear) == 0u);

    // Opting out restores bilinear filtering when bilinearFilter is true.
    vp.crispNearestWhenNative = false;
    gfx::DrawList dlOptOut;
    ctx.RenderFrame(vp, dlOptOut, 320.0f, 200.0f, 1.0f);
    const auto* sp3 = findFirstSpritePrim(dlOptOut);
    check(sp3 != nullptr);
    check((sp3->flags & gfx::Bilinear) != 0u);

    // Stretched viewport wider than HoloFb::kMaxWidth falls back to bilinear.
    vp.crispNearestWhenNative = true;
    gfx::DrawList dlStretched;
    ctx.RenderFrame(vp, dlStretched, 1600.0f, 200.0f, 1.0f);
    const auto* sp4 = findFirstSpritePrim(dlStretched);
    check(sp4 != nullptr);
    check(vp.framebuffer().width() == HoloFb::kMaxWidth);
    check((sp4->flags & gfx::Bilinear) != 0u);
}

void testDoubleClickNativeFallbackAndNoDrag() {
    auto font = gfx::FontFace::loadFile(NUSKI_TEST_FONT);
    check(font.has_value());
    ui::UiContext ctx(*font);

    HoloViewport vp([](HoloFb& fb, const ViewportState&) { fb.fillBg({24, 32, 40}); });
    vp.semanticId = "test/dblclick";
    unsigned clickCount = 0;
    unsigned dblClickCount = 0;
    float lastNx = -1.0f;
    float lastNy = -1.0f;
    ui::MouseButton lastBtn = ui::MouseButton::Right;
    vp.onClicked = [&](float, float, ui::MouseButton) { ++clickCount; };
    vp.onDoubleClicked = [&](float nx, float ny, ui::MouseButton btn) {
        ++dblClickCount;
        lastNx = nx;
        lastNy = ny;
        lastBtn = btn;
    };

    gfx::DrawList dl;
    ctx.RenderFrame(vp, dl, 320.0f, 200.0f, 1.0f);
    const float yaw0 = vp.orbit.yaw;

    // Native clickCount == 2 fires onDoubleClicked without starting a drag or firing onClicked.
    ctx.dispatch(vp, window::PointerButtonEvent{160.0f, 100.0f, ui::MouseButton::Left, true, 0, 2});
    ctx.dispatch(vp, window::PointerMoveEvent{210.0f, 120.0f, 0});
    ctx.dispatch(vp, window::PointerButtonEvent{210.0f, 120.0f, ui::MouseButton::Left, false, 0, 2});
    check(dblClickCount == 1u);
    check(clickCount == 0u);
    check(vp.orbit.yaw == yaw0);
    check(std::fabs(lastNx - 0.5f) < 0.01f && std::fabs(lastNy - 0.5f) < 0.01f);
    check(lastBtn == ui::MouseButton::Left);

    // Rapid two-click fallback (clickCount == 1 twice within 380ms & 6px) fires onDoubleClicked.
    ctx.dispatch(vp, window::PointerButtonEvent{80.0f, 50.0f, ui::MouseButton::Left, true, 0, 1});
    ctx.dispatch(vp, window::PointerButtonEvent{80.0f, 50.0f, ui::MouseButton::Left, false, 0, 1});
    check(clickCount == 1u);
    check(dblClickCount == 1u);
    ctx.dispatch(vp, window::PointerButtonEvent{83.0f, 52.0f, ui::MouseButton::Left, true, 0, 1});
    ctx.dispatch(vp, window::PointerButtonEvent{83.0f, 52.0f, ui::MouseButton::Left, false, 0, 1});
    check(clickCount == 1u);
    check(dblClickCount == 2u);

    // A drag (past 3px threshold, within 6px dblclick slop) does not trigger a double-click.
    ctx.dispatch(vp, window::PointerButtonEvent{200.0f, 140.0f, ui::MouseButton::Left, true, 0, 1});
    ctx.dispatch(vp, window::PointerMoveEvent{204.0f, 140.0f, 0});
    ctx.dispatch(vp, window::PointerButtonEvent{204.0f, 140.0f, ui::MouseButton::Left, false, 0, 1});
    ctx.dispatch(vp, window::PointerButtonEvent{204.0f, 140.0f, ui::MouseButton::Left, true, 0, 1});
    ctx.dispatch(vp, window::PointerButtonEvent{204.0f, 140.0f, ui::MouseButton::Left, false, 0, 1});
    check(dblClickCount == 2u);
    check(clickCount == 2u);
}

void testHoverOverlayZeroUpload() {
    auto font = gfx::FontFace::loadFile(NUSKI_TEST_FONT);
    check(font.has_value());
    ui::UiContext ctx(*font);

    HoloViewport vp;
    vp.semanticId = "test/hover";
    unsigned renderCalls = 0;
    unsigned overlayCalls = 0;
    float lastHoverX = -1.0f;
    float lastHoverY = -1.0f;
    vp.onRenderAnnotated = [&](HoloFb& fb, AnnotationList&, const ViewportState&) {
        ++renderCalls;
        fb.fillBg({255, 255, 255});
    };
    vp.onHoverOverlay = [&](gfx::Painter&, ui::UiContext&, const ViewportState& st, gfx::RectF b) {
        ++overlayCalls;
        lastHoverX = st.hoverX;
        lastHoverY = st.hoverY;
        check(st.hoverInside);
        check(st.fbWidth == 320u && st.fbHeight == 200u);
        check(b.width == 320.0f && b.height == 200.0f);
    };

    gfx::DrawList dl;
    ctx.RenderFrame(vp, dl, 320.0f, 200.0f, 1.0f);
    check(renderCalls == 1u);
    check(vp.uploadCount() == 1u);
    check(overlayCalls == 0u);

    ctx.dispatch(vp, window::PointerMoveEvent{120.0f, 75.0f, 0});
    ctx.RenderFrame(vp, dl, 320.0f, 200.0f, 1.0f);
    check(overlayCalls == 1u);
    check(renderCalls == 1u);
    check(vp.uploadCount() == 1u);
    check(std::fabs(lastHoverX - 120.0f) < 0.01f && std::fabs(lastHoverY - 75.0f) < 0.01f);

    ctx.dispatch(vp, window::PointerMoveEvent{210.0f, 140.0f, 0});
    ctx.RenderFrame(vp, dl, 320.0f, 200.0f, 1.0f);
    check(overlayCalls == 2u);
    check(renderCalls == 1u);
    check(vp.uploadCount() == 1u);
    check(std::fabs(lastHoverX - 210.0f) < 0.01f && std::fabs(lastHoverY - 140.0f) < 0.01f);

    ctx.dispatch(vp, window::PointerMoveEvent{400.0f, 300.0f, 0});
    ctx.RenderFrame(vp, dl, 320.0f, 200.0f, 1.0f);
    check(overlayCalls == 2u);
    check(renderCalls == 1u);
    check(vp.uploadCount() == 1u);
}

void testPrepareRenderCommitsWithoutDoubleRender() {
    auto font = gfx::FontFace::loadFile(NUSKI_TEST_FONT);
    check(font.has_value());
    ui::UiContext ctx(*font);

    HoloViewport vp;
    vp.semanticId = "test/prepare";
    unsigned renderCalls = 0;
    vp.onRenderAnnotated = [&](HoloFb& fb, AnnotationList&, const ViewportState&) {
        ++renderCalls;
        fb.fillBg({30, 48, 64});
    };

    vp.bounds = {0.0f, 0.0f, 320.0f, 200.0f};
    check(vp.needsPrepare(1.0f));
    vp.prepareRender(1.0f);
    check(renderCalls == 1u);
    check(vp.uploadCount() == 0u);
    check(!vp.needsPrepare(1.0f));

    gfx::DrawList dl;
    ctx.RenderFrame(vp, dl, 320.0f, 200.0f, 1.0f);
    check(renderCalls == 1u);
    check(vp.uploadCount() == 1u);
    check(vp.lastRegion().has_value());
    check(ctx.sprites.atlas.valid(*vp.lastRegion()));

    // Subsequent invalidation + prepareRender + paint increments each counter by exactly 1.
    vp.invalidate();
    check(vp.needsPrepare(1.0f));
    vp.prepareRender(1.0f);
    check(renderCalls == 2u);
    check(vp.uploadCount() == 1u);
    ctx.RenderFrame(vp, dl, 320.0f, 200.0f, 1.0f);
    check(renderCalls == 2u);
    check(vp.uploadCount() == 2u);
}

} // namespace

int main() {
    testSixPaneDualFenceStress();
    testInteractiveOrbitZoomClick();
    testAnnotatedOverlayAndCachedRetention();
    testImhofAnchoredCollisionPlacement();
    testCrispNearestWhenNative();
    testDoubleClickNativeFallbackAndNoDrag();
    testHoverOverlayZeroUpload();
    testPrepareRenderCommitsWithoutDoubleRender();
    std::cout << "test_holo_viewport: ALL PASSED\n";
    return 0;
}
