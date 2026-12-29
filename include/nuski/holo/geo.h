// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/holo/fb.h>
#include <nuski/holo/stage25d.h>

#include <cstdint>
#include <span>

namespace nuski::holo {

enum class GeoProjection : std::uint8_t {
    Equirectangular = 0,
    Mercator,
    OrthographicGlobe,
    PolarNorth,
    PolarSouth,
    Mollweide
};

const char* geoProjectionName(GeoProjection proj) noexcept;

struct GeoCamera {
    GeoProjection proj{GeoProjection::OrthographicGlobe};
    double centerLat{18.0};
    double centerLon{-20.0};
    double zoom{1.0};

    void orbitDrag(float dxPx, float dyPx, float viewportW) noexcept;
    void zoomBy(float factor) noexcept;
    void reset() noexcept;
};

struct GeoPoint {
    float lat{};
    float lon{};
};

struct GeoPolyline {
    std::span<const GeoPoint> pts;
    Vec3 coneCenter{};
    float coneCosRad{-1.0f};
};

GeoPolyline makeGeoPolyline(std::span<const GeoPoint> pts) noexcept;

bool projectGeo(const GeoCamera& cam, float latDeg, float lonDeg,
                float w, float h, float& outX, float& outY,
                float* outDepth = nullptr) noexcept;

bool unprojectGeo(const GeoCamera& cam, float x, float y,
                  float w, float h, float& outLat, float& outLon) noexcept;

void renderGeoBackdrop(HoloFb& fb, const GeoCamera& cam,
                       std::span<const GeoPolyline> coasts,
                       std::span<const GeoPolyline> borders,
                       std::span<const GeoPolyline> plates,
                       double sunLatDeg, double sunLonDeg,
                       const HoloPalette& pal, bool drawTerminator = true);

void drawGreatCircle(HoloFb& fb, const GeoCamera& cam,
                     float lat0, float lon0, float lat1, float lon1,
                     Rgb8 color, float alpha = 0.85f, bool additive = true);

void drawRadarSweep(HoloFb& fb, float cx, float cy, float radius,
                    float angleRad, Rgb8 color);

void drawGeoHeatGrid(HoloFb& fb, const GeoCamera& cam,
                     const float* grid, unsigned rows, unsigned cols,
                     ColorRamp ramp, float alpha = 0.65f);

} // namespace nuski::holo
