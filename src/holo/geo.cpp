// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/holo/geo.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace nuski::holo {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kHalfPi = 1.57079632679489661923;
constexpr double kTwoPi = 6.28318530717958647692;
constexpr double kSqrt2 = 1.41421356237309504880;
constexpr double kDeg2Rad = kPi / 180.0;
constexpr double kRad2Deg = 180.0 / kPi;
constexpr double kMaxMercLat = 85.0511;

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

double wrapLon(double deg) noexcept {
    double d = std::fmod(deg + 180.0, 360.0);
    if (d < 0.0) {
        d += 360.0;
    }
    return d - 180.0;
}

Vec3d dirFromLatLon(double latDeg, double lonDeg) noexcept {
    const double la = latDeg * kDeg2Rad;
    const double lo = lonDeg * kDeg2Rad;
    const double cl = std::cos(la);
    return Vec3d{cl * std::cos(lo), cl * std::sin(lo), std::sin(la)};
}

void latLonFromDir(Vec3d v, float& outLat, float& outLon) noexcept {
    outLat = static_cast<float>(std::asin(std::clamp(v.z, -1.0, 1.0)) * kRad2Deg);
    outLon = static_cast<float>(std::atan2(v.y, v.x) * kRad2Deg);
}

double mercYExact(double latDeg) noexcept {
    const double cl = std::clamp(latDeg, -kMaxMercLat, kMaxMercLat);
    return std::asinh(std::tan(cl * kDeg2Rad));
}

double mercLutLatAt(std::size_t i) noexcept {
    const auto x = static_cast<double>(i);
    if (i < 128u) {
        return x * (50.0 / 128.0);
    }
    if (i < 256u) {
        return 50.0 + (x - 128.0) * (20.0 / 128.0);
    }
    if (i < 384u) {
        return 70.0 + (x - 256.0) * (10.0 / 128.0);
    }
    return 80.0 + (x - 384.0) * ((kMaxMercLat - 80.0) / 127.0);
}

// Fast 512-entry piecewise-linear Mercator LUT (< 1.2e-5 rad error across [-85.05, 85.05]).
double mercYLut(double latDeg) noexcept {
    static const std::array<double, 512> kTable = [] {
        std::array<double, 512> t{};
        for (std::size_t i = 0; i < t.size(); ++i) {
            t[i] = mercYExact(mercLutLatAt(i));
        }
        return t;
    }();
    const double a = std::min(std::fabs(latDeg), kMaxMercLat);
    double x = 0.0;
    if (a < 50.0) {
        x = a * (128.0 / 50.0);
    } else if (a < 70.0) {
        x = 128.0 + (a - 50.0) * (128.0 / 20.0);
    } else if (a < 80.0) {
        x = 256.0 + (a - 70.0) * (128.0 / 10.0);
    } else {
        x = 384.0 + (a - 80.0) * (127.0 / (kMaxMercLat - 80.0));
    }
    const std::size_t idx = std::min<std::size_t>(static_cast<std::size_t>(x), 510u);
    const double val = kTable[idx] + (kTable[idx + 1u] - kTable[idx]) * (x - static_cast<double>(idx));
    return std::copysign(val, latDeg);
}

double mollweideTheta(double latRad) noexcept {
    const double target = kPi * std::sin(latRad);
    if (std::fabs(target) >= kPi - 1e-10) {
        return std::copysign(kHalfPi, target);
    }
    double theta = latRad;
    for (int iter = 0; iter < 7; ++iter) {
        const double two = 2.0 * theta;
        const double df = 2.0 + 2.0 * std::cos(two);
        if (std::fabs(df) < 1e-10) {
            break;
        }
        theta -= (two + std::sin(two) - target) / df;
    }
    return std::clamp(theta, -kHalfPi, kHalfPi);
}

struct GeoBasis {
    double latC{};
    double lonC{};
    double zoom{1.0};
    double w{};
    double h{};
    double scale{};
    double sx{};
    double sy{};
    double centerYOff{};
    Vec3d front{};
    Vec3d east{};
    Vec3d north{};
};

