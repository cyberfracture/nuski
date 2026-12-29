// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/holo/geo.h>
#include <nuski/holo/mesh3d.h>
#include <nuski/holo/stage25d.h>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iostream>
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
        std::cout << "test_holo_3d_geo: ALL PASSED\n";
        return 0;
    } catch (const std::exception& ex) {
        std::cerr << "test_holo_3d_geo FAILED: " << ex.what() << "\n";
        return 1;
    }
}
