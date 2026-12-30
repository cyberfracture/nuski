// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/core/theme.h>
#include <nuski/holo/drafting.h>
#include <nuski/holo/drafting_3d.h>
#include <nuski/holo/geo.h>
#include <nuski/holo/mesh3d.h>
#include <nuski/holo/postfx.h>
#include <nuski/holo/stage25d.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

using namespace nuski::holo;

namespace {

void require(bool cond, const char* msg) {
    if (!cond) {
        throw std::runtime_error(msg);
    }
}

bool near(float a, float b, float eps = 1e-3f) noexcept {
    return std::fabs(a - b) <= eps;
}

std::size_t countChangedPixels(const HoloFb& fb, Rgb8 bg) noexcept {
    const auto px = fb.pixels();
    std::size_t count = 0u;
    for (std::size_t i = 0; i + 3u < px.size(); i += 4u) {
        if (px[i] != bg.r || px[i + 1u] != bg.g || px[i + 2u] != bg.b) {
            ++count;
        }
    }
    return count;
}

std::size_t countPixelDiffs(const HoloFb& a, const HoloFb& b) noexcept {
    const auto pa = a.pixels();
    const auto pb = b.pixels();
    const std::size_t n = std::min(pa.size(), pb.size());
    std::size_t diffs = 0u;
    for (std::size_t i = 0; i + 3u < n; i += 4u) {
        if (pa[i] != pb[i] || pa[i + 1u] != pb[i + 1u] || pa[i + 2u] != pb[i + 2u]) {
            ++diffs;
        }
    }
    return diffs;
}

void testVec3AndOrbitCamera() {
    const Vec3 a{1.0f, 2.0f, 3.0f};
    const Vec3 b{-2.0f, 4.0f, 1.0f};
    require(add(a, b) == Vec3{-1.0f, 6.0f, 4.0f}, "Vec3 add mismatch");
    require(sub(a, b) == Vec3{3.0f, -2.0f, 2.0f}, "Vec3 sub mismatch");
    require(near(dot(a, b), 9.0f), "Vec3 dot mismatch");
    require(cross(Vec3{1.0f, 0.0f, 0.0f}, Vec3{0.0f, 1.0f, 0.0f}) == Vec3{0.0f, 0.0f, 1.0f},
            "Vec3 cross mismatch");
    require(near(length(normalized(a)), 1.0f), "Vec3 normalized length mismatch");
    require(normalized(Vec3{0.0f, 0.0f, 0.0f}) == Vec3{0.0f, 0.0f, 0.0f}, "Vec3 zero norm");

    OrbitCamera cam{};
    cam.orbitDrag(40.0f, 20.0f);
    require(cam.yaw > 0.55f && cam.pitch > 0.42f, "orbitDrag failed to update angles");
    cam.orbitDrag(0.0f, 5000.0f);
    require(cam.pitch <= 1.421f, "orbitDrag pitch failed to clamp");
    cam.zoomBy(1.5f);
    require(near(cam.fovScale, 1.5f), "zoomBy failed");
    cam.zoomBy(-2.0f);
    require(near(cam.fovScale, 1.5f), "zoomBy should ignore non-positive factor");
    cam.reset();
    require(near(cam.yaw, 0.55f) && near(cam.pitch, 0.42f) && near(cam.fovScale, 1.0f),
            "OrbitCamera reset failed");
}

void testOrthoCam25AndCage() {
    OrbitCamera orbit{};
    const OrthoCam25 cam = OrthoCam25::fromOrbit(orbit, 320.0f, 240.0f);
    const ProjectedPt origin = cam.project(Vec3{0.0f, 0.0f, 0.0f});
    require(origin.visible, "origin should be visible");
    require(near(origin.sx, 160.0f, 0.5f) && near(origin.sy, 120.0f, 0.5f),
            "origin should project to viewport center");
    require(cam.depthFade(1.0f, -1.0f, 1.0f) > cam.depthFade(-1.0f, -1.0f, 1.0f),
            "depthFade should increase with nearer depth");

    const HoloPalette pal = holoPalette(PalettePreset::MintCRT);
    HoloFb fb;
    fb.resizeFillBg(320u, 240u, pal.bg);
    drawCage3D(fb, cam, Vec3{1.0f, 0.6f, 1.0f}, pal.grid, pal.primary);
    require(countChangedPixels(fb, pal.bg) > 200u, "drawCage3D drew too few pixels");
}

std::vector<float> makeVolcanoField(unsigned rows, unsigned cols) {
    std::vector<float> vals(static_cast<std::size_t>(rows) * cols, 0.0f);
    for (unsigned r = 0u; r < rows; ++r) {
        const float v = (static_cast<float>(r) / static_cast<float>(rows - 1u)) * 2.0f - 1.0f;
        for (unsigned c = 0u; c < cols; ++c) {
            const float u = (static_cast<float>(c) / static_cast<float>(cols - 1u)) * 2.0f - 1.0f;
            const float d2 = u * u + v * v;
            const float dome = std::exp(-d2 * 3.2f);
            const float caldera = 0.25f * std::exp(-d2 * 28.0f);
            vals[static_cast<std::size_t>(r) * cols + c] = std::max(0.0f, dome - caldera);
        }
    }
    return vals;
}

void testHeightfield3D() {
    const HoloPalette pal = holoPalette(PalettePreset::AmberCRT);
    const std::vector<float> vals = makeVolcanoField(32u, 32u);
    OrbitCamera cam{};
    HeightfieldDesc baseDesc{};
    baseDesc.values = vals.data();
    baseDesc.rows = 32u;
    baseDesc.cols = 32u;
    baseDesc.minVal = 0.0f;
    baseDesc.maxVal = 1.0f;
    baseDesc.ramp = ColorRamp::Hypsometric;

    HoloFb fbNoLaser;
    fbNoLaser.resizeFillBg(320u, 240u, pal.bg);
    renderHeightfield3D(fbNoLaser, cam, baseDesc, pal);
    require(countChangedPixels(fbNoLaser, pal.bg) > 3000u, "heightfield rendered too few pixels");

    HeightfieldDesc laserDesc = baseDesc;
    laserDesc.transectRow = 16;
    laserDesc.transectCol = 16;
    HoloFb fbLaser;
    fbLaser.resizeFillBg(320u, 240u, pal.bg);
    renderHeightfield3D(fbLaser, cam, laserDesc, pal);
    require(countPixelDiffs(fbNoLaser, fbLaser) > 80u, "transect laser & reticle not visible");
}

void testStage25D() {
    const HoloPalette pal = holoPalette(PalettePreset::ArcticBlue);
    std::array<float, 48> s0{};
    std::array<float, 48> s1{};
    std::array<float, 48> s2{};
    for (std::size_t i = 0; i < s0.size(); ++i) {
        const float x = static_cast<float>(i) * 0.25f;
        s0[i] = std::sin(x) + 1.5f;
        s1[i] = std::cos(x * 1.4f) * 20.0f + 50.0f;
        s2[i] = 0.4f * std::sin(x * 0.7f) + 0.6f * std::cos(x * 2.1f);
    }
    const std::array<StageSeries, 3> lanes{{
        {"ALPHA", s0, pal.primary},
        {"BETA", s1, pal.secondary},
        {"GAMMA", s2, pal.warn},
    }};
    HoloFb fb;
    fb.resizeFillBg(360u, 240u, pal.bg);
    renderStage25D(fb, OrbitCamera{}, lanes, pal);
    require(countChangedPixels(fb, pal.bg) > 2500u, "renderStage25D drew too few pixels");
}

void testParametricMeshes() {
    const HoloPalette pal = holoPalette(PalettePreset::MintCRT);
    const std::array<ParametricMesh, 8> allMeshes{{
        ParametricMesh::Trefoil,
        ParametricMesh::Torus,
        ParametricMesh::Mobius,
        ParametricMesh::Klein,
        ParametricMesh::Hyperboloid,
        ParametricMesh::HarmonicSphere,
        ParametricMesh::Lorenz,
        ParametricMesh::DoubleHelix,
    }};
    OrbitCamera cam{};
    HoloFb fb;
    for (ParametricMesh m : allMeshes) {
        fb.resizeFillBg(280u, 220u, pal.bg);
        renderParametricMesh3D(fb, m, cam, 1.25f, pal);
        require(countChangedPixels(fb, pal.bg) > 400u, "ParametricMesh produced insufficient pixels");
    }
}

void testIndexedMesh() {
    const HoloPalette pal = holoPalette(PalettePreset::Ultraviolet);
    const std::array<Vec3, 6> verts{{
        {0.0f, 1.0f, 0.0f},  {1.0f, 0.0f, 0.0f},  {0.0f, 0.0f, 1.0f},
        {-1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f}, {0.0f, -1.0f, 0.0f},
    }};
    const std::array<std::uint32_t, 24> indices{{
        0, 1, 2, 0, 2, 3, 0, 3, 4, 0, 4, 1,
        5, 2, 1, 5, 3, 2, 5, 4, 3, 5, 1, 4,
    }};
    HoloFb fb;
    fb.resizeFillBg(260u, 220u, pal.bg);
    renderIndexedMesh3D(fb, verts, indices, OrbitCamera{}, pal.secondary, pal.primary, 0.30f);
    require(countChangedPixels(fb, pal.bg) > 400u, "renderIndexedMesh3D drew too few pixels");
}

void testPlanetsAndRings() {
    const HoloPalette pal = holoPalette(PalettePreset::MintCRT);
    OrbitCamera cam{};
    HoloFb fbMoon;
    fbMoon.resizeFillBg(280u, 240u, pal.bg);
    PlanetDesc moon{};
    moon.craters = true;
    moon.radiusScale = 0.36f;
    renderPlanetSphere3D(fbMoon, cam, moon, pal);
    require(countChangedPixels(fbMoon, pal.bg) > 4000u, "cratered planet drew too few pixels");

    PlanetDesc saturn{};
    saturn.banded = true;
    saturn.radiusScale = 0.22f;
    saturn.baseColor = Rgb8{170, 150, 115};
    saturn.bandColor = Rgb8{220, 200, 160};
    saturn.axialTiltRad = 0.14f;
    std::vector<RingSample> rings;
    rings.reserve(64u);
    for (unsigned i = 0u; i < 64u; ++i) {
        const float r = 1.24f + 1.10f * (static_cast<float>(i) / 63.0f);
        const bool cassini = (r > 1.94f && r < 2.03f);
        const float tau = cassini ? 0.04f : 1.45f;
        const float tr = cassini ? 0.94f : 0.22f;
        rings.push_back(RingSample{r, tau, tr});
    }
    HoloFb fbSaturn;
    fbSaturn.resizeFillBg(320u, 240u, pal.bg);
    renderPlanetaryRings3D(fbSaturn, cam, saturn, rings, 1.85f, pal);
    require(countChangedPixels(fbSaturn, pal.bg) > 3500u, "planetary rings drew too few pixels");
}

void testGeoProjectionRoundTrip(GeoProjection proj, float lat, float lon) {
    GeoCamera cam{};
    cam.proj = proj;
    cam.centerLat = (proj == GeoProjection::PolarNorth) ? 80.0
                  : ((proj == GeoProjection::PolarSouth) ? -80.0 : 18.0);
    cam.centerLon = -20.0;
    cam.zoom = 1.25;
    float sx = 0.0f;
    float sy = 0.0f;
    float depth = 0.0f;
    require(projectGeo(cam, lat, lon, 640.0f, 360.0f, sx, sy, &depth),
            "projectGeo should succeed for front point");
    float rLat = 0.0f;
    float rLon = 0.0f;
    require(unprojectGeo(cam, sx, sy, 640.0f, 360.0f, rLat, rLon),
            "unprojectGeo should succeed for projected point");
    require(near(rLat, lat, 0.05f), "round-trip latitude mismatch");
    const float lonDiff = std::fabs(std::remainder(rLon - lon, 360.0f));
    require(lonDiff < 0.05f, "round-trip longitude mismatch");
}

void testAllGeoProjections() {
    const std::array<GeoProjection, 6> projs{{
        GeoProjection::Equirectangular,
        GeoProjection::Mercator,
        GeoProjection::OrthographicGlobe,
        GeoProjection::PolarNorth,
        GeoProjection::PolarSouth,
        GeoProjection::Mollweide,
    }};
    for (GeoProjection p : projs) {
        require(geoProjectionName(p) != nullptr && geoProjectionName(p)[0] != '\0',
                "geoProjectionName should be non-empty");
        const float testLat = (p == GeoProjection::PolarSouth) ? -55.0f : 35.0f;
        testGeoProjectionRoundTrip(p, testLat, -10.0f);
    }

    GeoCamera ortho{};
    ortho.proj = GeoProjection::OrthographicGlobe;
    ortho.centerLat = 0.0;
    ortho.centerLon = 0.0;
    float sx = 0.0f;
    float sy = 0.0f;
    float depth = 0.0f;
    require(!projectGeo(ortho, 0.0f, 180.0f, 400.0f, 300.0f, sx, sy, &depth),
            "OrthographicGlobe must cull back hemisphere");
    require(depth < 0.0f, "back hemisphere depth should be negative");

    ortho.orbitDrag(30.0f, -15.0f, 400.0f);
    ortho.zoomBy(2.0f);
    require(ortho.zoom > 1.5 && std::fabs(ortho.centerLon) > 1.0, "GeoCamera drag/zoom failed");
    ortho.reset();
    require(near(static_cast<float>(ortho.centerLat), 18.0f) &&
                near(static_cast<float>(ortho.centerLon), -20.0f) &&
                near(static_cast<float>(ortho.zoom), 1.0f),
            "GeoCamera reset failed");
}

void testAntimeridianClipping() {
    const HoloPalette pal = holoPalette(PalettePreset::Win98Teal);
    const std::array<GeoPoint, 2> seamPts{{
        GeoPoint{10.0f, 175.0f},
        GeoPoint{10.0f, -175.0f},
    }};
    const std::array<GeoPolyline, 1> coasts{{makeGeoPolyline(seamPts)}};
    GeoCamera cam{};
    cam.proj = GeoProjection::Equirectangular;
    cam.centerLat = 0.0;
    cam.centerLon = 0.0;
    cam.zoom = 1.0;

    HoloFb fb;
    fb.resizeFillBg(360u, 180u, pal.bg);
    renderGeoBackdrop(fb, cam, coasts, {}, {}, 0.0, 0.0, pal, false);
    // Check an interior pixel between meridians (x=165, y=80 -> lon=-15, lat=10)
    // to confirm no spurious antimeridian line crossed the center of the map.
    const auto px = fb.pixels();
    const std::size_t off = (static_cast<std::size_t>(80u) * 360u + 165u) * 4u;
    require(px[off] == pal.bg.r && px[off + 1u] == pal.bg.g && px[off + 2u] == pal.bg.b,
            "antimeridian seam line leaked across center of Equirectangular map");
}

void testAllBackdropsAndDegenerateGuards() {
    const HoloPalette lightPal = holoPalette(PalettePreset::LabPaper);
    const std::array<GeoProjection, 6> projs{{
        GeoProjection::Equirectangular,
        GeoProjection::Mercator,
        GeoProjection::OrthographicGlobe,
        GeoProjection::PolarNorth,
        GeoProjection::PolarSouth,
        GeoProjection::Mollweide,
    }};
    HoloFb fb;
    for (GeoProjection p : projs) {
        GeoCamera cam{};
        cam.proj = p;
        fb.resizeFillBg(180u, 120u, lightPal.bg);
        renderGeoBackdrop(fb, cam, {}, {}, {}, 15.0, -30.0, lightPal, true);
        require(countChangedPixels(fb, lightPal.bg) > 100u, "backdrop projection drew too little");
    }

    HoloFb emptyFb;
    const OrbitCamera cam{};
    drawCage3D(emptyFb, OrthoCam25::fromOrbit(cam, 100.0f, 100.0f), Vec3{1.0f, 1.0f, 1.0f},
               lightPal.grid, lightPal.dim);
    renderHeightfield3D(emptyFb, cam, HeightfieldDesc{}, lightPal);
    renderStage25D(emptyFb, cam, {}, lightPal);
    renderParametricMesh3D(emptyFb, ParametricMesh::Trefoil, cam, 0.0f, lightPal);
    renderIndexedMesh3D(emptyFb, {}, {}, cam, lightPal.secondary, lightPal.primary);
    renderPlanetSphere3D(emptyFb, cam, PlanetDesc{}, lightPal);
    renderPlanetaryRings3D(emptyFb, cam, PlanetDesc{}, {}, 1.5f, lightPal);
    renderGeoBackdrop(emptyFb, GeoCamera{}, {}, {}, {}, 0.0, 0.0, lightPal, true);
    drawGreatCircle(emptyFb, GeoCamera{}, 0.0f, 0.0f, 10.0f, 10.0f, lightPal.primary);
    drawRadarSweep(emptyFb, 10.0f, 10.0f, 5.0f, 0.0f, lightPal.primary);
    drawGeoHeatGrid(emptyFb, GeoCamera{}, nullptr, 0u, 0u, ColorRamp::Thermal);

    // Extreme off-screen pan / zoom bounds must never trigger float-to-unsigned UB.
    HoloFb offFb;
    offFb.resizeFillBg(128u, 96u, lightPal.bg);
    OrbitCamera farNeg{};
    farNeg.panX = -1.0e6f;
    farNeg.panY = -1.0e6f;
    renderPlanetSphere3D(offFb, farNeg, PlanetDesc{}, lightPal);
    renderParametricMesh3D(offFb, ParametricMesh::Torus, farNeg, 1.0e12f, lightPal);
    const std::vector<float> tinyField = makeVolcanoField(8u, 8u);
    HeightfieldDesc hf{};
    hf.values = tinyField.data();
    hf.rows = 8u;
    hf.cols = 8u;
    renderHeightfield3D(offFb, farNeg, hf, lightPal);
    OrbitCamera farPos{};
    farPos.panX = 1.0e6f;
    farPos.panY = 1.0e6f;
    renderPlanetSphere3D(offFb, farPos, PlanetDesc{}, lightPal);
    renderHeightfield3D(offFb, farPos, hf, lightPal);
    GeoCamera megaZoom{};
    megaZoom.proj = GeoProjection::OrthographicGlobe;
    megaZoom.zoom = 24.0;
    renderGeoBackdrop(offFb, megaZoom, {}, {}, {}, 0.0, 0.0, lightPal, false);
}

void testGeoBackdropGreatCircleRadarAndHeat() {
    const HoloPalette pal = holoPalette(PalettePreset::MintCRT);
    const std::array<GeoPoint, 5> coastPts{{
        {35.0f, -10.0f}, {42.0f, 0.0f}, {48.0f, 10.0f}, {40.0f, 20.0f}, {32.0f, 12.0f},
    }};
    const std::array<GeoPoint, 3> borderPts{{
        {42.0f, 0.0f}, {45.0f, 5.0f}, {44.0f, 12.0f},
    }};
    const std::array<GeoPoint, 3> platePts{{
        {0.0f, -30.0f}, {20.0f, -25.0f}, {40.0f, -20.0f},
    }};
    const GeoPolyline coastPoly = makeGeoPolyline(coastPts);
    require(coastPoly.coneCosRad > 0.8f, "small polyline bounding cone should be tight");
    const std::array<GeoPolyline, 1> coasts{{coastPoly}};
    const std::array<GeoPolyline, 1> borders{{makeGeoPolyline(borderPts)}};
    const std::array<GeoPolyline, 1> plates{{makeGeoPolyline(platePts)}};

    GeoCamera cam{};
    cam.proj = GeoProjection::OrthographicGlobe;
    HoloFb fb;
    fb.resizeFillBg(320u, 240u, pal.bg);
    renderGeoBackdrop(fb, cam, coasts, borders, plates, 12.0, -35.0, pal, true);
    require(countChangedPixels(fb, pal.bg) > 5000u, "renderGeoBackdrop drew too few pixels");

    HoloFb fbArc;
    fbArc.resizeFillBg(320u, 240u, pal.bg);
    drawGreatCircle(fbArc, cam, 37.77f, -122.42f, 51.51f, -0.13f, pal.warn, 0.9f, true);
    require(countChangedPixels(fbArc, pal.bg) > 40u, "drawGreatCircle drew too few pixels");

    HoloFb fbRadar;
    fbRadar.resizeFillBg(200u, 200u, pal.bg);
    drawRadarSweep(fbRadar, 100.0f, 100.0f, 70.0f, 0.8f, pal.primary);
    require(countChangedPixels(fbRadar, pal.bg) > 200u, "drawRadarSweep drew too few pixels");

    std::vector<float> heat(18u * 36u, 0.0f);
    for (unsigned r = 0u; r < 18u; ++r) {
        for (unsigned c = 0u; c < 36u; ++c) {
            heat[static_cast<std::size_t>(r) * 36u + c] =
                static_cast<float>(r + c) / 54.0f;
        }
    }
    HoloFb fbHeat;
    fbHeat.resizeFillBg(240u, 160u, pal.bg);
    cam.proj = GeoProjection::Mollweide;
    drawGeoHeatGrid(fbHeat, cam, heat.data(), 18u, 36u, ColorRamp::Thermal, 0.7f);
    require(countChangedPixels(fbHeat, pal.bg) > 3000u, "drawGeoHeatGrid drew too few pixels");
}

Rgb8 pxRgbAt(const HoloFb& fb, unsigned x, unsigned y) noexcept {
    const auto px = fb.pixels();
    const std::size_t off = (static_cast<std::size_t>(y) * fb.width() + x) * 4u;
    return Rgb8{px[off], px[off + 1u], px[off + 2u]};
}

int pxSumAt(const HoloFb& fb, unsigned x, unsigned y) noexcept {
    const auto px = fb.pixels();
    const std::size_t off = (static_cast<std::size_t>(y) * fb.width() + x) * 4u;
    return static_cast<int>(px[off]) + px[off + 1u] + px[off + 2u];
}

void verifyPaperPlate(const HoloFb& fb, std::size_t minDarkInkPx) {
    const auto px = fb.pixels();
    const std::size_t totalPx = static_cast<std::size_t>(fb.width()) * fb.height();
    std::size_t lightPx = 0u;
    std::size_t darkInkPx = 0u;
    for (std::size_t i = 0; i + 3u < px.size(); i += 4u) {
        require(px[i + 3u] == 255u, "drafting framebuffer pixel alpha must stay 255");
        const int sum = static_cast<int>(px[i]) + px[i + 1u] + px[i + 2u];
        if (sum >= 540) {
            ++lightPx;
        }
        if (sum <= 450) {
            ++darkInkPx;
        }
    }
    require(lightPx * 100u > totalPx * 55u, "drafting plate must remain predominantly light paper");
    require(darkInkPx >= minDarkInkPx, "drafting plate rendered insufficient dark ink strokes");
}

void testDraftingHeightfieldAndRidge() {
    const DraftingPalette pal = draftingPaletteFromTheme(nuski::themeTokens(nuski::Theme::Daylight));
    const std::vector<float> vals = makeVolcanoField(36u, 36u);
    OrbitCamera cam{};
    HeightfieldDesc desc{};
    desc.values = vals.data();
    desc.rows = 36u;
    desc.cols = 36u;
    desc.minVal = 0.0f;
    desc.maxVal = 1.0f;

    HoloFb fbBase;
    fbBase.resizeFillBg(320u, 240u, pal.paper);
    renderHeightfieldDrafting3D(fbBase, cam, desc, pal);
    verifyPaperPlate(fbBase, 250u);

    HeightfieldDesc trDesc = desc;
    trDesc.transectRow = 18;
    trDesc.transectCol = 18;
    HoloFb fbTr;
    fbTr.resizeFillBg(320u, 240u, pal.paper);
    renderHeightfieldDrafting3D(fbTr, cam, trDesc, pal);
    verifyPaperPlate(fbTr, 300u);
    require(countPixelDiffs(fbBase, fbTr) > 80u, "drafting heightfield transect profile missing");

    HoloFb fbRidge;
    fbRidge.resizeFillBg(320u, 240u, pal.paper);
    renderRidgeRelief3D(fbRidge, cam, trDesc, pal);
    verifyPaperPlate(fbRidge, 300u);

    cam.yaw = 2.65f;
    fbRidge.resizeFillBg(320u, 240u, pal.paper);
    renderRidgeRelief3D(fbRidge, cam, desc, pal);
    verifyPaperPlate(fbRidge, 250u);
}

void testDraftingMeshesAndStage() {
    const DraftingPalette pal = draftingPaletteBlueprint();
    const std::array<ParametricMesh, 8> allMeshes{{
        ParametricMesh::Trefoil,        ParametricMesh::Torus,
        ParametricMesh::Mobius,         ParametricMesh::Klein,
        ParametricMesh::Hyperboloid,    ParametricMesh::HarmonicSphere,
        ParametricMesh::Lorenz,         ParametricMesh::DoubleHelix,
    }};
    HoloFb fb;
    OrbitCamera cam{};
    for (ParametricMesh m : allMeshes) {
        fb.resizeFillBg(280u, 220u, pal.paper);
        renderMeshDrafting3D(fb, m, cam, 1.1f, pal);
        verifyPaperPlate(fb, 120u);
    }

    const std::array<Vec3, 6> verts{{
        {0.0f, 1.0f, 0.0f},  {1.0f, 0.0f, 0.0f},  {0.0f, 0.0f, 1.0f},
        {-1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f}, {0.0f, -1.0f, 0.0f},
    }};
    const std::array<std::uint32_t, 24> indices{{
        0, 1, 2, 0, 2, 3, 0, 3, 4, 0, 4, 1,
        5, 2, 1, 5, 3, 2, 5, 4, 3, 5, 1, 4,
    }};
    fb.resizeFillBg(260u, 220u, pal.paper);
    renderIndexedMeshDrafting3D(fb, verts, indices, cam, pal, pal.accent);
    verifyPaperPlate(fb, 100u);

    std::array<float, 40> y0{};
    std::array<float, 40> y1{};
    for (std::size_t i = 0; i < y0.size(); ++i) {
        y0[i] = std::sin(static_cast<float>(i) * 0.22f) + 1.2f;
        y1[i] = std::cos(static_cast<float>(i) * 0.31f) * 10.0f + 20.0f;
    }
    const std::array<StageSeries, 2> lanes{{{"A", y0, pal.seriesInks[0]}, {"B", y1, pal.seriesInks[1]}}};
    fb.resizeFillBg(320u, 220u, pal.paper);
    renderStageDrafting25D(fb, cam, lanes, pal);
    verifyPaperPlate(fb, 200u);
}

void testDraftingPlanetsAndRings() {
    const DraftingPalette pal = draftingPaletteIndiaInk();
    OrbitCamera cam{};
    PlanetDesc moon{};
    moon.craters = true;
    moon.radiusScale = 0.34f;
    HoloFb fbPlanet;
    fbPlanet.resizeFillBg(280u, 220u, pal.paper);
    renderPlanetDrafting3D(fbPlanet, cam, moon, pal);
    verifyPaperPlate(fbPlanet, 180u);
    require(pxSumAt(fbPlanet, 4u, 4u) == pxSumAt(fbPlanet, 275u, 215u) &&
                pxSumAt(fbPlanet, 4u, 4u) > 740,
            "planet drafting plate must keep white paper corners without dark starfield");

    PlanetDesc saturn{};
    saturn.banded = true;
    saturn.radiusScale = 0.20f;
    saturn.axialTiltRad = 0.16f;
    std::vector<RingSample> rings;
    for (unsigned i = 0u; i < 60u; ++i) {
        const float r = 1.25f + 1.05f * (static_cast<float>(i) / 59.0f);
        const bool gap = (r > 1.88f && r < 1.98f);
        rings.push_back(RingSample{r, gap ? 0.03f : 1.40f, gap ? 0.96f : 0.22f});
    }
    HoloFb fbNoLaser;
    fbNoLaser.resizeFillBg(320u, 240u, pal.paper);
    renderRingsDrafting3D(fbNoLaser, cam, saturn, rings, 0.0f, pal);
    verifyPaperPlate(fbNoLaser, 300u);

    HoloFb fbLaser;
    fbLaser.resizeFillBg(320u, 240u, pal.paper);
    renderRingsDrafting3D(fbLaser, cam, saturn, rings, 1.82f, pal);
    verifyPaperPlate(fbLaser, 320u);
    require(countPixelDiffs(fbNoLaser, fbLaser) > 60u, "occultation laser & marker not rendered");
}

void testDraftingGeoAndContours() {
    const DraftingPalette pal = draftingPaletteFromTheme(nuski::themeTokens(nuski::Theme::Daylight));
    const std::array<GeoPoint, 4> coastPts{{{35.0f, -10.0f}, {44.0f, 2.0f}, {47.0f, 14.0f}, {36.0f, 18.0f}}};
    const std::array<GeoPoint, 3> borderPts{{{42.0f, 0.0f}, {45.0f, 6.0f}, {44.0f, 12.0f}}};
    const std::array<GeoPoint, 3> platePts{{{5.0f, -28.0f}, {22.0f, -24.0f}, {38.0f, -18.0f}}};
    const std::array<GeoPolyline, 1> coasts{{makeGeoPolyline(coastPts)}};
    const std::array<GeoPolyline, 1> borders{{makeGeoPolyline(borderPts)}};
    const std::array<GeoPolyline, 1> plates{{makeGeoPolyline(platePts)}};
    const std::array<GeoProjection, 6> projs{{
        GeoProjection::Equirectangular,   GeoProjection::Mercator,
        GeoProjection::OrthographicGlobe, GeoProjection::PolarNorth,
        GeoProjection::PolarSouth,        GeoProjection::Mollweide,
    }};
    HoloFb fb;
    for (GeoProjection p : projs) {
        GeoCamera cam{};
        cam.proj = p;
        fb.resizeFillBg(240u, 160u, pal.paper);
        renderGeoDraftingBackdrop(fb, cam, coasts, borders, plates, 15.0, -35.0, pal, true, true);
        verifyPaperPlate(fb, 80u);
    }

    GeoCamera globe{};
    globe.proj = GeoProjection::OrthographicGlobe;
    fb.resizeFillBg(260u, 200u, pal.paper);
    drawGreatCirclePen(fb, globe, 37.77f, -122.42f, 51.51f, -0.13f, pal.accent, PenNib::Medium,
                       DashPattern::dashShort(), 0.92f);
    verifyPaperPlate(fb, 40u);

    fb.resizeFillBg(200u, 200u, pal.paper);
    drawRadarSweepPen(fb, 100.0f, 100.0f, 72.0f, 0.75f, pal);
    verifyPaperPlate(fb, 100u);

    std::vector<float> grid(24u * 48u, 0.35f);
    for (unsigned r = 0u; r < 24u; ++r) {
        for (unsigned c = 0u; c < 48u; ++c) {
            const float la = 0.5f - static_cast<float>(r) / 23.0f;
            const float lo = 0.5f - static_cast<float>(c) / 47.0f;
            grid[static_cast<std::size_t>(r) * 48u + c] =
                0.35f + 0.65f * std::exp(-(la * la + lo * lo) * 8.0f);
        }
    }
    grid[12u * 48u + 20u] = 0.0f; // Interior minimum ensures limb cells carry non-zero value > min
    const std::array<float, 3> levels{0.55f, 0.72f, 0.88f};
    fb.resizeFillBg(260u, 200u, pal.paper);
    drawGeoContours(fb, globe, grid.data(), 24u, 48u, levels, pal, true);
    verifyPaperPlate(fb, 60u);
    // Globe center=(130,100), radius=88 -> pixels (219,100) and (41,100) are 1px outside limb.
    require(pxRgbAt(fb, 219u, 100u) == pal.paper && pxRgbAt(fb, 41u, 100u) == pal.paper,
            "drawGeoContours bled wash 1px outside OrthographicGlobe limb");
}

void testDraftingAntimeridianAndLoupe() {
    const DraftingPalette pal = draftingPaletteFromTheme(nuski::themeTokens(nuski::Theme::Daylight));
    const std::array<GeoPoint, 2> seamPts{{{10.0f, 175.0f}, {10.0f, -175.0f}}};
    const std::array<GeoPolyline, 1> coasts{{makeGeoPolyline(seamPts)}};
    GeoCamera eq{};
    eq.proj = GeoProjection::Equirectangular;
    eq.centerLat = 0.0;
    eq.centerLon = 0.0;
    HoloFb fbMap;
    fbMap.resizeFillBg(360u, 180u, pal.paper);
    renderGeoDraftingBackdrop(fbMap, eq, coasts, {}, {}, 0.0, 0.0, pal, false, false);
    require(pxSumAt(fbMap, 165u, 80u) > 650,
            "antimeridian seam leaked across Equirectangular drafting map");

    HoloFb fbLoupe;
    const Rgb8 white{255, 255, 255};
    fbLoupe.resizeFillBg(200u, 160u, white);
    penLineAA(fbLoupe, 20.0f, 20.0f, 60.0f, 40.0f, pal.ink, PenNib::Medium, 1.0f);
    applyLoupe(fbLoupe, 100.0f, 80.0f, pal.ink, white, 2.5f);
    verifyPaperPlate(fbLoupe, 60u);
    // Crosshair arms at (100, 70) and (110, 80) sit over pure #FFFFFF paper and must be crisp dark ink.
    require(pxSumAt(fbLoupe, 100u, 70u) < 280 && pxSumAt(fbLoupe, 110u, 80u) < 280,
            "light-paper applyLoupe crosshair was not dark ink on #FFFFFF paper");
    // Loupe radius = clamp(min(200, 160) / 5, 16, 86) = 32 -> outer rim at x=132, inner paper sep at x=131.
    require(pxSumAt(fbLoupe, 132u, 80u) < 300, "light-paper applyLoupe outer ink rim missing");
    require(pxSumAt(fbLoupe, 131u, 80u) > 600, "light-paper applyLoupe inner paper separator missing");

    HoloFb emptyFb;
    renderHeightfieldDrafting3D(emptyFb, OrbitCamera{}, HeightfieldDesc{}, pal);
    renderRidgeRelief3D(emptyFb, OrbitCamera{}, HeightfieldDesc{}, pal);
    renderMeshDrafting3D(emptyFb, ParametricMesh::Torus, OrbitCamera{}, 0.0f, pal);
    renderIndexedMeshDrafting3D(emptyFb, {}, {}, OrbitCamera{}, pal, pal.accent);
    renderStageDrafting25D(emptyFb, OrbitCamera{}, {}, pal);
    renderPlanetDrafting3D(emptyFb, OrbitCamera{}, PlanetDesc{}, pal);
    renderRingsDrafting3D(emptyFb, OrbitCamera{}, PlanetDesc{}, {}, 1.5f, pal);
    renderGeoDraftingBackdrop(emptyFb, GeoCamera{}, {}, {}, {}, 0.0, 0.0, pal);
    drawGreatCirclePen(emptyFb, GeoCamera{}, 0.0f, 0.0f, 10.0f, 10.0f, pal.ink);
    drawRadarSweepPen(emptyFb, 10.0f, 10.0f, 5.0f, 0.0f, pal);
    drawGeoContours(emptyFb, GeoCamera{}, nullptr, 0u, 0u, {}, pal);
}

int rgbMaxDelta(Rgb8 a, Rgb8 b) noexcept {
    return std::max({std::abs(static_cast<int>(a.r) - b.r),
                     std::abs(static_cast<int>(a.g) - b.g),
                     std::abs(static_cast<int>(a.b) - b.b)});
}

void testPolarHemisphereAcceptReject() {
    GeoCamera north{};
    north.proj = GeoProjection::PolarNorth;
    north.centerLat = 90.0;
    north.centerLon = 0.0;
    north.zoom = 1.0;
    float x = 0.0f, y = 0.0f, d = 0.0f;
    const float scale = std::min(400.0f, 300.0f) * 0.44f;
    require(projectGeo(north, 35.0f, 0.0f, 400.0f, 300.0f, x, y, &d),
            "PolarNorth should accept +35N");
    require(near(std::hypot(x - 200.0f, y - 150.0f) / scale, 55.0f / 90.0f, 1e-3f),
            "PolarNorth +35N rho mismatch");
    require(!projectGeo(north, -10.0f, 0.0f, 400.0f, 300.0f, x, y, &d),
            "PolarNorth must reject southern hemisphere");

    GeoCamera south{};
    south.proj = GeoProjection::PolarSouth;
    south.centerLat = -90.0;
    south.centerLon = 0.0;
    south.zoom = 1.0;
    require(projectGeo(south, -55.0f, 0.0f, 400.0f, 300.0f, x, y, &d),
            "PolarSouth should accept -55S");
    require(near(std::hypot(x - 200.0f, y - 150.0f) / scale, 35.0f / 90.0f, 1e-3f),
            "PolarSouth -55S rho mismatch");
    require(!projectGeo(south, 10.0f, 0.0f, 400.0f, 300.0f, x, y, &d),
            "PolarSouth must reject northern hemisphere");

    float rLat = 0.0f, rLon = 0.0f;
    require(!unprojectGeo(north, 200.0f + scale * 1.05f, 150.0f, 400.0f, 300.0f, rLat, rLon),
            "unprojectPolar must reject rho > 1");
    require(unprojectGeo(north, 200.0f, 150.0f + scale, 400.0f, 300.0f, rLat, rLon),
            "unprojectPolar should accept equator rim");
    require(near(rLat, 0.0f, 0.05f), "PolarNorth rim must unproject to lat=0");
}

void probeLandOceanProjection(GeoProjection proj, double cLat, double cLon,
                              float landLat, float landLon, float lakeLat, float lakeLon,
                              float oceanLat, float oceanLon, const DraftingPalette& pal) {
    const std::array<GeoPoint, 5> landPts{{
        {landLat - 18.0f, landLon - 18.0f}, {landLat - 18.0f, landLon + 18.0f},
        {landLat + 18.0f, landLon + 18.0f}, {landLat + 18.0f, landLon - 18.0f},
        {landLat - 18.0f, landLon - 18.0f},
    }};
    const std::array<GeoPoint, 5> lakePts{{
        {lakeLat - 5.0f, lakeLon - 5.0f}, {lakeLat - 5.0f, lakeLon + 5.0f},
        {lakeLat + 5.0f, lakeLon + 5.0f}, {lakeLat + 5.0f, lakeLon - 5.0f},
        {lakeLat - 5.0f, lakeLon - 5.0f},
    }};
    const std::array<GeoPolyline, 2> coasts{{makeGeoPolyline(landPts), makeGeoPolyline(lakePts)}};
    GeoCamera cam{};
    cam.proj = proj;
    cam.centerLat = cLat;
    cam.centerLon = cLon;
    cam.zoom = 1.0;
    HoloFb fb;
    fb.resizeFillBg(360u, 220u, pal.paper);
    renderGeoDraftingBackdrop(fb, cam, coasts, {}, {}, 0.0, 0.0, pal, false, false);
    float lx = 0.0f, ly = 0.0f, kx = 0.0f, ky = 0.0f, ox = 0.0f, oy = 0.0f;
    require(projectGeo(cam, landLat + 10.0f, landLon, 360.0f, 220.0f, lx, ly), "land probe proj");
    require(projectGeo(cam, lakeLat, lakeLon, 360.0f, 220.0f, kx, ky), "lake probe proj");
    require(projectGeo(cam, oceanLat, oceanLon, 360.0f, 220.0f, ox, oy), "ocean probe proj");
    const Rgb8 landPx = pxRgbAt(fb, static_cast<unsigned>(lx), static_cast<unsigned>(ly));
    const Rgb8 lakePx = pxRgbAt(fb, static_cast<unsigned>(kx), static_cast<unsigned>(ky));
    const Rgb8 oceanPx = pxRgbAt(fb, static_cast<unsigned>(ox), static_cast<unsigned>(oy));
    require(landPx == pal.paper, "closed land interior must fill with crisp paper");
    require(rgbMaxDelta(landPx, oceanPx) >= 8, "ocean/land RGB delta must be >= 8");
    require(lakePx == oceanPx, "even-odd lake hole must stay ocean");
}

void testLandOceanAcrossProjections() {
    const DraftingPalette india = draftingPaletteIndiaInk();
    probeLandOceanProjection(GeoProjection::Equirectangular, 0.0, 0.0, 35.0f, 0.0f, 35.0f, 0.0f, -35.0f, 0.0f, india);
    probeLandOceanProjection(GeoProjection::Mercator, 0.0, 0.0, 35.0f, 0.0f, 35.0f, 0.0f, -35.0f, 0.0f, india);
    probeLandOceanProjection(GeoProjection::OrthographicGlobe, 35.0, 0.0, 35.0f, 0.0f, 35.0f, 0.0f, 0.0f, 25.0f, india);
    probeLandOceanProjection(GeoProjection::PolarNorth, 90.0, 0.0, 45.0f, 0.0f, 45.0f, 0.0f, 20.0f, 90.0f, india);
    probeLandOceanProjection(GeoProjection::PolarSouth, -90.0, 0.0, -45.0f, 0.0f, -45.0f, 0.0f, -20.0f, 90.0f, india);

    const std::array<GeoPoint, 5> antPts{{
        {-72.0f, 180.0f}, {-72.0f, 60.0f}, {-72.0f, -60.0f}, {-72.0f, -180.0f}, {-72.0f, 180.0f},
    }};
    const std::array<GeoPolyline, 1> ant{{makeGeoPolyline(antPts)}};
    for (GeoProjection proj : {GeoProjection::Equirectangular, GeoProjection::Mercator, GeoProjection::PolarSouth}) {
        GeoCamera cam{};
        cam.proj = proj;
        cam.centerLat = (proj == GeoProjection::PolarSouth) ? -90.0 : 0.0;
        cam.centerLon = 0.0;
        HoloFb fb;
        fb.resizeFillBg(360u, 220u, india.paper);
        renderGeoDraftingBackdrop(fb, cam, ant, {}, {}, 0.0, 0.0, india, false, false);
        float px = 0.0f, py = 0.0f;
        const float probeLat = (proj == GeoProjection::Mercator) ? -80.0f : -84.0f;
        require(projectGeo(cam, probeLat, 10.0f, 360.0f, 220.0f, px, py), "antarctica probe proj");
        require(pxRgbAt(fb, static_cast<unsigned>(px), static_cast<unsigned>(py)) == india.paper,
                "Antarctica interior must fill cleanly with paper");
    }
}

void verifyZeroPixelsOutsideDisc(const HoloFb& fb, float cx, float cy, float radius,
                                 Rgb8 bg, const char* msg) {
    for (unsigned y = 0u; y < fb.height(); ++y) {
        const float dy = static_cast<float>(y) + 0.5f - cy;
        for (unsigned x = 0u; x < fb.width(); ++x) {
            const float dx = static_cast<float>(x) + 0.5f - cx;
            if (dx * dx + dy * dy > (radius + 0.5f) * (radius + 0.5f)) {
                require(pxRgbAt(fb, x, y) == bg, msg);
            }
        }
    }
}

void testSlerpAndSphereClippedGeoHelpers() {
    float lat = 0.0f, lon = 0.0f;
    require(slerpGeoPoint(0.0f, 0.0f, 0.0f, 90.0f, 0.5f, lat, lon), "slerp equatorial");
    require(near(lat, 0.0f, 0.05f) && near(lon, 45.0f, 0.05f), "slerp eq midpoint mismatch");
    require(slerpGeoPoint(0.0f, 0.0f, 90.0f, 0.0f, 0.5f, lat, lon), "slerp meridian");
    require(near(lat, 45.0f, 0.05f), "slerp meridian midpoint mismatch");
    require(!slerpGeoPoint(std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f, 0.0f, 0.5f, lat, lon),
            "slerp must reject NaN");

    const DraftingPalette pal = draftingPaletteFromTheme(nuski::themeTokens(nuski::Theme::Daylight));
    GeoCamera cam{};
    cam.proj = GeoProjection::OrthographicGlobe;
    cam.centerLat = 0.0;
    cam.centerLon = 0.0;
    float cx = 0.0f, cy = 0.0f, rad = 0.0f;
    require(orthoGlobeDisc(cam, 260.0f, 200.0f, cx, cy, rad), "orthoGlobeDisc should succeed");
    require(!orthoGlobeDisc(GeoCamera{GeoProjection::Mercator}, 260.0f, 200.0f, cx, cy, rad),
            "orthoGlobeDisc must reject non-ortho");

    HoloFb fb;
    fb.resizeFillBg(260u, 200u, pal.paper);
    drawGeoRadarSweepPen(fb, cam, 0.0f, 78.0f, 26.0f, 0.4f, pal);
    require(countChangedPixels(fb, pal.paper) > 120u, "near-limb radar sweep drew too little");
    verifyZeroPixelsOutsideDisc(fb, cx, cy, rad, pal.paper,
                                "drawGeoRadarSweepPen bled outside globe limb");

    fb.resizeFillBg(260u, 200u, pal.paper);
    drawGeoRangeCirclePen(fb, cam, 0.0f, 82.0f, 22.0f, pal.accent, PenNib::Medium);
    require(countChangedPixels(fb, pal.paper) > 40u, "near-limb range circle drew too little");
    verifyZeroPixelsOutsideDisc(fb, cx, cy, rad, pal.paper,
                                "drawGeoRangeCirclePen bled outside globe limb");

    fb.resizeFillBg(260u, 200u, pal.paper);
    drawGreatCircleCorridorPen(fb, cam, 0.0f, 0.0f, 0.0f, 175.0f, pal.accent, PenNib::Medium);
    require(countChangedPixels(fb, pal.paper) == 0u, "antipodal corridor must be culled");
    drawGreatCircleCorridorPen(fb, cam, 10.0f, 160.0f, 10.0f, 175.0f, pal.accent, PenNib::Medium);
    require(countChangedPixels(fb, pal.paper) == 0u, "back-hemisphere corridor must be culled");
    drawGreatCircleCorridorPen(fb, cam, 10.0f, -20.0f, 25.0f, 25.0f, pal.accent, PenNib::Medium,
                               DashPattern::solid(), 0.90f, true);
    require(countChangedPixels(fb, pal.paper) > 80u, "visible corridor with arrowhead drew too little");
    verifyZeroPixelsOutsideDisc(fb, cx, cy, rad, pal.paper,
                                "drawGreatCircleCorridorPen bled outside globe limb");
}

void verifyTrefoilMargins(unsigned w, unsigned h, const DraftingPalette& pal) {
    HoloFb fb;
    fb.resizeFillBg(w, h, pal.paper);
    renderMeshDrafting3D(fb, ParametricMesh::Trefoil, OrbitCamera{}, 0.0f, pal);
    const unsigned minDim = std::min(w, h);
    const unsigned margin = static_cast<unsigned>(std::floor(0.055f * static_cast<float>(minDim)));
    for (unsigned y = 0u; y < margin; ++y) {
        for (unsigned x = 0u; x < w; ++x) {
            require(pxRgbAt(fb, x, y) == pal.paper, "Trefoil clipped top margin");
            require(pxRgbAt(fb, x, h - 1u - y) == pal.paper, "Trefoil clipped bottom margin");
        }
    }
    for (unsigned x = 0u; x < margin; ++x) {
        for (unsigned y = 0u; y < h; ++y) {
            require(pxRgbAt(fb, x, y) == pal.paper, "Trefoil clipped left margin");
            require(pxRgbAt(fb, w - 1u - x, y) == pal.paper, "Trefoil clipped right margin");
        }
    }
}

void testTrefoilAutoFitMargins() {
    const DraftingPalette pal = draftingPaletteBlueprint();
    verifyTrefoilMargins(280u, 220u, pal);
    verifyTrefoilMargins(220u, 280u, pal);
}

float discLandFraction(const HoloFb& fb, float cx, float cy, float radius, Rgb8 land) noexcept {
    const float r2 = radius * radius;
    std::size_t inside = 0u;
    std::size_t landPx = 0u;
    for (unsigned y = 0u; y < fb.height(); ++y) {
        const float dy = static_cast<float>(y) + 0.5f - cy;
        for (unsigned x = 0u; x < fb.width(); ++x) {
            const float dx = static_cast<float>(x) + 0.5f - cx;
            if (dx * dx + dy * dy <= r2) {
                ++inside;
                if (pxRgbAt(fb, x, y) == land) {
                    ++landPx;
                }
            }
        }
    }
    return inside > 0u ? static_cast<float>(landPx) / static_cast<float>(inside) : 0.0f;
}

void testOrthoAndPolarLimbRejoinSweep() {
    const DraftingPalette pal = draftingPaletteFromTheme(nuski::themeTokens(nuski::Theme::Daylight));
    // Simple concave multi-peninsula ring (triggers 4+ horizon crossings when grazing the limb)
    // paired with a polar-cap ring wrapping -180..+180 around the South Pole.
    const std::vector<GeoPoint> multiLobe{{
        {59.0f, -6.0f},  {56.0f, -1.0f},  {57.5f, 1.5f},   {54.5f, 0.5f},
        {55.5f, 3.0f},   {52.5f, 1.5f},   {53.0f, 4.0f},   {49.5f, 2.0f},
        {49.5f, -5.0f},  {52.0f, -4.0f},  {53.5f, -6.5f},  {56.0f, -5.0f},
        {59.0f, -6.0f},
    }};
    std::vector<GeoPoint> polarCap;
    for (int lon = -180; lon <= 180; lon += 10) {
        const float lat = -71.0f + (((lon / 10) & 1) ? 4.5f : -3.0f);
        polarCap.push_back(GeoPoint{lat, static_cast<float>(lon)});
    }
    const std::array<GeoPolyline, 2> rings{{
        makeGeoPolyline(multiLobe),
        makeGeoPolyline(polarCap),
    }};

    HoloFb fb;
    fb.resizeNoClear(180u, 180u);
    const std::array<double, 5> lats{{-60.0, -20.0, 0.0, 20.0, 60.0}};
    for (double lat : lats) {
        for (int lon = -180; lon < 180; lon += 5) {
            GeoCamera cam{};
            cam.proj = GeoProjection::OrthographicGlobe;
            cam.centerLat = lat;
            cam.centerLon = static_cast<double>(lon);
            cam.zoom = 1.0;
            fb.fillBg(pal.paper);
            renderGeoDraftingBackdrop(fb, cam, rings, {}, {}, 0.0, 0.0, pal, false, false, 1.0f);
            const float lf = discLandFraction(fb, 90.0f, 90.0f, 72.0f, pal.paper);
            require(lf < 0.40f, "OrthographicGlobe limb rejoin inverted ocean to land color");
        }
    }

    // Verify PolarNorth and PolarSouth with an equator-crossing multi-lobe ring.
    const std::vector<GeoPoint> eqComb{{
        {14.0f, -25.0f}, {14.0f, 25.0f},  {-12.0f, 20.0f}, {6.0f, 12.0f},
        {-10.0f, 4.0f},  {6.0f, -4.0f},   {-12.0f, -14.0f},{14.0f, -25.0f},
    }};
    const std::array<GeoPolyline, 1> eqRings{{makeGeoPolyline(eqComb)}};
    for (GeoProjection proj : {GeoProjection::PolarNorth, GeoProjection::PolarSouth}) {
        for (int lon = -180; lon < 180; lon += 30) {
            GeoCamera cam{};
            cam.proj = proj;
            cam.centerLon = static_cast<double>(lon);
            cam.zoom = 1.0;
            fb.fillBg(pal.paper);
            renderGeoDraftingBackdrop(fb, cam, eqRings, {}, {}, 0.0, 0.0, pal, false, false, 1.0f);
            const float lf = discLandFraction(fb, 90.0f, 90.0f, 72.0f, pal.paper);
            require(lf < 0.40f, "Polar projection limb rejoin inverted ocean to land color");
        }
    }

    // Verify open coastline chains split at the +/-180 antimeridian stitch and fill interior land.
    const std::vector<GeoPoint> halfA{{
        {10.0f, 160.0f}, {30.0f, 160.0f}, {30.0f, 180.0f},
    }};
    const std::vector<GeoPoint> halfB{{
        {30.0f, -180.0f}, {30.0f, -170.0f}, {10.0f, -170.0f}, {10.0f, -180.0f},
    }};
    const std::vector<GeoPoint> halfC{{
        {10.0f, 180.0f}, {10.0f, 160.0f},
    }};
    const std::array<GeoPolyline, 3> splitCont{{
        makeGeoPolyline(halfA),
        makeGeoPolyline(halfB),
        makeGeoPolyline(halfC),
    }};
    GeoCamera camSplit{GeoProjection::OrthographicGlobe, 20.0, 175.0, 1.0};
    fb.fillBg(pal.paper);
    renderGeoDraftingBackdrop(fb, camSplit, splitCont, {}, {}, 0.0, 0.0, pal, false, false, 1.0f);
    float sx = 0.0f, sy = 0.0f;
    require(projectGeo(camSplit, 20.0f, 175.0f, 180.0f, 180.0f, sx, sy), "split continent center");
    require(pxRgbAt(fb, static_cast<unsigned>(sx), static_cast<unsigned>(sy)) == pal.paper,
            "stitched antimeridian continent interior must fill as land");

    // Verify renderPlanetDrafting3D responds to both yaw and pitch rotation.
    PlanetDesc pDesc{};
    pDesc.radiusScale = 0.38f;
    pDesc.craters = true;
    OrbitCamera pBase{};
    HoloFb fbP0, fbPYaw, fbPPitch;
    fbP0.resizeFillBg(180u, 180u, pal.paper);
    fbPYaw.resizeFillBg(180u, 180u, pal.paper);
    fbPPitch.resizeFillBg(180u, 180u, pal.paper);
    renderPlanetDrafting3D(fbP0, pBase, pDesc, pal, 1.0f);
    OrbitCamera pYaw = pBase;
    pYaw.orbitDrag(60.0f, 0.0f);
    renderPlanetDrafting3D(fbPYaw, pYaw, pDesc, pal, 1.0f);
    OrbitCamera pPitch = pBase;
    pPitch.orbitDrag(0.0f, 60.0f);
    renderPlanetDrafting3D(fbPPitch, pPitch, pDesc, pal, 1.0f);
    require(countPixelDiffs(fbP0, fbPYaw) > 60u, "renderPlanetDrafting3D must rotate on yaw");
    require(countPixelDiffs(fbP0, fbPPitch) > 60u, "renderPlanetDrafting3D must tilt on pitch");
}

} // namespace

int main() {
    try {
        testVec3AndOrbitCamera();
        testOrthoCam25AndCage();
        testHeightfield3D();
        testStage25D();
        testParametricMeshes();
        testIndexedMesh();
        testPlanetsAndRings();
        testAllGeoProjections();
        testAntimeridianClipping();
        testGeoBackdropGreatCircleRadarAndHeat();
        testAllBackdropsAndDegenerateGuards();
        testDraftingHeightfieldAndRidge();
        testDraftingMeshesAndStage();
        testDraftingPlanetsAndRings();
        testDraftingGeoAndContours();
        testDraftingAntimeridianAndLoupe();
        testPolarHemisphereAcceptReject();
        testLandOceanAcrossProjections();
        testSlerpAndSphereClippedGeoHelpers();
        testTrefoilAutoFitMargins();
        testOrthoAndPolarLimbRejoinSweep();
        std::cout << "test_holo_3d_geo: ALL PASSED\n";
        return 0;
    } catch (const std::exception& ex) {
        std::cerr << "test_holo_3d_geo FAILED: " << ex.what() << "\n";
        return 1;
    }
}
