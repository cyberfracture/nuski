// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/agent/audits.h>
#include <nuski/gfx/software_backend.h>
#include <nuski/holo/viewport.h>
#include <nuski/ui/layout.h>

#include <array>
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

    // Wheel zooms camera.
    ctx.dispatch(vp, window::ScrollEvent{160.0f, 100.0f, 0.0f, 1.0f, 0});
    check(vp.orbit.fovScale != fov0);

    // Right-click resets camera.
    ctx.dispatch(vp, window::PointerButtonEvent{160.0f, 100.0f, ui::MouseButton::Right, true, 0});
    check(vp.orbit.yaw == yaw0);
    check(vp.orbit.fovScale == fov0);
}

} // namespace

int main() {
    testSixPaneDualFenceStress();
    testInteractiveOrbitZoomClick();
    std::cout << "test_holo_viewport: ALL PASSED\n";
    return 0;
}