GeoBasis makeBasis(const GeoCamera& cam, float w, float h) noexcept {
    GeoBasis b{};
    b.w = std::max(1.0, static_cast<double>(w));
    b.h = std::max(1.0, static_cast<double>(h));
    b.latC = std::clamp(cam.centerLat, -85.0, 85.0);
    b.lonC = wrapLon(cam.centerLon);
    b.zoom = std::clamp(cam.zoom, 0.25, 32.0);
    b.front = dirFromLatLon(b.latC, b.lonC);
    b.east = dirFromLatLon(0.0, b.lonC + 90.0);
    b.north = crossD(b.front, b.east);
    if (cam.proj == GeoProjection::Equirectangular) {
        const double unit = std::min(b.w / 360.0, b.h / 180.0) * b.zoom;
        b.sx = unit;
        b.sy = unit;
        b.centerYOff = b.latC;
    } else if (cam.proj == GeoProjection::Mercator) {
        const double maxM = mercYExact(85.0);
        const double world = std::min(b.w, b.h * (kPi / maxM)) * b.zoom;
        b.sx = world / 360.0;
        b.sy = world / kTwoPi;
        b.centerYOff = mercYLut(b.latC);
    } else if (cam.proj == GeoProjection::Mollweide) {
        b.scale = std::min(b.w / (4.0 * kSqrt2), b.h / (2.0 * kSqrt2)) * 0.94 * b.zoom;
        b.centerYOff = kSqrt2 * std::sin(mollweideTheta(b.latC * kDeg2Rad));
    } else {
        b.scale = std::min(b.w, b.h) * 0.44 * b.zoom;
    }
    return b;
}

bool projectEquirect(const GeoBasis& b, double lat, double lon,
                     float& outX, float& outY, float* outDepth) noexcept {
    const double dlon = wrapLon(lon - b.lonC);
    const double clLat = std::clamp(lat, -90.0, 90.0);
    outX = static_cast<float>(b.w * 0.5 + dlon * b.sx);
    outY = static_cast<float>(b.h * 0.5 - (clLat - b.centerYOff) * b.sy);
    if (outDepth != nullptr) {
        *outDepth = 1.0f;
    }
    return true;
}

bool projectMercator(const GeoBasis& b, double lat, double lon,
                     float& outX, float& outY, float* outDepth) noexcept {
    const double dlon = wrapLon(lon - b.lonC);
    const double my = mercYLut(lat);
    outX = static_cast<float>(b.w * 0.5 + dlon * b.sx);
    outY = static_cast<float>(b.h * 0.5 - (my - b.centerYOff) * b.sy);
    if (outDepth != nullptr) {
        *outDepth = 1.0f;
    }
    return true;
}

bool projectOrtho(const GeoBasis& b, double lat, double lon,
                  float& outX, float& outY, float* outDepth) noexcept {
    const Vec3d v = dirFromLatLon(lat, lon);
    const double depth = dotD(v, b.front);
    if (outDepth != nullptr) {
        *outDepth = static_cast<float>(depth);
    }
    if (depth < 0.0) {
        return false;
    }
    outX = static_cast<float>(b.w * 0.5 + dotD(v, b.east) * b.scale);
    outY = static_cast<float>(b.h * 0.5 - dotD(v, b.north) * b.scale);
    return true;
}

bool projectPolar(const GeoBasis& b, bool north, double lat, double lon,
                  float& outX, float& outY, float* outDepth) noexcept {
    const double clLat = std::clamp(lat, -90.0, 90.0);
    const double rho = (north ? (90.0 - clLat) : (90.0 + clLat)) / 90.0;
    if (outDepth != nullptr) {
        *outDepth = static_cast<float>(std::cos(rho * kHalfPi));
    }
    if ((north && clLat < 0.0) || (!north && clLat > 0.0)) {
        return false;
    }
    const double phi = wrapLon(lon - b.lonC) * kDeg2Rad;
    const double r = rho * b.scale;
    const double ySign = north ? 1.0 : -1.0;
    outX = static_cast<float>(b.w * 0.5 + r * std::sin(phi));
    outY = static_cast<float>(b.h * 0.5 + ySign * r * std::cos(phi));
    return true;
}

