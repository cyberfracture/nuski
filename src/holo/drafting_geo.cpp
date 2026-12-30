// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/holo/drafting_3d.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

namespace nuski::holo {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 6.28318530717958647692;
constexpr double kSqrt2 = 1.41421356237309504880;
constexpr double kDeg2Rad = kPi / 180.0;
constexpr double kRad2Deg = 180.0 / kPi;

struct Vec3d {
    double x{};
    double y{};
    double z{};
};

constexpr double dotD(Vec3d a, Vec3d b) noexcept {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

constexpr Vec3d crossD(Vec3d a, Vec3d b) noexcept {
    return Vec3d{
        a.y * b.z - a.z * b.y,
        a.z * b.x - a.x * b.z,
        a.x * b.y - a.y * b.x,
    };
}

Vec3d normalizeD(Vec3d v) noexcept {
    const double len = std::sqrt(dotD(v, v));
    if (len <= 1e-12) {
        return Vec3d{1.0, 0.0, 0.0};
    }
    return Vec3d{v.x / len, v.y / len, v.z / len};
}

double wrapLonD(double deg) noexcept {
    double d = std::fmod(deg + 180.0, 360.0);
    if (d < 0.0) {
        d += 360.0;
    }
    return d - 180.0;
}

Vec3d dirFromLatLonD(double latDeg, double lonDeg) noexcept {
    const double la = std::clamp(latDeg, -90.0, 90.0) * kDeg2Rad;
    const double lo = lonDeg * kDeg2Rad;
    const double cl = std::cos(la);
    return Vec3d{cl * std::cos(lo), cl * std::sin(lo), std::sin(la)};
}

void latLonFromDirD(Vec3d v, float& outLat, float& outLon) noexcept {
    outLat = static_cast<float>(std::asin(std::clamp(v.z, -1.0, 1.0)) * kRad2Deg);
    outLon = static_cast<float>(std::atan2(v.y, v.x) * kRad2Deg);
}

Vec3d slerpUnitD(Vec3d a, Vec3d b, double t) noexcept {
    const double cosO = std::clamp(dotD(a, b), -1.0, 1.0);
    if (cosO > 0.9999) {
        return normalizeD(Vec3d{a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t});
    }
    if (cosO < -0.9999) {
        const Vec3d ref = (std::fabs(a.z) < 0.9) ? Vec3d{0.0, 0.0, 1.0} : Vec3d{1.0, 0.0, 0.0};
        const Vec3d orth = normalizeD(crossD(a, ref));
        const double ang = kPi * t;
        return Vec3d{a.x * std::cos(ang) + orth.x * std::sin(ang),
                     a.y * std::cos(ang) + orth.y * std::sin(ang),
                     a.z * std::cos(ang) + orth.z * std::sin(ang)};
    }
    const double omega = std::acos(cosO);
    const double invS = 1.0 / std::sin(omega);
    const double s0 = std::sin((1.0 - t) * omega) * invS;
    const double s1 = std::sin(t * omega) * invS;
    return Vec3d{a.x * s0 + b.x * s1, a.y * s0 + b.y * s1, a.z * s0 + b.z * s1};
}

bool crossesMapSeam(const GeoCamera& cam, float lonA, float lonB,
                    float x0, float y0, float x1, float y1, float w, float h) noexcept {
    if (cam.proj == GeoProjection::Equirectangular || cam.proj == GeoProjection::Mercator ||
        cam.proj == GeoProjection::Mollweide) {
        const double da = wrapLonD(static_cast<double>(lonA) - cam.centerLon);
        const double db = wrapLonD(static_cast<double>(lonB) - cam.centerLon);
        if (std::fabs(da - db) > 170.0) {
            return true;
        }
    }
    return std::hypot(x1 - x0, y1 - y0) > std::max(w, h) * 0.42f;
}

bool polyVisibleOnOrtho(const GeoPolyline& poly, const GeoCamera& cam) noexcept {
    if (cam.proj != GeoProjection::OrthographicGlobe || poly.coneCosRad <= 0.0f) {
        return true;
    }
    const Vec3d front = dirFromLatLonD(cam.centerLat, cam.centerLon);
    const float sinA = std::sqrt(std::max(0.0f, 1.0f - poly.coneCosRad * poly.coneCosRad));
    const double d = static_cast<double>(poly.coneCenter.x) * front.x +
                     static_cast<double>(poly.coneCenter.y) * front.y +
                     static_cast<double>(poly.coneCenter.z) * front.z;
    return d >= -static_cast<double>(sinA) - 0.02;
}

void flushPenRun(HoloFb& fb, std::vector<float>& xy, Rgb8 ink, PenNib nib,
                 const DashPattern& pattern, float alpha, float dpi) {
    if (xy.size() >= 4u) {
        if (pattern.count == 0u) {
            penPolylineAA(fb, xy, ink, nib, alpha, false, dpi);
        } else {
            penPolylineDashedAA(fb, xy, ink, nib, pattern, alpha, false, dpi);
        }
    }
    xy.clear();
}

void strokeGeoTrackPen(HoloFb& fb, const GeoCamera& cam, std::span<const GeoPoint> pts,
                       Rgb8 ink, PenNib nib, const DashPattern& pattern,
                       float alpha, float dpi) {
    if (pts.size() < 2u) {
        return;
    }
    const float wf = static_cast<float>(fb.width());
    const float hf = static_cast<float>(fb.height());
    std::vector<float> run;
    run.reserve(pts.size() * 2u);
    float px = 0.0f;
    float py = 0.0f;
    float pLon = 0.0f;
    for (const GeoPoint& pt : pts) {
        float x = 0.0f;
        float y = 0.0f;
        if (!projectGeo(cam, pt.lat, pt.lon, wf, hf, x, y)) {
            flushPenRun(fb, run, ink, nib, pattern, alpha, dpi);
            continue;
        }
        if (!run.empty() && crossesMapSeam(cam, pLon, pt.lon, px, py, x, y, wf, hf)) {
            flushPenRun(fb, run, ink, nib, pattern, alpha, dpi);
        }
        if (run.empty() || (std::fabs(x - px) + std::fabs(y - py)) >= 0.65f) {
            run.push_back(x);
            run.push_back(y);
            px = x;
            py = y;
            pLon = pt.lon;
        }
    }
    flushPenRun(fb, run, ink, nib, pattern, alpha, dpi);
}

void strokeGeoLayerPen(HoloFb& fb, const GeoCamera& cam, std::span<const GeoPolyline> polys,
                       Rgb8 ink, PenNib nib, const DashPattern& pattern,
                       float alpha, float dpi) {
    for (const GeoPolyline& poly : polys) {
        if (polyVisibleOnOrtho(poly, cam)) {
            strokeGeoTrackPen(fb, cam, poly.pts, ink, nib, pattern, alpha, dpi);
        }
    }
}

void fillMollweideOcean(HoloFb& fb, const GeoCamera& cam, Rgb8 waterWash, Rgb8 borderInk,
                        float dpi) {
    const float wf = static_cast<float>(fb.width());
    const float hf = static_cast<float>(fb.height());
    float topX = 0.0f;
    float topY = 0.0f;
    float botX = 0.0f;
    float botY = 0.0f;
    float eqLx = 0.0f;
    float eqLy = 0.0f;
    float eqRx = 0.0f;
    float eqRy = 0.0f;
    const float lonL = static_cast<float>(wrapLonD(cam.centerLon - 179.95));
    const float lonR = static_cast<float>(wrapLonD(cam.centerLon + 179.95));
    projectGeo(cam, 89.9f, static_cast<float>(cam.centerLon), wf, hf, topX, topY);
    projectGeo(cam, -89.9f, static_cast<float>(cam.centerLon), wf, hf, botX, botY);
    projectGeo(cam, 0.0f, lonL, wf, hf, eqLx, eqLy);
    projectGeo(cam, 0.0f, lonR, wf, hf, eqRx, eqRy);
    const float cx = wf * 0.5f;
    const float cy = 0.5f * (topY + botY);
    const float rx = std::max(1.0f, 0.5f * std::fabs(eqRx - eqLx));
    const float ry = std::max(1.0f, 0.5f * std::fabs(botY - topY));
    const int y0 = std::max(0, static_cast<int>(std::floor(cy - ry)));
    const int y1 = std::min(static_cast<int>(fb.height()) - 1, static_cast<int>(std::ceil(cy + ry)));
    for (int y = y0; y <= y1; ++y) {
        const float ny = (static_cast<float>(y) + 0.5f - cy) / ry;
        if (ny * ny < 1.0f) {
            const float dx = rx * std::sqrt(1.0f - ny * ny);
            const auto sx0 = static_cast<unsigned>(std::max(0, static_cast<int>(std::ceil(cx - dx))));
            const auto sx1 = static_cast<unsigned>(std::clamp(
                static_cast<int>(std::floor(cx + dx)) + 1, 0, static_cast<int>(fb.width())));
            fb.blendSpanOver(static_cast<unsigned>(y), sx0, sx1, waterWash, 256u);
        }
    }
    std::array<float, 144> rim{};
    for (std::size_t i = 0; i < 72u; ++i) {
        const double a = kTwoPi * static_cast<double>(i) / 72.0;
        rim[i * 2u] = cx + static_cast<float>(std::cos(a)) * rx;
        rim[i * 2u + 1u] = cy - static_cast<float>(std::sin(a)) * ry;
    }
    penPolylineAA(fb, rim, borderInk, PenNib::Fine, 0.72f, true, dpi);
}

void fillRectOcean(HoloFb& fb, const GeoCamera& cam, float maxLat, Rgb8 waterWash,
                   Rgb8 borderInk, float dpi) {
    const float wf = static_cast<float>(fb.width());
    const float hf = static_cast<float>(fb.height());
    const float lonL = static_cast<float>(wrapLonD(cam.centerLon - 179.98));
    const float lonR = static_cast<float>(wrapLonD(cam.centerLon + 179.98));
    float x0 = 0.0f;
    float y0 = 0.0f;
    float x1 = 0.0f;
    float y1 = 0.0f;
    projectGeo(cam, maxLat, lonL, wf, hf, x0, y0);
    projectGeo(cam, -maxLat, lonR, wf, hf, x1, y1);
    const int rx0 = static_cast<int>(std::floor(std::min(x0, x1)));
    const int ry0 = static_cast<int>(std::floor(std::min(y0, y1)));
    const int rw = static_cast<int>(std::ceil(std::max(x0, x1))) - rx0;
    const int rh = static_cast<int>(std::ceil(std::max(y0, y1))) - ry0;
    fb.fillRect(rx0, ry0, rw, rh, waterWash, 1.0f);
    const std::array<float, 8> box{
        std::min(x0, x1), std::min(y0, y1), std::max(x0, x1), std::min(y0, y1),
        std::max(x0, x1), std::max(y0, y1), std::min(x0, x1), std::max(y0, y1),
    };
    penPolylineAA(fb, box, borderInk, PenNib::Fine, 0.68f, true, dpi);
}

void fillGeoOceanRegion(HoloFb& fb, const GeoCamera& cam, const DraftingPalette& pal, float dpi) {
    const float wf = static_cast<float>(fb.width());
    const float hf = static_cast<float>(fb.height());
    const float zoom = static_cast<float>(std::clamp(cam.zoom, 0.25, 32.0));
    if (cam.proj == GeoProjection::OrthographicGlobe || cam.proj == GeoProjection::PolarNorth ||
        cam.proj == GeoProjection::PolarSouth) {
        const float r = std::min(wf, hf) * 0.44f * zoom;
        penDiscAA(fb, wf * 0.5f, hf * 0.5f, r, pal.waterWash, 1.0f);
    } else if (cam.proj == GeoProjection::Mollweide) {
        fillMollweideOcean(fb, cam, pal.waterWash, pal.inkSecondary, dpi);
    } else if (cam.proj == GeoProjection::Mercator) {
        fillRectOcean(fb, cam, 85.0f, pal.waterWash, pal.inkSecondary, dpi);
    } else {
        fillRectOcean(fb, cam, 90.0f, pal.waterWash, pal.inkSecondary, dpi);
    }
}

bool evalNightAtScreen(const GeoCamera& cam, float wf, float hf, float x, float y,
                       Vec3d sun, float& outSunDot) noexcept {
    float lat = 0.0f;
    float lon = 0.0f;
    if (!unprojectGeo(cam, x, y, wf, hf, lat, lon)) {
        return false;
    }
    outSunDot = static_cast<float>(dotD(dirFromLatLonD(lat, lon), sun));
    return true;
}

float refineNightEdge(const GeoCamera& cam, float wf, float hf, Vec3d sun,
                      float xIn, float yIn, float dIn,
                      float xOut, float yOut) noexcept {
    float dOut = 0.0f;
    if (evalNightAtScreen(cam, wf, hf, xOut, yOut, sun, dOut) && dOut > 0.0f) {
        const float denom = dOut - dIn;
        return (std::fabs(denom) > 1e-6f) ? std::clamp(-dIn / denom, 0.0f, 1.0f) : 0.5f;
    }
    float lo = 0.0f;
    float hi = 1.0f;
    for (int iter = 0; iter < 4; ++iter) {
        const float mid = 0.5f * (lo + hi);
        float dm = 0.0f;
        const bool ok =
            evalNightAtScreen(cam, wf, hf, xIn + (xOut - xIn) * mid, yIn + (yOut - yIn) * mid,
                              sun, dm);
        if (ok && dm <= 0.0f) {
            lo = mid;
        } else {
            hi = mid;
        }
    }
    return lo;
}

struct NightTraceState {
    float intercept{};
    float xMin{};
    float prevX{};
    float prevD{};
    float segStartX{};
    bool inNight{false};
};

void stepNightSample(HoloFb& fb, const GeoCamera& cam, Vec3d sun, float wf, float hf,
                     float cx, Rgb8 ink, float dpi, NightTraceState& st) {
    const float cy = st.intercept - cx;
    float d = 0.0f;
    const bool night = evalNightAtScreen(cam, wf, hf, cx, cy, sun, d) && (d <= 0.0f);
    if (night && !st.inNight) {
        const float f = (cx > st.xMin)
                            ? refineNightEdge(cam, wf, hf, sun, cx, cy, d,
                                              st.prevX, st.intercept - st.prevX)
                            : 0.0f;
        st.segStartX = cx + (st.prevX - cx) * f;
        st.inNight = true;
    } else if (!night && st.inNight) {
        const float f = refineNightEdge(cam, wf, hf, sun, st.prevX, st.intercept - st.prevX,
                                        st.prevD, cx, cy);
        const float endX = st.prevX + (cx - st.prevX) * f;
        penLineAA(fb, st.segStartX, st.intercept - st.segStartX, endX, st.intercept - endX, ink,
                  PenNib::Hairline, 0.13f, dpi);
        st.inNight = false;
    }
    st.prevX = cx;
    st.prevD = d;
}

void traceNightDiagLine(HoloFb& fb, const GeoCamera& cam, Vec3d sun, float intercept,
                        Rgb8 ink, float dpi) {
    const float wf = static_cast<float>(fb.width());
    const float hf = static_cast<float>(fb.height());
    const float xMin = std::max(0.0f, intercept - hf);
    const float xMax = std::min(wf, intercept);
    if (xMax - xMin < 1.0f) {
        return;
    }
    const float step = (wf > 720.0f) ? 4.0f : 3.0f;
    NightTraceState st{intercept, xMin, xMin, 0.0f, 0.0f, false};
    for (float x = xMin; x <= xMax + step * 0.5f; x += step) {
        const float cx = std::min(x, xMax);
        stepNightSample(fb, cam, sun, wf, hf, cx, ink, dpi, st);
        if (cx >= xMax) {
            break;
        }
    }
    if (st.inNight) {
        penLineAA(fb, st.segStartX, intercept - st.segStartX, st.prevX, intercept - st.prevX, ink,
                  PenNib::Hairline, 0.13f, dpi);
    }
}

void strokeTerminatorBoundaryCurve(HoloFb& fb, const GeoCamera& cam, Vec3d sun,
                                   Rgb8 ink, float dpi) {
    const Vec3d ref = (std::fabs(sun.z) < 0.85) ? Vec3d{0.0, 0.0, 1.0} : Vec3d{1.0, 0.0, 0.0};
    const Vec3d u1 = normalizeD(crossD(sun, ref));
    const Vec3d u2 = crossD(sun, u1);
    std::array<GeoPoint, 145> ring{};
    for (std::size_t i = 0; i < ring.size(); ++i) {
        const double th = kTwoPi * static_cast<double>(i) / 144.0;
        const double c = std::cos(th);
        const double s = std::sin(th);
        const Vec3d v{u1.x * c + u2.x * s, u1.y * c + u2.y * s, u1.z * c + u2.z * s};
        latLonFromDirD(v, ring[i].lat, ring[i].lon);
    }
    strokeGeoTrackPen(fb, cam, ring, ink, PenNib::Fine, DashPattern::dashShort(), 0.72f, dpi);
}

void drawGeoSolarTerminatorPen(HoloFb& fb, const GeoCamera& cam, Vec3d sun,
                               const DraftingPalette& pal, float dpi) {
    const float spacing = 5.0f * dpi;
    const float interceptStep = spacing * static_cast<float>(kSqrt2);
    const float maxIntercept = static_cast<float>(fb.width() + fb.height());
    for (float c = interceptStep * 0.5f; c < maxIntercept; c += interceptStep) {
        traceNightDiagLine(fb, cam, sun, c, pal.ink, dpi);
    }
    strokeTerminatorBoundaryCurve(fb, cam, sun, pal.inkSecondary, dpi);
}

void drawGeoGraticulePen(HoloFb& fb, const GeoCamera& cam, const DraftingPalette& pal, float dpi) {
    std::array<GeoPoint, 61> parallel{};
    for (int lat = -60; lat <= 60; lat += 30) {
        for (std::size_t i = 0; i < parallel.size(); ++i) {
            parallel[i] = GeoPoint{static_cast<float>(lat), -180.0f + static_cast<float>(i) * 6.0f};
        }
        strokeGeoTrackPen(fb, cam, parallel, pal.rule, PenNib::Hairline, DashPattern::solid(),
                          (lat == 0) ? 0.68f : 0.48f, dpi);
    }
    std::array<GeoPoint, 31> meridian{};
    for (int lon = -180; lon < 180; lon += 30) {
        for (std::size_t i = 0; i < meridian.size(); ++i) {
            meridian[i] = GeoPoint{-84.0f + static_cast<float>(i) * 5.6f, static_cast<float>(lon)};
        }
        strokeGeoTrackPen(fb, cam, meridian, pal.rule, PenNib::Hairline, DashPattern::solid(),
                          0.46f, dpi);
    }
}

void drawGlobeOuterRim(HoloFb& fb, const GeoCamera& cam, const DraftingPalette& pal, float dpi) {
    if (cam.proj == GeoProjection::OrthographicGlobe || cam.proj == GeoProjection::PolarNorth ||
        cam.proj == GeoProjection::PolarSouth) {
        const float wf = static_cast<float>(fb.width());
        const float hf = static_cast<float>(fb.height());
        const float r = std::min(wf, hf) * 0.44f * static_cast<float>(std::clamp(cam.zoom, 0.25, 32.0));
        penRingAA(fb, wf * 0.5f, hf * 0.5f, r, pal.ink, PenNib::Medium, 0.94f, dpi);
    }
}

float sampleGeoScalarBilinear(const float* grid, unsigned rows, unsigned cols,
                              float latDeg, float lonDeg) noexcept {
    const float fr = std::clamp((90.0f - latDeg) * (static_cast<float>(rows) / 180.0f) - 0.5f,
                                0.0f, static_cast<float>(rows - 1u));
    float fc = std::fmod((lonDeg + 180.0f) * (static_cast<float>(cols) / 360.0f) - 0.5f,
                         static_cast<float>(cols));
    if (fc < 0.0f) {
        fc += static_cast<float>(cols);
    }
    const auto r0 = static_cast<unsigned>(fr);
    const unsigned r1 = std::min(r0 + 1u, rows - 1u);
    const auto c0 = static_cast<unsigned>(fc) % cols;
    const unsigned c1 = (c0 + 1u) % cols;
    const float tr = fr - static_cast<float>(r0);
    const float tc = fc - std::floor(fc);
    const float v00 = grid[static_cast<std::size_t>(r0) * cols + c0];
    const float v01 = grid[static_cast<std::size_t>(r0) * cols + c1];
    const float v10 = grid[static_cast<std::size_t>(r1) * cols + c0];
    const float v11 = grid[static_cast<std::size_t>(r1) * cols + c1];
    return (v00 + (v01 - v00) * tc) * (1.0f - tr) + (v10 + (v11 - v10) * tc) * tr;
}

bool validGeoContourArgs(const HoloFb& fb, const float* grid, unsigned rows,
                         unsigned cols) noexcept {
    if (fb.empty() || grid == nullptr) {
        return false;
    }
    return rows >= 2u && cols >= 2u;
}

float projectViewportScalarGrid(const HoloFb& fb, const GeoCamera& cam,
                                const float* grid, unsigned rows, unsigned cols,
                                unsigned vRows, unsigned vCols,
                                std::vector<float>& outContourGrid) {
    const float wf = static_cast<float>(fb.width());
    const float hf = static_cast<float>(fb.height());
    const float nanVal = std::numeric_limits<float>::quiet_NaN();
    outContourGrid.assign(static_cast<std::size_t>(vRows) * vCols, nanVal);
    float minFinite = std::numeric_limits<float>::infinity();
    for (unsigned vr = 0u; vr < vRows; ++vr) {
        const float y = wf > 0.0f ? (hf * static_cast<float>(vr) / static_cast<float>(vRows - 1u)) : 0.0f;
        for (unsigned vc = 0u; vc < vCols; ++vc) {
            const float x = wf * static_cast<float>(vc) / static_cast<float>(vCols - 1u);
            float lat = 0.0f;
            float lon = 0.0f;
            if (unprojectGeo(cam, x, y, wf, hf, lat, lon)) {
                const float val = sampleGeoScalarBilinear(grid, rows, cols, lat, lon);
                if (std::isfinite(val)) {
                    outContourGrid[static_cast<std::size_t>(vr) * vCols + vc] = val;
                    minFinite = std::min(minFinite, val);
                }
            }
        }
    }
    return minFinite;
}

} // namespace

void renderGeoDraftingBackdrop(HoloFb& fb, const GeoCamera& cam,
                               std::span<const GeoPolyline> coasts,
                               std::span<const GeoPolyline> borders,
                               std::span<const GeoPolyline> plates,
                               double sunLatDeg, double sunLonDeg,
                               const DraftingPalette& pal,
                               bool drawTerminator,
                               bool drawGraticule,
                               float dpiScale) {
    if (fb.empty()) {
        return;
    }
    const float dpi = std::clamp(dpiScale, 0.75f, 4.0f);
    fillGeoOceanRegion(fb, cam, pal, dpi);
    if (drawGraticule) {
        drawGeoGraticulePen(fb, cam, pal, dpi);
    }
    if (drawTerminator) {
        drawGeoSolarTerminatorPen(fb, cam, dirFromLatLonD(sunLatDeg, sunLonDeg), pal, dpi);
    }
    strokeGeoLayerPen(fb, cam, plates, pal.inkSecondary, PenNib::Fine, DashPattern::dashDot(),
                      0.78f, dpi);
    strokeGeoLayerPen(fb, cam, borders, pal.inkMuted, PenNib::Hairline, DashPattern::dashShort(),
                      0.75f, dpi);
    strokeGeoLayerPen(fb, cam, coasts, pal.ink, PenNib::Medium, DashPattern::solid(), 0.90f, dpi);
    drawGlobeOuterRim(fb, cam, pal, dpi);
}

void drawGreatCirclePen(HoloFb& fb, const GeoCamera& cam,
                        float lat0, float lon0, float lat1, float lon1,
                        Rgb8 ink, PenNib nib,
                        const DashPattern& pattern,
                        float alpha, float dpiScale) {
    if (fb.empty() || !std::isfinite(alpha) || alpha <= 0.005f) {
        return;
    }
    const float dpi = std::clamp(dpiScale, 0.75f, 4.0f);
    const Vec3d va = dirFromLatLonD(lat0, lon0);
    const Vec3d vb = dirFromLatLonD(lat1, lon1);
    std::array<GeoPoint, 65> arcPts{};
    for (std::size_t i = 0; i < arcPts.size(); ++i) {
        const Vec3d v = slerpUnitD(va, vb, static_cast<double>(i) / 64.0);
        latLonFromDirD(v, arcPts[i].lat, arcPts[i].lon);
    }
    strokeGeoTrackPen(fb, cam, arcPts, ink, nib, pattern, alpha, dpi);
}

void drawRadarSweepPen(HoloFb& fb, float cx, float cy, float radius,
                       float angleRad, const DraftingPalette& pal,
                       float dpiScale) {
    if (fb.empty() || !std::isfinite(cx) || !std::isfinite(cy) || !std::isfinite(radius) ||
        !std::isfinite(angleRad) || radius < 2.0f) {
        return;
    }
    const float dpi = std::clamp(dpiScale, 0.75f, 4.0f);
    constexpr int kSlices = 12;
    constexpr float kWedgeSpan = 0.72f;
    for (int s = 0; s < kSlices; ++s) {
        const float t0 = static_cast<float>(s) / static_cast<float>(kSlices);
        const float t1 = static_cast<float>(s + 1) / static_cast<float>(kSlices);
        const float a0 = angleRad - kWedgeSpan * (1.0f - t0);
        const float a1 = angleRad - kWedgeSpan * (1.0f - t1);
        const float mid = 0.5f * (t0 + t1);
        const float sliceAlpha = 0.015f + 0.100f * (mid * mid);
        fb.fillTriangle(cx, cy, cx + radius * std::cos(a0), cy - radius * std::sin(a0),
                        cx + radius * std::cos(a1), cy - radius * std::sin(a1), pal.accent,
                        sliceAlpha);
    }
    penLineAA(fb, cx - radius, cy, cx + radius, cy, pal.rule, PenNib::Hairline, 0.58f, dpi);
    penLineAA(fb, cx, cy - radius, cx, cy + radius, pal.rule, PenNib::Hairline, 0.58f, dpi);
    penRingDashedAA(fb, cx, cy, radius * 0.34f, pal.inkMuted, PenNib::Hairline,
                    DashPattern::dashShort(), 0.55f, dpi);
    penRingDashedAA(fb, cx, cy, radius * 0.67f, pal.inkMuted, PenNib::Hairline,
                    DashPattern::dashShort(), 0.55f, dpi);
    penRingDashedAA(fb, cx, cy, radius, pal.inkSecondary, PenNib::Fine, DashPattern::dashLong(),
                    0.78f, dpi);
    penLineAA(fb, cx, cy, cx + radius * std::cos(angleRad), cy - radius * std::sin(angleRad),
              pal.accent, PenNib::Medium, 0.96f, dpi);
    penMarker(fb, cx, cy, 2.5f * dpi, MarkerShape::HollowCircle, pal.accent, pal.paper, 1.0f, dpi);
}

void drawGeoContours(HoloFb& fb, const GeoCamera& cam,
                     const float* grid, unsigned rows, unsigned cols,
                     std::span<const float> levels,
                     const DraftingPalette& pal,
                     bool drawWash, float dpiScale) {
    if (!validGeoContourArgs(fb, grid, rows, cols)) {
        return;
    }
    const float dpi = std::clamp(dpiScale, 0.75f, 4.0f);
    const unsigned cellPx = (fb.width() > 720u || fb.height() > 480u) ? 5u : 4u;
    const unsigned vCols = std::max(4u, fb.width() / cellPx + 1u);
    const unsigned vRows = std::max(4u, fb.height() / cellPx + 1u);
    std::vector<float> contourGrid;
    const float minFinite =
        projectViewportScalarGrid(fb, cam, grid, rows, cols, vRows, vCols, contourGrid);
    if (!std::isfinite(minFinite)) {
        return;
    }
    const float wf = static_cast<float>(fb.width());
    const float hf = static_cast<float>(fb.height());
    if (drawWash) {
        drawPaperHeatWash(fb, contourGrid.data(), vRows, vCols, 0.0f, 0.0f, wf, hf, pal.paper,
                          pal.accent, 0.16f);
    }
    if (!levels.empty()) {
        drawContours(fb, contourGrid.data(), vRows, vCols, 0.0f, 0.0f, wf, hf, levels,
                     pal.inkSecondary, pal.ink, 4u, dpi);
    }
}

} // namespace nuski::holo
