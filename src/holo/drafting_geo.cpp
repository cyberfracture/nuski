// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/holo/drafting_3d.h>

#include "holo_simd.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <utility>
#include <vector>

namespace nuski::holo {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 6.28318530717958647692;
constexpr double kDeg2Rad = kPi / 180.0;
constexpr double kRad2Deg = 180.0 / kPi;
constexpr double kMaxMercLat = 85.0511;
constexpr float kInvSqrt2 = 0.70710678118654752440f;
constexpr unsigned kTermGridW = 48u;
constexpr unsigned kTermGridH = 32u;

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

Vec3d clipPlaneMid(Vec3d a, double da, Vec3d b, double db) noexcept {
    const double denom = da - db;
    const double t = (std::fabs(denom) > 1e-12) ? std::clamp(da / denom, 0.0, 1.0) : 0.5;
    return normalizeD(Vec3d{a.x + (b.x - a.x) * t,
                            a.y + (b.y - a.y) * t,
                            a.z + (b.z - a.z) * t});
}

bool isPlanarProj(GeoProjection proj) noexcept {
    return proj == GeoProjection::Equirectangular || proj == GeoProjection::Mercator ||
           proj == GeoProjection::Mollweide;
}

bool isDiscProj(GeoProjection proj) noexcept {
    return proj == GeoProjection::OrthographicGlobe || proj == GeoProjection::PolarNorth ||
           proj == GeoProjection::PolarSouth;
}

Rgb8 oceanColor(const DraftingPalette& pal) noexcept {
    Rgb8 oc = lerpRgb(pal.waterWash, pal.inkMuted, 0.07f);
    const int dr = std::abs(static_cast<int>(pal.paper.r) - oc.r);
    const int dg = std::abs(static_cast<int>(pal.paper.g) - oc.g);
    const int db = std::abs(static_cast<int>(pal.paper.b) - oc.b);
    if (std::max({dr, dg, db}) < 8) {
        const auto ch = [](std::uint8_t v) noexcept {
            return static_cast<std::uint8_t>(std::max(0, static_cast<int>(v) - 10));
        };
        oc = Rgb8{ch(pal.paper.r), ch(pal.paper.g), ch(pal.paper.b)};
    }
    return oc;
}

bool crossesMapSeam(const GeoCamera& cam, float lonA, float lonB,
                    float x0, float y0, float x1, float y1, float w, float h) noexcept {
    if (isPlanarProj(cam.proj)) {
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

bool projectClampedGeo(const GeoCamera& cam, float lat, float lon,
                       float wf, float hf, float& outX, float& outY) noexcept {
    const float clLat = (cam.proj == GeoProjection::Mercator)
                            ? std::clamp(lat, -85.0f, 85.0f)
                            : lat;
    return projectGeo(cam, clLat, lon, wf, hf, outX, outY);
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

struct TrackRunCtx {
    HoloFb& fb;
    const GeoCamera& cam;
    std::vector<float>& run;
    Rgb8 ink{};
    PenNib nib{PenNib::Fine};
    const DashPattern& pattern;
    float alpha{};
    float dpi{};
    float wf{};
    float hf{};
    float px{};
    float py{};

    void pushPt(float x, float y, bool force = false) {
        if (run.empty() || force || (std::fabs(x - px) + std::fabs(y - py)) >= 1.15f) {
            run.push_back(x);
            run.push_back(y);
            px = x;
            py = y;
        }
    }

    void flush() {
        flushPenRun(fb, run, ink, nib, pattern, alpha, dpi);
    }
};

float discEdgeInsetMinZ(const GeoCamera& cam, float wf, float hf, float insetPx) noexcept {
    if (insetPx <= 0.0f) {
        return 0.0f;
    }
    float cx = 0.0f;
    float cy = 0.0f;
    float rad = 0.0f;
    if (!orthoGlobeDisc(cam, wf, hf, cx, cy, rad) || rad <= insetPx + 1.0f) {
        return 0.0f;
    }
    const float rNorm = std::max(0.0f, (rad - insetPx) / rad);
    return std::sqrt(std::max(0.0f, 1.0f - rNorm * rNorm));
}

float polarEdgeInsetLat(const GeoCamera& cam, float wf, float hf, float insetPx) noexcept {
    if (insetPx <= 0.0f) {
        return 0.0f;
    }
    const float zoom = static_cast<float>(std::clamp(cam.zoom, 0.25, 32.0));
    const float rad = std::min(wf, hf) * 0.44f * zoom;
    if (rad <= insetPx + 1.0f) {
        return 0.0f;
    }
    return std::clamp(90.0f * (insetPx / rad), 0.0f, 89.0f);
}

bool projectOrthoDir(const GeoCamera& cam, Vec3d v, Vec3d front, float wf, float hf,
                     float& outX, float& outY) noexcept {
    float lat = 0.0f;
    float lon = 0.0f;
    latLonFromDirD(v, lat, lon);
    const Vec3d east = dirFromLatLonD(0.0, wrapLonD(cam.centerLon) + 90.0);
    const Vec3d north = crossD(front, east);
    const float scale = std::min(wf, hf) * 0.44f * static_cast<float>(std::clamp(cam.zoom, 0.25, 32.0));
    outX = wf * 0.5f + static_cast<float>(dotD(v, east)) * scale;
    outY = hf * 0.5f - static_cast<float>(dotD(v, north)) * scale;
    return true;
}

void stepOrthoTrack(TrackRunCtx& ctx, GeoPoint a, GeoPoint b, Vec3d front, float minZ) {
    const Vec3d va = dirFromLatLonD(a.lat, a.lon);
    const Vec3d vb = dirFromLatLonD(b.lat, b.lon);
    const double da = dotD(va, front) - static_cast<double>(minZ);
    const double db = dotD(vb, front) - static_cast<double>(minZ);
    float x = 0.0f;
    float y = 0.0f;
    if (da < 0.0 && db < 0.0) {
        return;
    }
    if (da >= 0.0 && db < 0.0) {
        projectOrthoDir(ctx.cam, clipPlaneMid(va, da, vb, db), front, ctx.wf, ctx.hf, x, y);
        ctx.pushPt(x, y, true);
        ctx.flush();
        return;
    }
    if (da < 0.0 && db >= 0.0) {
        ctx.flush();
        projectOrthoDir(ctx.cam, clipPlaneMid(va, da, vb, db), front, ctx.wf, ctx.hf, x, y);
        ctx.pushPt(x, y, true);
    }
    projectOrthoDir(ctx.cam, vb, front, ctx.wf, ctx.hf, x, y);
    ctx.pushPt(x, y);
}

void stepPolarTrack(TrackRunCtx& ctx, GeoPoint a, GeoPoint b, bool north, float minAbsLat) {
    const double sgn = north ? 1.0 : -1.0;
    const double da = sgn * static_cast<double>(a.lat) - static_cast<double>(minAbsLat);
    const double db = sgn * static_cast<double>(b.lat) - static_cast<double>(minAbsLat);
    if (da < 0.0 && db < 0.0) {
        return;
    }
    const double bLatBound = sgn * static_cast<double>(minAbsLat);
    float x = 0.0f;
    float y = 0.0f;
    if ((da >= 0.0 && db < 0.0) || (da < 0.0 && db >= 0.0)) {
        const double t = std::clamp(da / (da - db), 0.0, 1.0);
        const double midLon = static_cast<double>(a.lon) + wrapLonD(static_cast<double>(b.lon) - a.lon) * t;
        projectGeo(ctx.cam, static_cast<float>(bLatBound), static_cast<float>(midLon), ctx.wf, ctx.hf, x, y);
        if (da >= 0.0) {
            ctx.pushPt(x, y, true);
            ctx.flush();
            return;
        }
        ctx.flush();
        ctx.pushPt(x, y, true);
    }
    if (projectGeo(ctx.cam, b.lat, b.lon, ctx.wf, ctx.hf, x, y)) {
        ctx.pushPt(x, y);
    }
}

bool isSpuriousPolarChord(GeoPoint a, GeoPoint b) noexcept {
    return a.lat < -83.5f && b.lat < -83.5f &&
           std::fabs(wrapLonD(static_cast<double>(b.lon) - a.lon)) > 60.0;
}

void splitPlanarSeam(TrackRunCtx& ctx, GeoPoint a, GeoPoint b, double ra, double rb) {
    const bool exitEast = ra >= 0.0;
    const double denom = exitEast ? ((rb + 360.0) - ra) : ((rb - 360.0) - ra);
    const double t = (std::fabs(denom) > 1e-9)
                         ? std::clamp(((exitEast ? 180.0 : -180.0) - ra) / denom, 0.0, 1.0)
                         : 0.5;
    const float latC = static_cast<float>(a.lat + (b.lat - a.lat) * t);
    const double edge = exitEast ? 179.999 : -179.999;
    float x = 0.0f;
    float y = 0.0f;
    if (projectClampedGeo(ctx.cam, latC, static_cast<float>(wrapLonD(ctx.cam.centerLon + edge)),
                          ctx.wf, ctx.hf, x, y)) {
        ctx.pushPt(x, y, true);
    }
    ctx.flush();
    if (projectClampedGeo(ctx.cam, latC, static_cast<float>(wrapLonD(ctx.cam.centerLon - edge)),
                          ctx.wf, ctx.hf, x, y)) {
        ctx.pushPt(x, y, true);
    }
    if (projectClampedGeo(ctx.cam, b.lat, b.lon, ctx.wf, ctx.hf, x, y)) {
        ctx.pushPt(x, y);
    }
}

void stepPlanarTrack(TrackRunCtx& ctx, GeoPoint a, GeoPoint b) {
    if (isSpuriousPolarChord(a, b)) {
        ctx.flush();
        float x = 0.0f;
        float y = 0.0f;
        if (projectClampedGeo(ctx.cam, b.lat, b.lon, ctx.wf, ctx.hf, x, y)) {
            ctx.pushPt(x, y, true);
        }
        return;
    }
    const double ra = wrapLonD(static_cast<double>(a.lon) - ctx.cam.centerLon);
    const double rb = wrapLonD(static_cast<double>(b.lon) - ctx.cam.centerLon);
    if (std::fabs(rb - ra) > 180.0) {
        splitPlanarSeam(ctx, a, b, ra, rb);
        return;
    }
    float x = 0.0f;
    float y = 0.0f;
    if (projectClampedGeo(ctx.cam, b.lat, b.lon, ctx.wf, ctx.hf, x, y)) {
        ctx.pushPt(x, y);
    }
}

void seedTrackStart(TrackRunCtx& ctx, GeoPoint p0, Vec3d front, float discGate) {
    float x = 0.0f;
    float y = 0.0f;
    if (ctx.cam.proj == GeoProjection::OrthographicGlobe) {
        const Vec3d v = dirFromLatLonD(p0.lat, p0.lon);
        if (dotD(v, front) >= static_cast<double>(discGate)) {
            projectOrthoDir(ctx.cam, v, front, ctx.wf, ctx.hf, x, y);
            ctx.pushPt(x, y, true);
        }
        return;
    }
    if (ctx.cam.proj == GeoProjection::PolarNorth || ctx.cam.proj == GeoProjection::PolarSouth) {
        const bool north = (ctx.cam.proj == GeoProjection::PolarNorth);
        if ((north ? p0.lat : -p0.lat) >= discGate &&
            projectGeo(ctx.cam, p0.lat, p0.lon, ctx.wf, ctx.hf, x, y)) {
            ctx.pushPt(x, y, true);
        }
        return;
    }
    if (projectClampedGeo(ctx.cam, p0.lat, p0.lon, ctx.wf, ctx.hf, x, y)) {
        ctx.pushPt(x, y, true);
    }
}

void strokeGeoTrackPen(HoloFb& fb, const GeoCamera& cam, std::span<const GeoPoint> pts,
                       Rgb8 ink, PenNib nib, const DashPattern& pattern,
                       float alpha, float dpi, float edgeInsetPx = 0.0f) {
    if (pts.size() < 2u) {
        return;
    }
    const float wf = static_cast<float>(fb.width());
    const float hf = static_cast<float>(fb.height());
    std::vector<float> run;
    run.reserve(pts.size() * 2u);
    TrackRunCtx ctx{fb, cam, run, ink, nib, pattern, alpha, dpi, wf, hf, 0.0f, 0.0f};
    const Vec3d front = dirFromLatLonD(cam.centerLat, cam.centerLon);
    const float gate = (cam.proj == GeoProjection::OrthographicGlobe)
                           ? discEdgeInsetMinZ(cam, wf, hf, edgeInsetPx)
                           : (isDiscProj(cam.proj) ? polarEdgeInsetLat(cam, wf, hf, edgeInsetPx) : 0.0f);
    seedTrackStart(ctx, pts[0], front, gate);
    for (std::size_t i = 1u; i < pts.size(); ++i) {
        if (cam.proj == GeoProjection::OrthographicGlobe) {
            stepOrthoTrack(ctx, pts[i - 1u], pts[i], front, gate);
        } else if (cam.proj == GeoProjection::PolarNorth || cam.proj == GeoProjection::PolarSouth) {
            stepPolarTrack(ctx, pts[i - 1u], pts[i], cam.proj == GeoProjection::PolarNorth, gate);
        } else {
            stepPlanarTrack(ctx, pts[i - 1u], pts[i]);
        }
    }
    ctx.flush();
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

struct MapRowBounds {
    float cx{};
    float cy{};
    float rx{};
    float ry{};
    bool ellipse{false};
};

MapRowBounds computeMapBounds(const GeoCamera& cam, float wf, float hf) noexcept {
    const float zoom = static_cast<float>(std::clamp(cam.zoom, 0.25, 32.0));
    if (isDiscProj(cam.proj)) {
        const float r = std::min(wf, hf) * 0.44f * zoom;
        return {wf * 0.5f, hf * 0.5f, r, r, true};
    }
    if (cam.proj == GeoProjection::Mollweide) {
        float topX = 0.0f, topY = 0.0f, botX = 0.0f, botY = 0.0f;
        float eqLx = 0.0f, eqLy = 0.0f, eqRx = 0.0f, eqRy = 0.0f;
        const float lonL = static_cast<float>(wrapLonD(cam.centerLon - 179.95));
        const float lonR = static_cast<float>(wrapLonD(cam.centerLon + 179.95));
        projectGeo(cam, 89.9f, static_cast<float>(cam.centerLon), wf, hf, topX, topY);
        projectGeo(cam, -89.9f, static_cast<float>(cam.centerLon), wf, hf, botX, botY);
        projectGeo(cam, 0.0f, lonL, wf, hf, eqLx, eqLy);
        projectGeo(cam, 0.0f, lonR, wf, hf, eqRx, eqRy);
        return {wf * 0.5f, 0.5f * (topY + botY),
                std::max(1.0f, 0.5f * std::fabs(eqRx - eqLx)),
                std::max(1.0f, 0.5f * std::fabs(botY - topY)), true};
    }
    const float maxLat = (cam.proj == GeoProjection::Mercator) ? 85.0f : 90.0f;
    const float lonL = static_cast<float>(wrapLonD(cam.centerLon - 179.98));
    const float lonR = static_cast<float>(wrapLonD(cam.centerLon + 179.98));
    float x0 = 0.0f, y0 = 0.0f, x1 = 0.0f, y1 = 0.0f;
    projectGeo(cam, maxLat, lonL, wf, hf, x0, y0);
    projectGeo(cam, -maxLat, lonR, wf, hf, x1, y1);
    return {0.5f * (x0 + x1), 0.5f * (y0 + y1),
            0.5f * std::fabs(x1 - x0), 0.5f * std::fabs(y1 - y0), false};
}

bool rowClipSpan(const MapRowBounds& mb, unsigned y, unsigned w,
                 unsigned& outX0, unsigned& outX1) noexcept {
    const float fy = static_cast<float>(y) + 0.5f;
    const float dy = fy - mb.cy;
    if (std::fabs(dy) >= mb.ry) {
        return false;
    }
    const float halfW = mb.ellipse ? (mb.rx * std::sqrt(1.0f - (dy / mb.ry) * (dy / mb.ry))) : mb.rx;
    const int x0 = std::max(0, static_cast<int>(std::ceil(mb.cx - halfW - 0.5f)));
    const int x1 = std::min(static_cast<int>(w), static_cast<int>(std::floor(mb.cx + halfW - 0.5f)) + 1);
    if (x0 >= x1) {
        return false;
    }
    outX0 = static_cast<unsigned>(x0);
    outX1 = static_cast<unsigned>(x1);
    return true;
}

// --- Closed Land Ring Fill (CCW Canonicalization + Hemisphere/Seam Clip + Even-Odd AET) ---

struct ScanEdge {
    float x0{};
    float y0{};
    float x1{};
    float y1{};
};

struct ActiveEdge {
    int endY{};
    float curX{};
    float dxDy{};
};

bool isClosedRing(std::span<const GeoPoint> pts) noexcept {
    if (pts.size() < 4u) {
        return false;
    }
    const GeoPoint& a = pts.front();
    const GeoPoint& b = pts.back();
    return std::fabs(a.lat - b.lat) < 0.35f &&
           std::fabs(wrapLonD(static_cast<double>(a.lon) - b.lon)) < 0.35;
}

void ringWindingStats(std::span<const GeoPoint> pts, double& outArea,
                      double& outTotalDlon, double& outMeanLat) noexcept {
    double uLon = pts[0].lon;
    double pLon = pts[0].lon;
    double pLat = pts[0].lat;
    double area = 0.0;
    double sumLat = pts[0].lat;
    for (std::size_t i = 1u; i < pts.size(); ++i) {
        const double d = wrapLonD(static_cast<double>(pts[i].lon) - pLon);
        const double nLon = uLon + d;
        const double nLat = pts[i].lat;
        area += uLon * nLat - nLon * pLat;
        uLon = nLon;
        pLon = pts[i].lon;
        pLat = nLat;
        sumLat += nLat;
    }
    outArea = 0.5 * area;
    outTotalDlon = uLon - pts[0].lon;
    outMeanLat = sumLat / static_cast<double>(pts.size());
}

void canonicalizeRingCCW(std::span<const GeoPoint> pts, std::vector<GeoPoint>& out,
                         double& outTotalDlon, double& outMeanLat) {
    out.assign(pts.begin(), pts.end());
    double area = 0.0;
    ringWindingStats(out, area, outTotalDlon, outMeanLat);
    const bool flipPolar = std::fabs(outTotalDlon) > 180.0 &&
                           ((outMeanLat < 0.0 && outTotalDlon > 0.0) ||
                            (outMeanLat >= 0.0 && outTotalDlon < 0.0));
    const bool flipLocal = std::fabs(outTotalDlon) <= 180.0 && area < 0.0;
    if (flipPolar || flipLocal) {
        std::reverse(out.begin(), out.end());
        outTotalDlon = -outTotalDlon;
    }
}

struct LimbCrossing {
    double angle{};
    float x{};
    float y{};
    bool isExit{false};
};

Vec3d hemiPlaneNormal(const GeoCamera& cam) noexcept {
    if (cam.proj == GeoProjection::PolarNorth) {
        return Vec3d{0.0, 0.0, 1.0};
    }
    if (cam.proj == GeoProjection::PolarSouth) {
        return Vec3d{0.0, 0.0, -1.0};
    }
    return dirFromLatLonD(cam.centerLat, cam.centerLon);
}

void projectDiscVec(const GeoCamera& cam, Vec3d v, Vec3d front, float wf, float hf,
                    float& outX, float& outY) noexcept {
    if (cam.proj == GeoProjection::OrthographicGlobe) {
        projectOrthoDir(cam, v, front, wf, hf, outX, outY);
        return;
    }
    float lat = 0.0f;
    float lon = 0.0f;
    latLonFromDirD(v, lat, lon);
    lat = (cam.proj == GeoProjection::PolarNorth) ? std::max(0.0f, lat) : std::min(0.0f, lat);
    projectGeo(cam, lat, lon, wf, hf, outX, outY);
}

void pushScanSeg(std::vector<ScanEdge>& edges, float x0, float y0, float x1, float y1) {
    if (std::fabs(y1 - y0) > 1e-4f) {
        edges.push_back(ScanEdge{x0, y0, x1, y1});
    }
}

std::size_t trimmedSphereRingLen(std::span<const GeoPoint> ccw) noexcept {
    std::size_t n = ccw.size();
    while (n > 3u) {
        const Vec3d v0 = dirFromLatLonD(ccw[0].lat, ccw[0].lon);
        const Vec3d vn = dirFromLatLonD(ccw[n - 1u].lat, ccw[n - 1u].lon);
        if (dotD(v0, vn) <= 1.0 - 1e-10) {
            break;
        }
        --n;
    }
    return n;
}

double safeHemiDot(Vec3d v, Vec3d planeN) noexcept {
    const double d = dotD(v, planeN);
    return (std::fabs(d) < 1e-12) ? 1e-12 : d;
}

double limbAngleCCW(const MapRowBounds& mb, float x, float y) noexcept {
    double a = std::atan2(static_cast<double>(mb.cy - y), static_cast<double>(x - mb.cx));
    return (a < 0.0) ? (a + kTwoPi) : a;
}

struct DiscClipState {
    Vec3d prev{};
    double dp{};
    float px{};
    float py{};
};

void stepDiscClipEdge(const GeoCamera& cam, Vec3d planeN, const MapRowBounds& mb,
                      float wf, float hf, Vec3d cur, double dc, DiscClipState& st,
                      std::vector<ScanEdge>& edges, std::vector<LimbCrossing>& crossings) {
    if (st.dp > 0.0 && dc > 0.0) {
        float cx = 0.0f;
        float cy = 0.0f;
        projectDiscVec(cam, cur, planeN, wf, hf, cx, cy);
        pushScanSeg(edges, st.px, st.py, cx, cy);
        st.px = cx;
        st.py = cy;
    } else if (st.dp > 0.0 && dc < 0.0) {
        const Vec3d mid = clipPlaneMid(st.prev, st.dp, cur, dc);
        float mx = 0.0f;
        float my = 0.0f;
        projectDiscVec(cam, mid, planeN, wf, hf, mx, my);
        pushScanSeg(edges, st.px, st.py, mx, my);
        crossings.push_back(LimbCrossing{limbAngleCCW(mb, mx, my), mx, my, true});
    } else if (st.dp < 0.0 && dc > 0.0) {
        const Vec3d mid = clipPlaneMid(st.prev, st.dp, cur, dc);
        float mx = 0.0f;
        float my = 0.0f;
        projectDiscVec(cam, mid, planeN, wf, hf, mx, my);
        crossings.push_back(LimbCrossing{limbAngleCCW(mb, mx, my), mx, my, false});
        float cx = 0.0f;
        float cy = 0.0f;
        projectDiscVec(cam, cur, planeN, wf, hf, cx, cy);
        pushScanSeg(edges, mx, my, cx, cy);
        st.px = cx;
        st.py = cy;
    }
    st.prev = cur;
    st.dp = dc;
}

void collectDiscCrossings(const GeoCamera& cam, std::span<const GeoPoint> ccw,
                          Vec3d planeN, const MapRowBounds& mb, float wf, float hf,
                          std::vector<ScanEdge>& edges, std::vector<LimbCrossing>& crossings) {
    crossings.clear();
    const std::size_t n = trimmedSphereRingLen(ccw);
    if (n < 3u) {
        return;
    }
    DiscClipState st{};
    st.prev = dirFromLatLonD(ccw[n - 1u].lat, ccw[n - 1u].lon);
    st.dp = safeHemiDot(st.prev, planeN);
    if (st.dp > 0.0) {
        projectDiscVec(cam, st.prev, planeN, wf, hf, st.px, st.py);
    }
    for (std::size_t i = 0u; i < n; ++i) {
        const Vec3d cur = dirFromLatLonD(ccw[i].lat, ccw[i].lon);
        stepDiscClipEdge(cam, planeN, mb, wf, hf, cur, safeHemiDot(cur, planeN), st, edges,
                         crossings);
    }
}

void emitLimbArcEdges(std::vector<ScanEdge>& edges, const MapRowBounds& mb,
                      const LimbCrossing& a, const LimbCrossing& b) {
    double delta = b.angle - a.angle;
    if (delta < 0.0) {
        delta += kTwoPi;
    }
    const int steps = std::max(1, static_cast<int>(std::ceil(delta / (4.0 * kDeg2Rad))));
    float px = a.x;
    float py = a.y;
    for (int s = 1; s < steps; ++s) {
        const double ang = a.angle + delta * (static_cast<double>(s) / static_cast<double>(steps));
        const float nx = mb.cx + static_cast<float>(std::cos(ang)) * mb.rx;
        const float ny = mb.cy - static_cast<float>(std::sin(ang)) * mb.rx;
        pushScanSeg(edges, px, py, nx, ny);
        px = nx;
        py = ny;
    }
    pushScanSeg(edges, px, py, b.x, b.y);
}

std::size_t chooseLimbPairPhase(std::span<const LimbCrossing> crossings) noexcept {
    const std::size_t m = crossings.size();
    std::size_t evenVotes = 0u;
    std::size_t oddVotes = 0u;
    for (std::size_t i = 0u; i < m; ++i) {
        if (crossings[i].isExit && !crossings[(i + 1u) % m].isExit) {
            if ((i & 1u) == 0u) {
                ++evenVotes;
            } else {
                ++oddVotes;
            }
        }
    }
    return (oddVotes > evenVotes) ? 1u : 0u;
}

bool isGrazingPair(const LimbCrossing& a, const LimbCrossing& b) noexcept {
    return a.isExit != b.isExit &&
           std::fabs(a.x - b.x) < 1e-3f && std::fabs(a.y - b.y) < 1e-3f;
}

void cancelGrazingCrossings(std::vector<LimbCrossing>& cs) {
    std::vector<LimbCrossing> out;
    out.reserve(cs.size());
    for (const LimbCrossing& c : cs) {
        if (!out.empty() && isGrazingPair(out.back(), c)) {
            out.pop_back();
        } else {
            out.push_back(c);
        }
    }
    while (out.size() >= 2u && isGrazingPair(out.front(), out.back())) {
        out.pop_back();
        out.erase(out.begin());
    }
    cs.swap(out);
}

void emitSortedLimbArcs(std::vector<ScanEdge>& edges, std::vector<LimbCrossing>& crossings,
                        const MapRowBounds& mb) {
    cancelGrazingCrossings(crossings);
    const std::size_t m = crossings.size();
    if (m < 2u) {
        return;
    }
    std::sort(crossings.begin(), crossings.end(),
              [](const LimbCrossing& a, const LimbCrossing& b) noexcept {
                  if (a.angle != b.angle) {
                      return a.angle < b.angle;
                  }
                  return a.isExit && !b.isExit;
              });
    const std::size_t phase = chooseLimbPairPhase(crossings);
    for (std::size_t k = 0u; k + 1u < m; k += 2u) {
        emitLimbArcEdges(edges, mb, crossings[(phase + k) % m], crossings[(phase + k + 1u) % m]);
    }
}

void emitDiscRingEdges(std::vector<ScanEdge>& edges, const GeoCamera& cam,
                       std::span<const GeoPoint> ccw, const MapRowBounds& mb,
                       float wf, float hf, std::vector<LimbCrossing>& crossings) {
    const Vec3d planeN = hemiPlaneNormal(cam);
    collectDiscCrossings(cam, ccw, planeN, mb, wf, hf, edges, crossings);
    emitSortedLimbArcs(edges, crossings, mb);
}

using LonLatD = std::pair<double, double>;

void clipLonHalfPlane(std::span<const LonLatD> in, double bound, bool keepGreater,
                      std::vector<LonLatD>& out) {
    out.clear();
    if (in.empty()) {
        return;
    }
    out.reserve(in.size() + 4u);
    LonLatD prev = in.back();
    const auto side = [bound, keepGreater](double lon) noexcept {
        return keepGreater ? (lon - bound) : (bound - lon);
    };
    double dp = side(prev.first);
    for (const LonLatD& cur : in) {
        const double dc = side(cur.first);
        if (dc >= 0.0) {
            if (dp < 0.0) {
                const double t = std::clamp(dp / (dp - dc), 0.0, 1.0);
                out.emplace_back(bound, prev.second + (cur.second - prev.second) * t);
            }
            out.push_back(cur);
        } else if (dp >= 0.0) {
            const double t = std::clamp(dp / (dp - dc), 0.0, 1.0);
            out.emplace_back(bound, prev.second + (cur.second - prev.second) * t);
        }
        prev = cur;
        dp = dc;
    }
}

void pushGeoEdge(std::vector<ScanEdge>& edges, const GeoCamera& cam,
                 float lat0, float lon0, float lat1, float lon1, float wf, float hf) {
    float x0 = 0.0f, y0 = 0.0f, x1 = 0.0f, y1 = 0.0f;
    if (projectClampedGeo(cam, lat0, lon0, wf, hf, x0, y0) &&
        projectClampedGeo(cam, lat1, lon1, wf, hf, x1, y1) &&
        std::fabs(y1 - y0) > 1e-4f) {
        edges.push_back(ScanEdge{x0, y0, x1, y1});
    }
}

void emitVerticalEdge(std::vector<ScanEdge>& edges, float x, float y0, float y1) {
    if (std::fabs(y1 - y0) > 1e-4f) {
        edges.push_back(ScanEdge{x, y0, x, y1});
    }
}

void emitPlanarNormalRing(std::vector<ScanEdge>& edges, const GeoCamera& cam,
                          std::span<const GeoPoint> ccw, float wf, float hf,
                          std::vector<LonLatD>& unwrapped, std::vector<LonLatD>& shifted,
                          std::vector<LonLatD>& tmp) {
    unwrapped.clear();
    unwrapped.reserve(ccw.size());
    double uLon = wrapLonD(static_cast<double>(ccw[0].lon) - cam.centerLon);
    double pLon = ccw[0].lon;
    double minL = uLon;
    double maxL = uLon;
    unwrapped.emplace_back(uLon, ccw[0].lat);
    for (std::size_t i = 1u; i < ccw.size(); ++i) {
        uLon += wrapLonD(static_cast<double>(ccw[i].lon) - pLon);
        pLon = ccw[i].lon;
        minL = std::min(minL, uLon);
        maxL = std::max(maxL, uLon);
        unwrapped.emplace_back(uLon, ccw[i].lat);
    }
    for (int k = -1; k <= 1; ++k) {
        const double off = 360.0 * static_cast<double>(k);
        if (maxL + off < -180.0 || minL + off > 180.0) {
            continue;
        }
        shifted.clear();
        for (const LonLatD& p : unwrapped) {
            shifted.emplace_back(p.first + off, p.second);
        }
        clipLonHalfPlane(shifted, -180.0, true, tmp);
        clipLonHalfPlane(tmp, 180.0, false, shifted);
        for (std::size_t i = 0u; i < shifted.size(); ++i) {
            const LonLatD& a = shifted[i];
            const LonLatD& b = shifted[(i + 1u) % shifted.size()];
            pushGeoEdge(edges, cam, static_cast<float>(a.second),
                        static_cast<float>(wrapLonD(cam.centerLon + a.first)),
                        static_cast<float>(b.second),
                        static_cast<float>(wrapLonD(cam.centerLon + b.first)), wf, hf);
        }
    }
}

void emitMollweideDrop(std::vector<ScanEdge>& edges, const GeoCamera& cam,
                       float latFrom, double sideEdge, float southLat, float wf, float hf) {
    const int steps = std::max(1, static_cast<int>(std::ceil(std::fabs(latFrom - southLat) / 6.0f)));
    float pLat = latFrom;
    const float lonEdge = static_cast<float>(wrapLonD(cam.centerLon + sideEdge));
    for (int s = 1; s <= steps; ++s) {
        const float nLat = latFrom + (southLat - latFrom) * (static_cast<float>(s) / static_cast<float>(steps));
        pushGeoEdge(edges, cam, pLat, lonEdge, nLat, lonEdge, wf, hf);
        pLat = nLat;
    }
}

void emitPolarCapDrop(std::vector<ScanEdge>& edges, const GeoCamera& cam,
                      float latC, double sideEdge, float southLat, float southY,
                      float wf, float hf) {
    if (cam.proj == GeoProjection::Mollweide) {
        emitMollweideDrop(edges, cam, latC, sideEdge, southLat, wf, hf);
        return;
    }
    float x = 0.0f;
    float y = 0.0f;
    if (projectClampedGeo(cam, latC, static_cast<float>(wrapLonD(cam.centerLon + sideEdge)),
                          wf, hf, x, y)) {
        emitVerticalEdge(edges, x, y, southY);
    }
}

void emitPlanarAntarcticaRing(std::vector<ScanEdge>& edges, const GeoCamera& cam,
                              std::span<const GeoPoint> ccw, float wf, float hf) {
    const float southLat = (cam.proj == GeoProjection::Mercator) ? -85.0f : -90.0f;
    float dummyX = 0.0f;
    float southY = hf;
    projectClampedGeo(cam, southLat, static_cast<float>(cam.centerLon), wf, hf, dummyX, southY);
    const std::size_t n = ccw.size();
    for (std::size_t i = 0u; i < n; ++i) {
        const GeoPoint& a = ccw[i];
        const GeoPoint& b = ccw[(i + 1u) % n];
        if (isSpuriousPolarChord(a, b)) {
            float xa = 0.0f, ya = 0.0f, xb = 0.0f, yb = 0.0f;
            if (projectClampedGeo(cam, a.lat, a.lon, wf, hf, xa, ya)) emitVerticalEdge(edges, xa, ya, southY);
            if (projectClampedGeo(cam, b.lat, b.lon, wf, hf, xb, yb)) emitVerticalEdge(edges, xb, yb, southY);
            continue;
        }
        const double ra = wrapLonD(static_cast<double>(a.lon) - cam.centerLon);
        const double rb = wrapLonD(static_cast<double>(b.lon) - cam.centerLon);
        if (std::fabs(rb - ra) <= 180.0) {
            pushGeoEdge(edges, cam, a.lat, a.lon, b.lat, b.lon, wf, hf);
            continue;
        }
        const bool exitEast = ra >= 0.0;
        const double denom = exitEast ? ((rb + 360.0) - ra) : ((rb - 360.0) - ra);
        const double t = std::clamp(((exitEast ? 180.0 : -180.0) - ra) / denom, 0.0, 1.0);
        const float latC = static_cast<float>(a.lat + (b.lat - a.lat) * t);
        const double edge = exitEast ? 179.999 : -179.999;
        pushGeoEdge(edges, cam, a.lat, a.lon, latC, static_cast<float>(wrapLonD(cam.centerLon + edge)), wf, hf);
        emitPolarCapDrop(edges, cam, latC, edge, southLat, southY, wf, hf);
        emitPolarCapDrop(edges, cam, latC, -edge, southLat, southY, wf, hf);
        pushGeoEdge(edges, cam, latC, static_cast<float>(wrapLonD(cam.centerLon - edge)), b.lat, b.lon, wf, hf);
    }
}

void buildScanEdgeBuckets(std::span<const ScanEdge> edges, unsigned h,
                          std::vector<ActiveEdge>& pool,
                          std::vector<std::vector<std::size_t>>& buckets,
                          unsigned& outMinY, unsigned& outMaxY) {
    buckets.assign(h, {});
    pool.clear();
    pool.reserve(edges.size());
    outMinY = h;
    outMaxY = 0u;
    const auto ih = static_cast<int>(h);
    for (const ScanEdge& e : edges) {
        const float yLo = (e.y0 < e.y1) ? e.y0 : e.y1;
        const float yHi = (e.y0 < e.y1) ? e.y1 : e.y0;
        const float xLo = (e.y0 < e.y1) ? e.x0 : e.x1;
        const float xHi = (e.y0 < e.y1) ? e.x1 : e.x0;
        const int y0 = std::max(0, static_cast<int>(std::ceil(yLo - 0.5f)));
        const int y1 = std::min(ih, static_cast<int>(std::ceil(yHi - 0.5f)));
        if (y0 >= y1) {
            continue;
        }
        const float dxDy = (xHi - xLo) / (yHi - yLo);
        const float curX = xLo + (static_cast<float>(y0) + 0.5f - yLo) * dxDy;
        const std::size_t id = pool.size();
        pool.push_back(ActiveEdge{y1, curX, dxDy});
        buckets[static_cast<std::size_t>(y0)].push_back(id);
        outMinY = std::min(outMinY, static_cast<unsigned>(y0));
        outMaxY = std::max(outMaxY, static_cast<unsigned>(y1));
    }
}

void paintEvenOddRow(HoloFb& fb, unsigned y, unsigned clipX0, unsigned clipX1,
                     Rgb8 fill, std::vector<float>& xs) {
    std::sort(xs.begin(), xs.end());
    for (std::size_t k = 0u; k + 1u < xs.size(); k += 2u) {
        const int sx0 = std::max(static_cast<int>(clipX0), static_cast<int>(std::ceil(xs[k] - 0.5f)));
        const int sx1 = std::min(static_cast<int>(clipX1), static_cast<int>(std::floor(xs[k + 1u] - 0.5f)) + 1);
        if (sx0 < sx1) {
            fb.blendSpanOver(y, static_cast<unsigned>(sx0), static_cast<unsigned>(sx1), fill, 256u);
        }
    }
}

void fillScanEdgesEvenOdd(HoloFb& fb, std::span<const ScanEdge> edges,
                          const MapRowBounds& mb, Rgb8 fill) {
    if (edges.empty()) {
        return;
    }
    std::vector<ActiveEdge> pool;
    std::vector<std::vector<std::size_t>> buckets;
    unsigned minY = 0u;
    unsigned maxY = 0u;
    buildScanEdgeBuckets(edges, fb.height(), pool, buckets, minY, maxY);
    if (minY >= maxY) {
        return;
    }
    std::vector<std::size_t> active;
    std::vector<float> xs;
    for (unsigned y = minY; y < maxY; ++y) {
        const auto& b = buckets[y];
        active.insert(active.end(), b.begin(), b.end());
        xs.clear();
        std::size_t writeIdx = 0u;
        for (std::size_t id : active) {
            ActiveEdge& ae = pool[id];
            if (static_cast<int>(y) < ae.endY) {
                xs.push_back(ae.curX);
                ae.curX += ae.dxDy;
                active[writeIdx++] = id;
            }
        }
        active.resize(writeIdx);
        unsigned cx0 = 0u;
        unsigned cx1 = 0u;
        if (xs.size() >= 2u && rowClipSpan(mb, y, fb.width(), cx0, cx1)) {
            paintEvenOddRow(fb, y, cx0, cx1, fill, xs);
        }
    }
}

bool sameCoastPt(GeoPoint a, GeoPoint b) noexcept {
    return std::fabs(a.lat - b.lat) < 0.05f &&
           std::fabs(wrapLonD(static_cast<double>(a.lon) - b.lon)) < 0.05;
}

bool tryAttachOpenChain(std::vector<GeoPoint>& chain, std::span<const GeoPoint> seg) {
    const GeoPoint tail = chain.back();
    if (sameCoastPt(tail, seg.front())) {
        chain.insert(chain.end(), seg.begin() + 1, seg.end());
        return true;
    }
    if (sameCoastPt(tail, seg.back())) {
        for (std::size_t k = seg.size() - 1u; k > 0u; --k) {
            chain.push_back(seg[k - 1u]);
        }
        return true;
    }
    return false;
}

void extendOpenChain(std::vector<GeoPoint>& chain, std::span<const GeoPolyline> coasts,
                     std::span<const std::size_t> openIdx, std::vector<bool>& used) {
    bool grew = true;
    while (grew && !isClosedRing(chain)) {
        grew = false;
        for (std::size_t idx : openIdx) {
            if (!used[idx] && tryAttachOpenChain(chain, coasts[idx].pts)) {
                used[idx] = true;
                grew = true;
                break;
            }
        }
    }
}

void stitchOpenCoastRings(std::span<const GeoPolyline> coasts,
                          std::vector<std::vector<GeoPoint>>& outRings) {
    std::vector<std::size_t> openIdx;
    for (std::size_t i = 0u; i < coasts.size(); ++i) {
        if (coasts[i].pts.size() >= 2u && !isClosedRing(coasts[i].pts)) {
            openIdx.push_back(i);
        }
    }
    if (openIdx.size() < 2u) {
        return;
    }
    std::sort(openIdx.begin(), openIdx.end(), [&](std::size_t a, std::size_t b) noexcept {
        return coasts[a].pts.size() > coasts[b].pts.size();
    });
    std::vector<bool> used(coasts.size(), false);
    for (std::size_t seed : openIdx) {
        if (used[seed]) {
            continue;
        }
        used[seed] = true;
        std::vector<GeoPoint> chain(coasts[seed].pts.begin(), coasts[seed].pts.end());
        extendOpenChain(chain, coasts, openIdx, used);
        if (isClosedRing(chain)) {
            outRings.push_back(std::move(chain));
        }
    }
}

struct LandRingScratch {
    std::vector<GeoPoint> ccw;
    std::vector<LimbCrossing> crossings;
    std::vector<LonLatD> unwrapped;
    std::vector<LonLatD> shifted;
    std::vector<LonLatD> tmp;
};

void emitLandRingForProj(std::vector<ScanEdge>& edges, const GeoCamera& cam,
                         std::span<const GeoPoint> pts, const MapRowBounds& mb,
                         float wf, float hf, LandRingScratch& sc) {
    double totalDlon = 0.0;
    double meanLat = 0.0;
    canonicalizeRingCCW(pts, sc.ccw, totalDlon, meanLat);
    if (isDiscProj(cam.proj)) {
        emitDiscRingEdges(edges, cam, sc.ccw, mb, wf, hf, sc.crossings);
    } else if (std::fabs(totalDlon) > 180.0 && meanLat < -55.0) {
        emitPlanarAntarcticaRing(edges, cam, sc.ccw, wf, hf);
    } else if (std::fabs(totalDlon) <= 180.0) {
        emitPlanarNormalRing(edges, cam, sc.ccw, wf, hf, sc.unwrapped, sc.shifted, sc.tmp);
    }
}

void fillGeoLandRings(HoloFb& fb, const GeoCamera& cam,
                      std::span<const GeoPolyline> coasts, Rgb8 landFill) {
    const float wf = static_cast<float>(fb.width());
    const float hf = static_cast<float>(fb.height());
    const MapRowBounds mb = computeMapBounds(cam, wf, hf);
    std::vector<ScanEdge> edges;
    LandRingScratch sc{};
    for (const GeoPolyline& poly : coasts) {
        if (isClosedRing(poly.pts) && polyVisibleOnOrtho(poly, cam)) {
            emitLandRingForProj(edges, cam, poly.pts, mb, wf, hf, sc);
        }
    }
    std::vector<std::vector<GeoPoint>> stitched;
    stitchOpenCoastRings(coasts, stitched);
    for (const auto& ring : stitched) {
        emitLandRingForProj(edges, cam, ring, mb, wf, hf, sc);
    }
    fillScanEdgesEvenOdd(fb, edges, mb, landFill);
}

void fillMollweideOcean(HoloFb& fb, const GeoCamera& cam, Rgb8 ocean, Rgb8 borderInk, float dpi) {
    const float wf = static_cast<float>(fb.width());
    const float hf = static_cast<float>(fb.height());
    const MapRowBounds mb = computeMapBounds(cam, wf, hf);
    const int y0 = std::max(0, static_cast<int>(std::floor(mb.cy - mb.ry)));
    const int y1 = std::min(static_cast<int>(fb.height()) - 1, static_cast<int>(std::ceil(mb.cy + mb.ry)));
    for (int y = y0; y <= y1; ++y) {
        const float ny = (static_cast<float>(y) + 0.5f - mb.cy) / mb.ry;
        if (ny * ny < 1.0f) {
            const float dx = mb.rx * std::sqrt(1.0f - ny * ny);
            const auto sx0 = static_cast<unsigned>(std::max(0, static_cast<int>(std::ceil(mb.cx - dx))));
            const auto sx1 = static_cast<unsigned>(std::clamp(
                static_cast<int>(std::floor(mb.cx + dx)) + 1, 0, static_cast<int>(fb.width())));
            fb.blendSpanOver(static_cast<unsigned>(y), sx0, sx1, ocean, 256u);
        }
    }
    std::array<float, 144> rim{};
    for (std::size_t i = 0; i < 72u; ++i) {
        const double a = kTwoPi * static_cast<double>(i) / 72.0;
        rim[i * 2u] = mb.cx + static_cast<float>(std::cos(a)) * mb.rx;
        rim[i * 2u + 1u] = mb.cy - static_cast<float>(std::sin(a)) * mb.ry;
    }
    penPolylineAA(fb, rim, borderInk, PenNib::Fine, 0.72f, true, dpi);
}

void fillRectOcean(HoloFb& fb, const GeoCamera& cam, float maxLat, Rgb8 ocean,
                   Rgb8 borderInk, float dpi) {
    const float wf = static_cast<float>(fb.width());
    const float hf = static_cast<float>(fb.height());
    const float lonL = static_cast<float>(wrapLonD(cam.centerLon - 179.98));
    const float lonR = static_cast<float>(wrapLonD(cam.centerLon + 179.98));
    float x0 = 0.0f, y0 = 0.0f, x1 = 0.0f, y1 = 0.0f;
    projectGeo(cam, maxLat, lonL, wf, hf, x0, y0);
    projectGeo(cam, -maxLat, lonR, wf, hf, x1, y1);
    const int rx0 = static_cast<int>(std::floor(std::min(x0, x1)));
    const int ry0 = static_cast<int>(std::floor(std::min(y0, y1)));
    const int rw = static_cast<int>(std::ceil(std::max(x0, x1))) - rx0;
    const int rh = static_cast<int>(std::ceil(std::max(y0, y1))) - ry0;
    fb.fillRect(rx0, ry0, rw, rh, ocean, 1.0f);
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
    const Rgb8 ocean = oceanColor(pal);
    if (isDiscProj(cam.proj)) {
        const float r = std::min(wf, hf) * 0.44f * zoom;
        penDiscAA(fb, wf * 0.5f, hf * 0.5f, r, ocean, 1.0f);
    } else if (cam.proj == GeoProjection::Mollweide) {
        fillMollweideOcean(fb, cam, ocean, pal.inkSecondary, dpi);
    } else if (cam.proj == GeoProjection::Mercator) {
        fillRectOcean(fb, cam, 85.0f, ocean, pal.inkSecondary, dpi);
    } else {
        fillRectOcean(fb, cam, 90.0f, ocean, pal.inkSecondary, dpi);
    }
}

float interpSunDotCell(float d00, float d01, float d10, float d11,
                       float tx, float ty) noexcept {
    const float w00 = std::isfinite(d00) ? (1.0f - tx) * (1.0f - ty) : 0.0f;
    const float w01 = std::isfinite(d01) ? tx * (1.0f - ty) : 0.0f;
    const float w10 = std::isfinite(d10) ? (1.0f - tx) * ty : 0.0f;
    const float w11 = std::isfinite(d11) ? tx * ty : 0.0f;
    const float wSum = w00 + w01 + w10 + w11;
    if (wSum <= 1e-6f) {
        return 1.0f;
    }
    const float acc = (w00 > 0.0f ? w00 * d00 : 0.0f) + (w01 > 0.0f ? w01 * d01 : 0.0f) +
                      (w10 > 0.0f ? w10 * d10 : 0.0f) + (w11 > 0.0f ? w11 * d11 : 0.0f);
    return acc / wSum;
}

void fillSolarDotGrid(const GeoCamera& cam, float wf, float hf, Vec3d sun,
                      std::array<float, kTermGridW * kTermGridH>& dots) noexcept {
    const float nanVal = std::numeric_limits<float>::quiet_NaN();
    for (unsigned gy = 0u; gy < kTermGridH; ++gy) {
        const float y = hf * static_cast<float>(gy) / static_cast<float>(kTermGridH - 1u);
        for (unsigned gx = 0u; gx < kTermGridW; ++gx) {
            const float x = wf * static_cast<float>(gx) / static_cast<float>(kTermGridW - 1u);
            float lat = 0.0f;
            float lon = 0.0f;
            dots[gy * kTermGridW + gx] = unprojectGeo(cam, x, y, wf, hf, lat, lon)
                                             ? static_cast<float>(dotD(dirFromLatLonD(lat, lon), sun))
                                             : nanVal;
        }
    }
}

struct TermHatchStyle {
    float spacing{};
    float invSpacing{};
    float diagStep{};
    float cutoff{};
    float fracCut{};
    float peak{};
    float aScale{};
    Rgb8 ink{};
};

void stampNightHatchRow(std::uint8_t* row, unsigned x0, unsigned x1, unsigned y,
                        float wf, const std::array<float, kTermGridW * kTermGridH>& dots,
                        unsigned gy0, float ty, const TermHatchStyle& st) noexcept {
    const float fy = static_cast<float>(y) + 0.5f;
    const float gxScale = static_cast<float>(kTermGridW - 1u) / wf;
    float f = ((static_cast<float>(x0) + 0.5f + fy) * kInvSqrt2 - 0.5f) * st.invSpacing;
    f -= std::floor(f);
    if (f >= 1.0f) f = 0.0f;
    const unsigned rOff0 = gy0 * kTermGridW;
    const unsigned rOff1 = rOff0 + kTermGridW;
    std::uint8_t* px = row + static_cast<std::size_t>(x0) * 4u;
    for (unsigned x = x0; x < x1; ++x, px += 4u) {
        const float dFrac = std::min(f, 1.0f - f);
        if (dFrac < st.fracCut) {
            const float gxf = std::clamp((static_cast<float>(x) + 0.5f) * gxScale,
                                         0.0f, static_cast<float>(kTermGridW - 2u));
            const auto gx0 = static_cast<unsigned>(gxf);
            const float sunDot = interpSunDotCell(
                dots[rOff0 + gx0], dots[rOff0 + gx0 + 1u],
                dots[rOff1 + gx0], dots[rOff1 + gx0 + 1u], gxf - static_cast<float>(gx0), ty);
            if (sunDot <= 0.0f) {
                const float cov = std::min(st.cutoff - dFrac * st.spacing, st.peak);
                const auto a256 = std::min(static_cast<std::uint32_t>(cov * st.aScale + 0.5f), 256u);
                if (a256 != 0u) simd::blendPxOver(px, st.ink, a256);
            }
        }
        f += st.diagStep;
        if (f >= 1.0f) f -= 1.0f;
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
        const Vec3d v{u1.x * std::cos(th) + u2.x * std::sin(th),
                      u1.y * std::cos(th) + u2.y * std::sin(th),
                      u1.z * std::cos(th) + u2.z * std::sin(th)};
        latLonFromDirD(v, ring[i].lat, ring[i].lon);
    }
    strokeGeoTrackPen(fb, cam, ring, ink, PenNib::Fine, DashPattern::dashShort(), 0.72f, dpi);
}

void drawGeoSolarTerminatorPen(HoloFb& fb, const GeoCamera& cam, Vec3d sun,
                               const DraftingPalette& pal, float dpi) {
    const float wf = static_cast<float>(fb.width());
    const float hf = static_cast<float>(fb.height());
    std::array<float, kTermGridW * kTermGridH> dots{};
    fillSolarDotGrid(cam, wf, hf, sun, dots);
    const MapRowBounds mb = computeMapBounds(cam, wf, hf);
    const float spacing = 5.0f * dpi;
    const float invSpacing = 1.0f / spacing;
    const float hw = penHalfWidth(PenNib::Hairline, dpi);
    const float cutoff = hw + 0.5f;
    const TermHatchStyle st{spacing, invSpacing, kInvSqrt2 * invSpacing, cutoff,
                            cutoff * invSpacing, std::min(1.0f, 2.0f * hw), 0.13f * 256.0f,
                            pal.ink};
    const float gyScale = static_cast<float>(kTermGridH - 1u) / hf;
    const std::size_t rowStride = static_cast<std::size_t>(fb.width()) * 4u;
    std::uint8_t* row = fb.pixelsMut().data();
    for (unsigned y = 0u; y < fb.height(); ++y, row += rowStride) {
        unsigned x0 = 0u;
        unsigned x1 = 0u;
        if (!rowClipSpan(mb, y, fb.width(), x0, x1)) continue;
        const float gyf = std::clamp((static_cast<float>(y) + 0.5f) * gyScale,
                                     0.0f, static_cast<float>(kTermGridH - 2u));
        const auto gy0 = static_cast<unsigned>(gyf);
        stampNightHatchRow(row, x0, x1, y, wf, dots, gy0, gyf - static_cast<float>(gy0), st);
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
    if (isDiscProj(cam.proj)) {
        const float wf = static_cast<float>(fb.width());
        const float hf = static_cast<float>(fb.height());
        const float r = std::min(wf, hf) * 0.44f * static_cast<float>(std::clamp(cam.zoom, 0.25, 32.0));
        penRingAA(fb, wf * 0.5f, hf * 0.5f, r, pal.ink, PenNib::Medium, 0.94f, dpi);
    }
}

// --- Geodesic Tangent Basis Helpers ---

void makeTangentBasis(Vec3d center, Vec3d& outU, Vec3d& outV) noexcept {
    const Vec3d ref = (std::fabs(center.z) < 0.9) ? Vec3d{0.0, 0.0, 1.0} : Vec3d{1.0, 0.0, 0.0};
    outU = normalizeD(crossD(ref, center));
    outV = crossD(center, outU);
}

Vec3d geodesicOffsetDir(Vec3d center, Vec3d u, Vec3d v, double rRad, double angRad) noexcept {
    const double sr = std::sin(rRad);
    const double cr = std::cos(rRad);
    const double ca = std::cos(angRad) * sr;
    const double sa = std::sin(angRad) * sr;
    return normalizeD(Vec3d{center.x * cr + u.x * ca + v.x * sa,
                            center.y * cr + u.y * ca + v.y * sa,
                            center.z * cr + u.z * ca + v.z * sa});
}

bool clipRadarVertexToDisc(const GeoCamera& cam, Vec3d center, Vec3d edge,
                           Vec3d front, float minZ, float wf, float hf,
                           float& outX, float& outY) noexcept {
    if (cam.proj == GeoProjection::OrthographicGlobe) {
        const double dc = dotD(center, front) - static_cast<double>(minZ);
        if (dc < 0.0) {
            return false;
        }
        const double de = dotD(edge, front) - static_cast<double>(minZ);
        const Vec3d p = (de < 0.0) ? clipPlaneMid(center, dc, edge, de) : edge;
        return projectOrthoDir(cam, p, front, wf, hf, outX, outY);
    }
    float lat = 0.0f;
    float lon = 0.0f;
    latLonFromDirD(edge, lat, lon);
    if (cam.proj == GeoProjection::PolarNorth || cam.proj == GeoProjection::PolarSouth) {
        const bool north = (cam.proj == GeoProjection::PolarNorth);
        const double sgn = north ? 1.0 : -1.0;
        const float minLat = polarEdgeInsetLat(cam, wf, hf, 0.9f);
        float cLat = 0.0f;
        float cLon = 0.0f;
        latLonFromDirD(center, cLat, cLon);
        const double dc = sgn * static_cast<double>(cLat) - static_cast<double>(minLat);
        if (dc < 0.0) {
            return false;
        }
        const double de = sgn * static_cast<double>(lat) - static_cast<double>(minLat);
        if (de < 0.0) {
            const double t = std::clamp(dc / (dc - de), 0.0, 1.0);
            lat = static_cast<float>(sgn * static_cast<double>(minLat));
            lon = static_cast<float>(cLon + wrapLonD(static_cast<double>(lon) - cLon) * t);
        }
    }
    return projectGeo(cam, lat, lon, wf, hf, outX, outY);
}

void drawGeoSweepWedge(HoloFb& fb, const GeoCamera& cam, Vec3d center, Vec3d u, Vec3d v,
                       double rRad, float sweepRad, Rgb8 accent) {
    const float wf = static_cast<float>(fb.width());
    const float hf = static_cast<float>(fb.height());
    const Vec3d front = dirFromLatLonD(cam.centerLat, cam.centerLon);
    const float minZ = discEdgeInsetMinZ(cam, wf, hf, 0.9f);
    float cx = 0.0f;
    float cy = 0.0f;
    if (!clipRadarVertexToDisc(cam, center, center, front, minZ, wf, hf, cx, cy)) {
        return;
    }
    constexpr int kSlices = 10;
    constexpr float kWedgeSpan = 0.68f;
    for (int s = 0; s < kSlices; ++s) {
        const float t0 = static_cast<float>(s) / static_cast<float>(kSlices);
        const float t1 = static_cast<float>(s + 1) / static_cast<float>(kSlices);
        const double a0 = static_cast<double>(sweepRad - kWedgeSpan * (1.0f - t0));
        const double a1 = static_cast<double>(sweepRad - kWedgeSpan * (1.0f - t1));
        float x0 = 0.0f, y0 = 0.0f, x1 = 0.0f, y1 = 0.0f;
        if (!clipRadarVertexToDisc(cam, center, geodesicOffsetDir(center, u, v, rRad, a0), front, minZ, wf, hf, x0, y0) ||
            !clipRadarVertexToDisc(cam, center, geodesicOffsetDir(center, u, v, rRad, a1), front, minZ, wf, hf, x1, y1)) {
            continue;
        }
        if (!isDiscProj(cam.proj) &&
            (std::hypot(x0 - cx, y0 - cy) > wf * 0.4f || std::hypot(x1 - x0, y1 - y0) > wf * 0.4f)) {
            continue;
        }
        const float mid = 0.5f * (t0 + t1);
        fb.fillTriangle(cx, cy, x0, y0, x1, y1, accent, 0.015f + 0.095f * (mid * mid));
    }
}

bool insideDiscSafe(const GeoCamera& cam, float wf, float hf, float x, float y, float inset) noexcept {
    float cx = 0.0f;
    float cy = 0.0f;
    float rad = 0.0f;
    if (!orthoGlobeDisc(cam, wf, hf, cx, cy, rad)) {
        return true;
    }
    return std::hypot(x - cx, y - cy) <= std::max(0.0f, rad - inset);
}

void drawCorridorArrow(HoloFb& fb, const GeoCamera& cam, Vec3d va, Vec3d vb,
                       Rgb8 ink, PenNib nib, float alpha, float dpi) {
    const float wf = static_cast<float>(fb.width());
    const float hf = static_cast<float>(fb.height());
    float laA = 0.0f, loA = 0.0f, laM = 0.0f, loM = 0.0f, laB = 0.0f, loB = 0.0f;
    latLonFromDirD(slerpUnitD(va, vb, 0.675), laA, loA);
    latLonFromDirD(slerpUnitD(va, vb, 0.700), laM, loM);
    latLonFromDirD(slerpUnitD(va, vb, 0.725), laB, loB);
    float xA = 0.0f, yA = 0.0f, xM = 0.0f, yM = 0.0f, xB = 0.0f, yB = 0.0f;
    if (!projectClampedGeo(cam, laA, loA, wf, hf, xA, yA) ||
        !projectClampedGeo(cam, laM, loM, wf, hf, xM, yM) ||
        !projectClampedGeo(cam, laB, loB, wf, hf, xB, yB)) {
        return;
    }
    if (crossesMapSeam(cam, loA, loB, xA, yA, xB, yB, wf, hf)) {
        return;
    }
    const float dx = xB - xA;
    const float dy = yB - yA;
    const float len = std::hypot(dx, dy);
    if (len < 2.0f) {
        return;
    }
    const float tx = dx / len;
    const float ty = dy / len;
    const float wing = 6.5f * dpi;
    const float c = std::cos(static_cast<float>(28.0 * kDeg2Rad));
    const float s = std::sin(static_cast<float>(28.0 * kDeg2Rad));
    const float w1x = xM - wing * (tx * c - ty * s);
    const float w1y = yM - wing * (ty * c + tx * s);
    const float w2x = xM - wing * (tx * c + ty * s);
    const float w2y = yM - wing * (ty * c - tx * s);
    const float inset = penHalfWidth(nib, dpi) + 0.75f;
    if (insideDiscSafe(cam, wf, hf, xM, yM, inset) &&
        insideDiscSafe(cam, wf, hf, w1x, w1y, inset) &&
        insideDiscSafe(cam, wf, hf, w2x, w2y, inset)) {
        penLineAA(fb, xM, yM, w1x, w1y, ink, nib, alpha, dpi);
        penLineAA(fb, xM, yM, w2x, w2y, ink, nib, alpha, dpi);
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

float projectEquirectGrid(const GeoCamera& cam, const float* grid, unsigned rows, unsigned cols,
                           unsigned vRows, unsigned vCols, float wf, float hf,
                           std::vector<float>& outContourGrid) {
    const double latC = std::clamp(cam.centerLat, -85.0, 85.0);
    const double lonC = wrapLonD(cam.centerLon);
    const double zoom = std::clamp(cam.zoom, 0.25, 32.0);
    const double unit = std::min(static_cast<double>(wf) / 360.0,
                                 static_cast<double>(hf) / 180.0) * zoom;
    const double invUnit = 1.0 / unit;
    float minFinite = std::numeric_limits<float>::infinity();
    for (unsigned vr = 0u; vr < vRows; ++vr) {
        const double y = static_cast<double>(hf) * vr / static_cast<double>(vRows - 1u);
        const double lat = latC + (static_cast<double>(hf) * 0.5 - y) * invUnit;
        if (lat < -90.0 || lat > 90.0) continue;
        const auto flat = static_cast<float>(lat);
        const std::size_t rowOff = static_cast<std::size_t>(vr) * vCols;
        for (unsigned vc = 0u; vc < vCols; ++vc) {
            const double x = static_cast<double>(wf) * vc / static_cast<double>(vCols - 1u);
            const double dlon = (x - static_cast<double>(wf) * 0.5) * invUnit;
            if (std::fabs(dlon) > 180.0) continue;
            const float val = sampleGeoScalarBilinear(
                grid, rows, cols, flat, static_cast<float>(wrapLonD(lonC + dlon)));
            if (std::isfinite(val)) {
                outContourGrid[rowOff + vc] = val;
                minFinite = std::min(minFinite, val);
            }
        }
    }
    return minFinite;
}

float projectMercatorGrid(const GeoCamera& cam, const float* grid, unsigned rows, unsigned cols,
                          unsigned vRows, unsigned vCols, float wf, float hf,
                          std::vector<float>& outContourGrid) {
    const double latC = std::clamp(cam.centerLat, -85.0, 85.0);
    const double lonC = wrapLonD(cam.centerLon);
    const double zoom = std::clamp(cam.zoom, 0.25, 32.0);
    const double maxM = std::asinh(std::tan(85.0 * kDeg2Rad));
    const double world = std::min(static_cast<double>(wf),
                                  static_cast<double>(hf) * (kPi / maxM)) * zoom;
    const double invSx = 360.0 / world;
    const double invSy = kTwoPi / world;
    const double centerYOff = std::asinh(std::tan(std::clamp(latC, -kMaxMercLat, kMaxMercLat) * kDeg2Rad));
    float minFinite = std::numeric_limits<float>::infinity();
    for (unsigned vr = 0u; vr < vRows; ++vr) {
        const double y = static_cast<double>(hf) * vr / static_cast<double>(vRows - 1u);
        const double ny = centerYOff + (static_cast<double>(hf) * 0.5 - y) * invSy;
        const double lat = std::atan(std::sinh(ny)) * kRad2Deg;
        if (std::fabs(lat) > 85.15) continue;
        const auto flat = static_cast<float>(std::clamp(lat, -kMaxMercLat, kMaxMercLat));
        const std::size_t rowOff = static_cast<std::size_t>(vr) * vCols;
        for (unsigned vc = 0u; vc < vCols; ++vc) {
            const double x = static_cast<double>(wf) * vc / static_cast<double>(vCols - 1u);
            const double dlon = (x - static_cast<double>(wf) * 0.5) * invSx;
            if (std::fabs(dlon) > 180.0) continue;
            const float val = sampleGeoScalarBilinear(
                grid, rows, cols, flat, static_cast<float>(wrapLonD(lonC + dlon)));
            if (std::isfinite(val)) {
                outContourGrid[rowOff + vc] = val;
                minFinite = std::min(minFinite, val);
            }
        }
    }
    return minFinite;
}

float projectViewportScalarGrid(const HoloFb& fb, const GeoCamera& cam,
                                const float* grid, unsigned rows, unsigned cols,
                                unsigned vRows, unsigned vCols,
                                std::vector<float>& outContourGrid) {
    const float wf = static_cast<float>(fb.width());
    const float hf = static_cast<float>(fb.height());
    const float nanVal = std::numeric_limits<float>::quiet_NaN();
    outContourGrid.assign(static_cast<std::size_t>(vRows) * vCols, nanVal);
    if (cam.proj == GeoProjection::Equirectangular) {
        return projectEquirectGrid(cam, grid, rows, cols, vRows, vCols, wf, hf, outContourGrid);
    }
    if (cam.proj == GeoProjection::Mercator) {
        return projectMercatorGrid(cam, grid, rows, cols, vRows, vCols, wf, hf, outContourGrid);
    }
    float minFinite = std::numeric_limits<float>::infinity();
    for (unsigned vr = 0u; vr < vRows; ++vr) {
        const float y = hf * static_cast<float>(vr) / static_cast<float>(vRows - 1u);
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

bool orthoGlobeDisc(const GeoCamera& cam, float fbW, float fbH,
                    float& outCx, float& outCy, float& outRadius) noexcept {
    if (cam.proj != GeoProjection::OrthographicGlobe ||
        !std::isfinite(fbW) || !std::isfinite(fbH) || fbW <= 0.0f || fbH <= 0.0f) {
        return false;
    }
    const float zoom = static_cast<float>(std::clamp(cam.zoom, 0.25, 32.0));
    outCx = fbW * 0.5f;
    outCy = fbH * 0.5f;
    outRadius = std::min(fbW, fbH) * 0.44f * zoom;
    return true;
}

bool slerpGeoPoint(float lat0, float lon0, float lat1, float lon1, float t,
                   float& outLat, float& outLon) noexcept {
    if (!std::isfinite(lat0) || !std::isfinite(lon0) ||
        !std::isfinite(lat1) || !std::isfinite(lon1) || !std::isfinite(t)) {
        return false;
    }
    const Vec3d va = dirFromLatLonD(lat0, lon0);
    const Vec3d vb = dirFromLatLonD(lat1, lon1);
    const Vec3d p = slerpUnitD(va, vb, std::clamp(static_cast<double>(t), 0.0, 1.0));
    latLonFromDirD(p, outLat, outLon);
    return true;
}

void drawGeoRangeCirclePen(HoloFb& fb, const GeoCamera& cam,
                           float lat, float lon, float radiusDeg,
                           Rgb8 ink, PenNib nib,
                           const DashPattern& pattern,
                           float alpha, float dpiScale) {
    if (fb.empty() || !std::isfinite(lat) || !std::isfinite(lon) ||
        !std::isfinite(radiusDeg) || radiusDeg <= 0.0f ||
        !std::isfinite(alpha) || alpha <= 0.005f) {
        return;
    }
    const float dpi = std::clamp(dpiScale, 0.75f, 4.0f);
    const Vec3d center = dirFromLatLonD(lat, lon);
    Vec3d u{};
    Vec3d v{};
    makeTangentBasis(center, u, v);
    const double rRad = std::clamp(static_cast<double>(radiusDeg), 0.05, 179.0) * kDeg2Rad;
    std::array<GeoPoint, 49> ring{};
    for (std::size_t i = 0u; i < ring.size(); ++i) {
        const double ang = kTwoPi * static_cast<double>(i) / 48.0;
        latLonFromDirD(geodesicOffsetDir(center, u, v, rRad, ang), ring[i].lat, ring[i].lon);
    }
    const float inset = penHalfWidth(nib, dpi) + 0.65f;
    strokeGeoTrackPen(fb, cam, ring, ink, nib, pattern, alpha, dpi, inset);
}

bool validRadarArgs(const HoloFb& fb, float lat, float lon, float radiusDeg,
                    float sweepRad) noexcept {
    if (fb.empty() || !std::isfinite(lat) || !std::isfinite(lon)) {
        return false;
    }
    return std::isfinite(radiusDeg) && std::isfinite(sweepRad) && radiusDeg > 0.0f;
}

void strokeGeodesicSpoke(HoloFb& fb, const GeoCamera& cam, Vec3d center, Vec3d u, Vec3d v,
                         double rRad, double ang, Rgb8 ink, PenNib nib, float alpha, float dpi) {
    std::array<GeoPoint, 17> spoke{};
    for (std::size_t s = 0u; s < spoke.size(); ++s) {
        const double sr = rRad * (static_cast<double>(s) / 16.0);
        latLonFromDirD(geodesicOffsetDir(center, u, v, sr, ang), spoke[s].lat, spoke[s].lon);
    }
    strokeGeoTrackPen(fb, cam, spoke, ink, nib, DashPattern::solid(), alpha, dpi,
                      penHalfWidth(nib, dpi) + 0.65f);
}

void drawGeoRadarRings(HoloFb& fb, const GeoCamera& cam, float lat, float lon,
                       float radiusDeg, const DraftingPalette& pal, float dpi) {
    constexpr std::array<float, 3> kRingFracs{0.34f, 0.67f, 1.0f};
    for (std::size_t i = 0u; i < kRingFracs.size(); ++i) {
        const bool outer = (i == 2u);
        drawGeoRangeCirclePen(fb, cam, lat, lon, radiusDeg * kRingFracs[i],
                              outer ? pal.inkSecondary : pal.inkMuted,
                              outer ? PenNib::Fine : PenNib::Hairline,
                              outer ? DashPattern::dashLong() : DashPattern::dashShort(),
                              outer ? 0.78f : 0.55f, dpi);
    }
}

void drawGeoRadarSweepPen(HoloFb& fb, const GeoCamera& cam,
                          float lat, float lon, float radiusDeg,
                          float sweepRad, const DraftingPalette& pal,
                          float dpiScale) {
    if (!validRadarArgs(fb, lat, lon, radiusDeg, sweepRad)) {
        return;
    }
    const float dpi = std::clamp(dpiScale, 0.75f, 4.0f);
    const Vec3d center = dirFromLatLonD(lat, lon);
    Vec3d u{};
    Vec3d v{};
    makeTangentBasis(center, u, v);
    const double rRad = std::clamp(static_cast<double>(radiusDeg), 0.1, 179.0) * kDeg2Rad;
    drawGeoSweepWedge(fb, cam, center, u, v, rRad, sweepRad, pal.accent);
    drawGeoRadarRings(fb, cam, lat, lon, radiusDeg, pal, dpi);
    for (int k = 0; k < 10; ++k) {
        strokeGeodesicSpoke(fb, cam, center, u, v, rRad, kTwoPi * static_cast<double>(k) / 10.0,
                            pal.rule, PenNib::Hairline, 0.52f, dpi);
    }
    strokeGeodesicSpoke(fb, cam, center, u, v, rRad, sweepRad, pal.accent, PenNib::Medium, 0.94f, dpi);
    float cx = 0.0f;
    float cy = 0.0f;
    const float wf = static_cast<float>(fb.width());
    const float hf = static_cast<float>(fb.height());
    if (projectClampedGeo(cam, lat, lon, wf, hf, cx, cy) &&
        insideDiscSafe(cam, wf, hf, cx, cy, 3.2f * dpi)) {
        penMarker(fb, cx, cy, 2.5f * dpi, MarkerShape::HollowCircle, pal.accent, pal.paper, 1.0f, dpi);
    }
}

bool validCorridorInputs(const HoloFb& fb, float lat0, float lon0,
                         float lat1, float lon1, float alpha) noexcept {
    if (fb.empty() || !std::isfinite(alpha) || alpha <= 0.005f) {
        return false;
    }
    return std::isfinite(lat0) && std::isfinite(lon0) &&
           std::isfinite(lat1) && std::isfinite(lon1);
}

bool corridorVisible(const GeoCamera& cam, Vec3d va, Vec3d vb) noexcept {
    if (dotD(va, vb) < -0.82) {
        return false;
    }
    if (cam.proj == GeoProjection::OrthographicGlobe) {
        const Vec3d front = dirFromLatLonD(cam.centerLat, cam.centerLon);
        if (dotD(va, front) < -0.05 && dotD(vb, front) < -0.05) {
            return false;
        }
    }
    return true;
}

void drawGreatCircleCorridorPen(HoloFb& fb, const GeoCamera& cam,
                                float lat0, float lon0, float lat1, float lon1,
                                Rgb8 ink, PenNib nib,
                                const DashPattern& pattern,
                                float alpha, bool drawArrow,
                                float dpiScale) {
    if (!validCorridorInputs(fb, lat0, lon0, lat1, lon1, alpha)) {
        return;
    }
    const Vec3d va = dirFromLatLonD(lat0, lon0);
    const Vec3d vb = dirFromLatLonD(lat1, lon1);
    if (!corridorVisible(cam, va, vb)) {
        return;
    }
    const float dpi = std::clamp(dpiScale, 0.75f, 4.0f);
    std::array<GeoPoint, 65> arcPts{};
    for (std::size_t i = 0u; i < arcPts.size(); ++i) {
        latLonFromDirD(slerpUnitD(va, vb, static_cast<double>(i) / 64.0), arcPts[i].lat, arcPts[i].lon);
    }
    strokeGeoTrackPen(fb, cam, arcPts, ink, nib, pattern, alpha, dpi, penHalfWidth(nib, dpi) + 0.65f);
    if (drawArrow) {
        drawCorridorArrow(fb, cam, va, vb, ink, nib, alpha, dpi);
    }
}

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
    fillGeoLandRings(fb, cam, coasts, pal.paper);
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
    const unsigned cellPx = (fb.width() > 720u || fb.height() > 480u) ? 7u : 6u;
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