bool projectMollweide(const GeoBasis& b, double lat, double lon,
                      float& outX, float& outY, float* outDepth) noexcept {
    const double theta = mollweideTheta(std::clamp(lat, -89.9, 89.9) * kDeg2Rad);
    const double dlon = wrapLon(lon - b.lonC) * kDeg2Rad;
    const double u = (2.0 * kSqrt2 / kPi) * dlon * std::cos(theta);
    const double v = kSqrt2 * std::sin(theta);
    outX = static_cast<float>(b.w * 0.5 + u * b.scale);
    outY = static_cast<float>(b.h * 0.5 - (v - b.centerYOff) * b.scale);
    if (outDepth != nullptr) {
        *outDepth = 1.0f;
    }
    return true;
}

bool unprojectEquirect(const GeoBasis& b, double x, double y,
                       float& outLat, float& outLon) noexcept {
    const double dlon = (x - b.w * 0.5) / b.sx;
    const double lat = b.centerYOff + (b.h * 0.5 - y) / b.sy;
    if (std::fabs(dlon) > 180.0 || lat < -90.0 || lat > 90.0) {
        return false;
    }
    outLat = static_cast<float>(lat);
    outLon = static_cast<float>(wrapLon(b.lonC + dlon));
    return true;
}

bool unprojectMercator(const GeoBasis& b, double x, double y,
                       float& outLat, float& outLon) noexcept {
    const double dlon = (x - b.w * 0.5) / b.sx;
    if (std::fabs(dlon) > 180.0) {
        return false;
    }
    const double ny = b.centerYOff + (b.h * 0.5 - y) / b.sy;
    const double lat = std::atan(std::sinh(ny)) * kRad2Deg;
    if (std::fabs(lat) > 85.15) {
        return false;
    }
    outLat = static_cast<float>(std::clamp(lat, -kMaxMercLat, kMaxMercLat));
    outLon = static_cast<float>(wrapLon(b.lonC + dlon));
    return true;
}

bool unprojectOrtho(const GeoBasis& b, double x, double y,
                    float& outLat, float& outLon) noexcept {
    const double ex = (x - b.w * 0.5) / b.scale;
    const double ny = (b.h * 0.5 - y) / b.scale;
    const double r2 = ex * ex + ny * ny;
    if (r2 > 1.0) {
        return false;
    }
    const double fz = std::sqrt(std::max(0.0, 1.0 - r2));
    const Vec3d v{
        b.front.x * fz + b.east.x * ex + b.north.x * ny,
        b.front.y * fz + b.east.y * ex + b.north.y * ny,
        b.front.z * fz + b.east.z * ex + b.north.z * ny,
    };
    latLonFromDir(v, outLat, outLon);
    return true;
}

bool unprojectPolar(const GeoBasis& b, bool north, double x, double y,
                    float& outLat, float& outLon) noexcept {
    const double dx = (x - b.w * 0.5) / b.scale;
    const double dy = (north ? (y - b.h * 0.5) : (b.h * 0.5 - y)) / b.scale;
    const double rho = std::hypot(dx, dy);
    if (rho > 1.0) {
        return false;
    }
    outLat = static_cast<float>(north ? (90.0 - 90.0 * rho) : (-90.0 + 90.0 * rho));
    const double lon = (rho < 1e-9) ? b.lonC : wrapLon(b.lonC + std::atan2(dx, dy) * kRad2Deg);
    outLon = static_cast<float>(lon);
    return true;
}

bool unprojectMollweide(const GeoBasis& b, double x, double y,
                        float& outLat, float& outLon) noexcept {
    const double u = (x - b.w * 0.5) / b.scale;
    const double v = (b.h * 0.5 - y) / b.scale + b.centerYOff;
    const double st = v / kSqrt2;
    if (std::fabs(st) > 1.0) {
        return false;
    }
    const double theta = std::asin(st);
    const double ct = std::cos(theta);
    const double dlon = (std::fabs(ct) < 1e-9) ? 0.0 : (kPi * u / (2.0 * kSqrt2 * ct));
    if (std::fabs(dlon) > kPi) {
        return false;
    }
    const double lat = std::asin(std::clamp((2.0 * theta + std::sin(2.0 * theta)) / kPi, -1.0, 1.0)) * kRad2Deg;
    outLat = static_cast<float>(lat);
    outLon = static_cast<float>(wrapLon(b.lonC + dlon * kRad2Deg));
    return true;
}

bool crossesGeoSeam(const GeoCamera& cam, float lonA, float lonB,
                    float x0, float y0, float x1, float y1, float w, float h) noexcept {
    if (cam.proj == GeoProjection::Equirectangular || cam.proj == GeoProjection::Mercator ||
        cam.proj == GeoProjection::Mollweide) {
        const double da = wrapLon(static_cast<double>(lonA) - cam.centerLon);
        const double db = wrapLon(static_cast<double>(lonB) - cam.centerLon);
        if (std::fabs(da - db) > 170.0) {
            return true;
        }
    }
    const float maxJump = std::max(w, h) * 0.42f;
    return std::hypot(x1 - x0, y1 - y0) > maxJump;
}

bool polyVisibleOnGlobe(const GeoPolyline& poly, const GeoBasis& b) noexcept {
    if (poly.coneCosRad <= 0.0f) {
        return true;
    }
    const float sinA = std::sqrt(std::max(0.0f, 1.0f - poly.coneCosRad * poly.coneCosRad));
    const double centerDot = static_cast<double>(poly.coneCenter.x) * b.front.x +
                             static_cast<double>(poly.coneCenter.y) * b.front.y +
                             static_cast<double>(poly.coneCenter.z) * b.front.z;
    return centerDot >= -static_cast<double>(sinA) - 0.02;
}

unsigned clampToDim(float v, unsigned limit) noexcept {
    if (!std::isfinite(v) || v <= 0.0f) {
        return 0u;
    }
    const auto limF = static_cast<float>(limit);
    return (v >= limF) ? limit : static_cast<unsigned>(v);
}

void drawGlobeDisc(HoloFb& fb, const GeoBasis& b, const HoloPalette& pal, bool fresnelRim) {
    const float cx = static_cast<float>(b.w * 0.5);
    const float cy = static_cast<float>(b.h * 0.5);
    const float rad = static_cast<float>(b.scale);
    const float invR = 1.0f / std::max(rad, 1.0f);
    const unsigned x0 = clampToDim(std::floor(cx - rad - 1.0f), fb.width()) & ~1u;
    const unsigned x1 = clampToDim(std::ceil(cx + rad + 1.0f), fb.width());
    const unsigned y0 = clampToDim(std::floor(cy - rad - 1.0f), fb.height()) & ~1u;
    const unsigned y1 = clampToDim(std::ceil(cy + rad + 1.0f), fb.height());
    const Rgb8 ocean = pal.light ? lerpRgb(pal.bg, pal.secondary, 0.14f)
                                 : lerpRgb(pal.bg, pal.grid, 0.45f);
    for (unsigned y = y0; y < y1; y += 2u) {
        const float ny = (cy - (static_cast<float>(y) + 1.0f)) * invR;
        const float ny2 = ny * ny;
        if (ny2 >= 1.0f) {
            continue;
        }
        for (unsigned x = x0; x < x1; x += 2u) {
            const float nx = (static_cast<float>(x) + 1.0f - cx) * invR;
            const float r2 = nx * nx + ny2;
            if (r2 >= 1.0f) {
                continue;
            }
            const float nz = std::sqrt(1.0f - r2);
            const float f = 1.0f - nz;
            const float rim = fresnelRim ? (f * f * std::sqrt(f) * 0.42f) : 0.0f;
            const Rgb8 col = lerpRgb(scaleRgb(ocean, 0.72f + 0.28f * nz), pal.primary, rim);
            fb.setBlock(x, y, 2u, col);
        }
    }
}

void paintTerminatorCell(HoloFb& fb, unsigned x, unsigned y, unsigned ci, unsigned ri,
                         float d, Rgb8 night, Rgb8 dusk) noexcept {
    const bool deep = d <= -0.09f;
    const float t = deep ? 1.0f : std::clamp((0.08f - d) * (1.0f / 0.17f), 0.0f, 1.0f);
    const float band = deep ? 0.0f : (t * (1.0f - t) * 1.35f);
    const Rgb8 col = lerpRgb(night, dusk, std::clamp(band, 0.0f, 0.70f));
    const float alpha = t * 0.72f;
    if (alpha > bayer4(ci, ri) * 0.85f) {
        fb.blendBlock(x, y, 3u, col, 0.68f);
    }
}

void shadeTerminator(HoloFb& fb, const GeoCamera& cam, Vec3d sun, const HoloPalette& pal) {
    const float wf = static_cast<float>(fb.width());
    const float hf = static_cast<float>(fb.height());
    const Rgb8 night = pal.light ? lerpRgb(pal.bg, pal.dim, 0.28f)
                                 : lerpRgb(pal.bg, Rgb8{4, 8, 18}, 0.62f);
    constexpr unsigned kStep = 3u;
    for (unsigned ri = 0u, y = 0u; y < fb.height(); y += kStep, ++ri) {
        for (unsigned ci = 0u, x = 0u; x < fb.width(); x += kStep, ++ci) {
            float lat = 0.0f;
            float lon = 0.0f;
            if (!unprojectGeo(cam, static_cast<float>(x) + 1.5f, static_cast<float>(y) + 1.5f,
                              wf, hf, lat, lon)) {
                continue;
            }
            const float d = static_cast<float>(dotD(dirFromLatLon(lat, lon), sun));
            if (d < 0.08f) {
                paintTerminatorCell(fb, x, y, ci, ri, d, night, pal.warn);
            }
        }
    }
}

void strokeGeoTrack(HoloFb& fb, const GeoCamera& cam, std::span<const GeoPoint> pts,
                    Rgb8 rgb, float hw, float alpha, bool additive) {
    if (pts.size() < 2u) {
        return;
    }
    const float wf = static_cast<float>(fb.width());
    const float hf = static_cast<float>(fb.height());
    bool hasPrev = false;
    float px = 0.0f;
    float py = 0.0f;
    float pLon = 0.0f;
    for (const GeoPoint& pt : pts) {
        float x = 0.0f;
        float y = 0.0f;
        if (!projectGeo(cam, pt.lat, pt.lon, wf, hf, x, y)) {
            hasPrev = false;
            continue;
        }
        if (hasPrev) {
            const bool jump = crossesGeoSeam(cam, pLon, pt.lon, px, py, x, y, wf, hf);
            const float dist = std::fabs(x - px) + std::fabs(y - py);
            if (!jump && dist >= 0.75f) {
                fb.lineAA(px, py, x, y, rgb, hw, 0.0f, alpha, additive);
                px = x;
                py = y;
                pLon = pt.lon;
            } else if (jump) {
                px = x;
                py = y;
                pLon = pt.lon;
            }
        } else {
            px = x;
            py = y;
            pLon = pt.lon;
            hasPrev = true;
        }
    }
}

void drawGeoGraticule(HoloFb& fb, const GeoCamera& cam, const GeoBasis& b, const HoloPalette& pal) {
    std::array<GeoPoint, 61> parallel{};
    for (int lat = -60; lat <= 60; lat += 30) {
        for (std::size_t i = 0; i < parallel.size(); ++i) {
            parallel[i] = GeoPoint{static_cast<float>(lat), -180.0f + static_cast<float>(i) * 6.0f};
        }
        const float alpha = (lat == 0) ? 0.42f : 0.28f;
        strokeGeoTrack(fb, cam, parallel, pal.grid, 0.48f, alpha, false);
    }
    std::array<GeoPoint, 31> meridian{};
    for (int lon = -180; lon < 180; lon += 30) {
        for (std::size_t i = 0; i < meridian.size(); ++i) {
            meridian[i] = GeoPoint{-84.0f + static_cast<float>(i) * 5.6f, static_cast<float>(lon)};
        }
        strokeGeoTrack(fb, cam, meridian, pal.grid, 0.45f, 0.26f, false);
    }
    if (cam.proj == GeoProjection::OrthographicGlobe || cam.proj == GeoProjection::PolarNorth ||
        cam.proj == GeoProjection::PolarSouth) {
        fb.ringAA(static_cast<float>(b.w * 0.5), static_cast<float>(b.h * 0.5),
                  static_cast<float>(b.scale), pal.primary, 0.90f, 2.2f, 0.85f, !pal.light);
    }
}

void drawGeoPolylines(HoloFb& fb, const GeoCamera& cam, const GeoBasis& b,
                      std::span<const GeoPolyline> polys, Rgb8 rgb, float hw,
                      float alpha, bool additive) {
    const bool useCone = (cam.proj == GeoProjection::OrthographicGlobe);
    for (const GeoPolyline& poly : polys) {
        if (useCone && !polyVisibleOnGlobe(poly, b)) {
            continue;
        }
        strokeGeoTrack(fb, cam, poly.pts, rgb, hw, alpha, additive);
    }
}

Vec3d slerpUnit(Vec3d a, Vec3d b, double t) noexcept {
    const double cosO = std::clamp(dotD(a, b), -1.0, 1.0);
    if (cosO > 0.9999) {
        return Vec3d{a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t};
    }
    if (cosO < -0.9999) {
        Vec3d orth = crossD(a, std::fabs(a.z) < 0.9 ? Vec3d{0.0, 0.0, 1.0} : Vec3d{1.0, 0.0, 0.0});
        const double inv = 1.0 / std::sqrt(dotD(orth, orth));
        orth = Vec3d{orth.x * inv, orth.y * inv, orth.z * inv};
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

void heatGridRange(const float* grid, unsigned rows, unsigned cols,
                   float& outLo, float& outInvSpan) noexcept {
    float lo = std::numeric_limits<float>::infinity();
    float hi = -std::numeric_limits<float>::infinity();
    const std::size_t n = static_cast<std::size_t>(rows) * cols;
    for (std::size_t i = 0; i < n; ++i) {
        if (std::isfinite(grid[i])) {
            lo = std::min(lo, grid[i]);
            hi = std::max(hi, grid[i]);
        }
    }
    if (!std::isfinite(lo) || (lo >= -0.001f && hi <= 1.001f)) {
        outLo = 0.0f;
        outInvSpan = 1.0f;
        return;
    }
    outLo = lo;
    outInvSpan = (hi > lo + 1e-6f) ? (1.0f / (hi - lo)) : 1.0f;
}

float sampleGridBilinear(const float* grid, unsigned rows, unsigned cols,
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

bool validGeoViewport(float a, float b, float w, float h) noexcept {
    return w > 0.0f && h > 0.0f && std::isfinite(a) && std::isfinite(b);
}

bool validHeatGridArgs(const HoloFb& fb, const float* grid, unsigned rows,
                       unsigned cols, float alpha) noexcept {
    return !fb.empty() && grid != nullptr && rows > 0u && cols > 0u && alpha > 0.005f;
}

void paintHeatCell(HoloFb& fb, const GeoCamera& cam, const float* grid, unsigned rows,
                   unsigned cols, float lo, float invSpan, ColorRamp ramp, float alpha,
                   unsigned x, unsigned y, unsigned step) {
    const float wf = static_cast<float>(fb.width());
    const float hf = static_cast<float>(fb.height());
    const float half = 0.5f * static_cast<float>(step);
    float lat = 0.0f;
    float lon = 0.0f;
    if (!unprojectGeo(cam, static_cast<float>(x) + half, static_cast<float>(y) + half,
                      wf, hf, lat, lon)) {
        return;
    }
    const float val = sampleGridBilinear(grid, rows, cols, lat, lon);
    if (!std::isfinite(val)) {
        return;
    }
    const float t = std::clamp((val - lo) * invSpan, 0.0f, 1.0f);
    fb.blendBlock(x, y, step, sampleRamp(ramp, t), alpha);
}

} // namespace

const char* geoProjectionName(GeoProjection proj) noexcept {
    constexpr std::array<const char*, 6> kNames{{
        "Equirectangular",
        "Mercator",
        "Orthographic Globe",
        "Polar North",
        "Polar South",
        "Mollweide",
    }};
    const auto idx = static_cast<std::size_t>(proj);
    return (idx < kNames.size()) ? kNames[idx] : "Unknown";
}

void GeoCamera::orbitDrag(float dxPx, float dyPx, float viewportW) noexcept {
    if (!std::isfinite(dxPx) || !std::isfinite(dyPx) || !std::isfinite(viewportW)) {
        return;
    }
    const double vw = std::max(1.0, static_cast<double>(viewportW));
    const double degPerPx = 220.0 / (vw * std::max(0.25, zoom));
    centerLon = wrapLon(centerLon - static_cast<double>(dxPx) * degPerPx);
    centerLat = std::clamp(centerLat + static_cast<double>(dyPx) * degPerPx, -85.0, 85.0);
}

void GeoCamera::zoomBy(float factor) noexcept {
    if (!std::isfinite(factor) || factor <= 0.0f) {
        return;
    }
    zoom = std::clamp(zoom * static_cast<double>(factor), 0.35, 24.0);
}

void GeoCamera::reset() noexcept {
    centerLat = 18.0;
    centerLon = -20.0;
    zoom = 1.0;
}

GeoPolyline makeGeoPolyline(std::span<const GeoPoint> pts) noexcept {
    GeoPolyline out{pts, Vec3{0.0f, 0.0f, 0.0f}, -1.0f};
    if (pts.empty()) {
        return out;
    }
    Vec3 sum{};
    for (const GeoPoint& pt : pts) {
        const Vec3d v = dirFromLatLon(pt.lat, pt.lon);
        sum.x += static_cast<float>(v.x);
        sum.y += static_cast<float>(v.y);
        sum.z += static_cast<float>(v.z);
    }
    if (length(sum) <= 1e-5f) {
        return out;
    }
    const Vec3 center = normalized(sum);
    float minDot = 1.0f;
    for (const GeoPoint& pt : pts) {
        const Vec3d v = dirFromLatLon(pt.lat, pt.lon);
        const float d = center.x * static_cast<float>(v.x) +
                        center.y * static_cast<float>(v.y) +
                        center.z * static_cast<float>(v.z);
        minDot = std::min(minDot, d);
    }
    out.coneCenter = center;
    out.coneCosRad = std::clamp(minDot, -1.0f, 1.0f);
    return out;
}

bool projectGeo(const GeoCamera& cam, float latDeg, float lonDeg,
                float w, float h, float& outX, float& outY,
                float* outDepth) noexcept {
    if (!validGeoViewport(latDeg, lonDeg, w, h)) {
        return false;
    }
    const GeoBasis b = makeBasis(cam, w, h);
    switch (cam.proj) {
    case GeoProjection::Equirectangular:
        return projectEquirect(b, latDeg, lonDeg, outX, outY, outDepth);
    case GeoProjection::Mercator:
        return projectMercator(b, latDeg, lonDeg, outX, outY, outDepth);
    case GeoProjection::OrthographicGlobe:
        return projectOrtho(b, latDeg, lonDeg, outX, outY, outDepth);
    case GeoProjection::PolarNorth:
        return projectPolar(b, true, latDeg, lonDeg, outX, outY, outDepth);
    case GeoProjection::PolarSouth:
        return projectPolar(b, false, latDeg, lonDeg, outX, outY, outDepth);
    case GeoProjection::Mollweide:
        return projectMollweide(b, latDeg, lonDeg, outX, outY, outDepth);
    }
    return false;
}

bool unprojectGeo(const GeoCamera& cam, float x, float y,
                  float w, float h, float& outLat, float& outLon) noexcept {
    if (!validGeoViewport(x, y, w, h)) {
        return false;
    }
    const GeoBasis b = makeBasis(cam, w, h);
    switch (cam.proj) {
    case GeoProjection::Equirectangular:
        return unprojectEquirect(b, x, y, outLat, outLon);
    case GeoProjection::Mercator:
        return unprojectMercator(b, x, y, outLat, outLon);
    case GeoProjection::OrthographicGlobe:
        return unprojectOrtho(b, x, y, outLat, outLon);
    case GeoProjection::PolarNorth:
        return unprojectPolar(b, true, x, y, outLat, outLon);
    case GeoProjection::PolarSouth:
        return unprojectPolar(b, false, x, y, outLat, outLon);
    case GeoProjection::Mollweide:
        return unprojectMollweide(b, x, y, outLat, outLon);
    }
    return false;
}

void renderGeoBackdrop(HoloFb& fb, const GeoCamera& cam,
                       std::span<const GeoPolyline> coasts,
                       std::span<const GeoPolyline> borders,
                       std::span<const GeoPolyline> plates,
                       double sunLatDeg, double sunLonDeg,
                       const HoloPalette& pal, bool drawTerminator) {
    if (fb.empty()) {
        return;
    }
    const GeoBasis b =
        makeBasis(cam, static_cast<float>(fb.width()), static_cast<float>(fb.height()));
    if (cam.proj == GeoProjection::OrthographicGlobe) {
        drawGlobeDisc(fb, b, pal, true);
    } else if (cam.proj == GeoProjection::PolarNorth || cam.proj == GeoProjection::PolarSouth) {
        drawGlobeDisc(fb, b, pal, false);
    }
    if (drawTerminator) {
        shadeTerminator(fb, cam, dirFromLatLon(sunLatDeg, sunLonDeg), pal);
    }
    drawGeoGraticule(fb, cam, b, pal);
    drawGeoPolylines(fb, cam, b, plates, pal.warn, 0.55f, 0.56f, false);
    drawGeoPolylines(fb, cam, b, borders, pal.dim, 0.48f, 0.48f, false);
    drawGeoPolylines(fb, cam, b, coasts, pal.secondary, 0.65f, 0.90f, !pal.light);
}

void drawGreatCircle(HoloFb& fb, const GeoCamera& cam,
                     float lat0, float lon0, float lat1, float lon1,
                     Rgb8 color, float alpha, bool additive) {
    if (fb.empty()) {
        return;
    }
    const float wf = static_cast<float>(fb.width());
    const float hf = static_cast<float>(fb.height());
    const Vec3d va = dirFromLatLon(lat0, lon0);
    const Vec3d vb = dirFromLatLon(lat1, lon1);
    constexpr int kSteps = 40;
    bool hasPrev = false;
    float px = 0.0f;
    float py = 0.0f;
    float pLon = 0.0f;
    for (int i = 0; i <= kSteps; ++i) {
        const Vec3d v = slerpUnit(va, vb, static_cast<double>(i) / static_cast<double>(kSteps));
        float lat = 0.0f;
        float lon = 0.0f;
        latLonFromDir(v, lat, lon);
        float x = 0.0f;
        float y = 0.0f;
        if (!projectGeo(cam, lat, lon, wf, hf, x, y)) {
            hasPrev = false;
            continue;
        }
        if (hasPrev && !crossesGeoSeam(cam, pLon, lon, px, py, x, y, wf, hf)) {
            fb.lineAA(px, py, x, y, color, 0.80f, additive ? 1.8f : 0.0f, alpha, additive);
        }
        px = x;
        py = y;
        pLon = lon;
        hasPrev = true;
    }
}

void drawRadarSweep(HoloFb& fb, float cx, float cy, float radius,
                    float angleRad, Rgb8 color) {
    if (fb.empty() || radius < 2.0f) {
        return;
    }
    constexpr int kSlices = 12;
    constexpr float kWedgeWidth = 0.72f;
    for (int s = 0; s < kSlices; ++s) {
        const float t0 = static_cast<float>(s) / static_cast<float>(kSlices);
        const float t1 = static_cast<float>(s + 1) / static_cast<float>(kSlices);
        const float a0 = angleRad - kWedgeWidth * (1.0f - t0);
        const float a1 = angleRad - kWedgeWidth * (1.0f - t1);
        const float x0 = cx + radius * std::cos(a0);
        const float y0 = cy - radius * std::sin(a0);
        const float x1 = cx + radius * std::cos(a1);
        const float y1 = cy - radius * std::sin(a1);
        const float mid = 0.5f * (t0 + t1);
        const auto a256 = static_cast<std::uint32_t>(std::clamp(mid * mid * 0.42f, 0.0f, 1.0f) * 256.0f);
        fb.fillScanTri(cx, cy, x0, y0, x1, y1, color, a256);
    }
    const float tipX = cx + radius * std::cos(angleRad);
    const float tipY = cy - radius * std::sin(angleRad);
    fb.lineAA(cx, cy, tipX, tipY, color, 0.95f, 2.8f, 0.95f, true);
    fb.dotGlow(cx, cy, color, 1.8f, 4.5f, 0.90f, true);
}

void drawGeoHeatGrid(HoloFb& fb, const GeoCamera& cam,
                     const float* grid, unsigned rows, unsigned cols,
                     ColorRamp ramp, float alpha) {
    if (!validHeatGridArgs(fb, grid, rows, cols, alpha)) {
        return;
    }
    float lo = 0.0f;
    float invSpan = 1.0f;
    heatGridRange(grid, rows, cols, lo, invSpan);
    const unsigned step = (fb.width() > 960u || fb.height() > 640u) ? 3u : 2u;
    for (unsigned y = 0u; y < fb.height(); y += step) {
        for (unsigned x = 0u; x < fb.width(); x += step) {
            paintHeatCell(fb, cam, grid, rows, cols, lo, invSpan, ramp, alpha, x, y, step);
        }
    }
}

} // namespace nuski::holo
