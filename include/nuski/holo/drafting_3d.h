// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/holo/drafting.h>
#include <nuski/holo/geo.h>
#include <nuski/holo/mesh3d.h>
#include <nuski/holo/stage25d.h>

#include <cstdint>
#include <span>

namespace nuski::holo {

// Paper-occluded CAD hidden-line 3D heightfield with Swiss oblique wash, lifted
// marching-squares contours, hatched geological cutaway skirt, and accent transect.
void renderHeightfieldDrafting3D(HoloFb& fb, const OrbitCamera& cam,
                                 const HeightfieldDesc& desc,
                                 const DraftingPalette& pal,
                                 float dpiScale = 1.0f);

// Fast Wright (1973) Floating-Horizon pen-plotter ridge relief (1D horizon occlusion).
void renderRidgeRelief3D(HoloFb& fb, const OrbitCamera& cam,
                         const HeightfieldDesc& desc,
                         const DraftingPalette& pal,
                         float dpiScale = 1.0f);

// Paper-occluded hidden-line 3D parametric & indexed meshes with silhouette/crease ink.
void renderMeshDrafting3D(HoloFb& fb, ParametricMesh mesh,
                          const OrbitCamera& cam, float timeSec,
                          const DraftingPalette& pal,
                          float dpiScale = 1.0f);

void renderIndexedMeshDrafting3D(HoloFb& fb, std::span<const Vec3> verts,
                                 std::span<const std::uint32_t> indices,
                                 const OrbitCamera& cam,
                                 const DraftingPalette& pal,
                                 Rgb8 accentInk,
                                 float dpiScale = 1.0f);

// Clean 2.5D depth-ordered paper-curtain series stage (no dark cage or additive glow).
void renderStageDrafting25D(HoloFb& fb, const OrbitCamera& cam,
                            std::span<const StageSeries> series,
                            const DraftingPalette& pal,
                            float dpiScale = 1.0f);

// Technical monograph planet & ring system on white paper (ink limb, dashed graticule,
// hatched terminator crescent, variable-density concentric ink rings).
void renderPlanetDrafting3D(HoloFb& fb, const OrbitCamera& cam,
                            const PlanetDesc& desc,
                            const DraftingPalette& pal,
                            float dpiScale = 1.0f);

void renderRingsDrafting3D(HoloFb& fb, const OrbitCamera& cam,
                           const PlanetDesc& planet,
                           std::span<const RingSample> rings,
                           float laserRadiusNorm,
                           const DraftingPalette& pal,
                           float dpiScale = 1.0f);

// Swiss cartographic pen-on-paper backdrop (subtle ocean wash, hairline graticule,
// charcoal coastlines, dashed borders, dash-dot plates, hatched solar terminator).
void renderGeoDraftingBackdrop(HoloFb& fb, const GeoCamera& cam,
                               std::span<const GeoPolyline> coasts,
                               std::span<const GeoPolyline> borders,
                               std::span<const GeoPolyline> plates,
                               double sunLatDeg, double sunLonDeg,
                               const DraftingPalette& pal,
                               bool drawTerminator = true,
                               bool drawGraticule = true,
                               float dpiScale = 1.0f);

void drawGreatCirclePen(HoloFb& fb, const GeoCamera& cam,
                        float lat0, float lon0, float lat1, float lon1,
                        Rgb8 ink, PenNib nib = PenNib::Fine,
                        const DashPattern& pattern = DashPattern::solid(),
                        float alpha = 0.90f, float dpiScale = 1.0f);

void drawRadarSweepPen(HoloFb& fb, float cx, float cy, float radius,
                       float angleRad, const DraftingPalette& pal,
                       float dpiScale = 1.0f);

bool orthoGlobeDisc(const GeoCamera& cam, float fbW, float fbH,
                    float& outCx, float& outCy, float& outRadius) noexcept;

bool slerpGeoPoint(float lat0, float lon0, float lat1, float lon1, float t,
                   float& outLat, float& outLon) noexcept;

void drawGeoRangeCirclePen(HoloFb& fb, const GeoCamera& cam,
                           float lat, float lon, float radiusDeg,
                           Rgb8 ink, PenNib nib = PenNib::Fine,
                           const DashPattern& pattern = DashPattern::solid(),
                           float alpha = 0.85f, float dpiScale = 1.0f);

void drawGeoRadarSweepPen(HoloFb& fb, const GeoCamera& cam,
                          float lat, float lon, float radiusDeg,
                          float sweepRad, const DraftingPalette& pal,
                          float dpiScale = 1.0f);

void drawGreatCircleCorridorPen(HoloFb& fb, const GeoCamera& cam,
                                float lat0, float lon0, float lat1, float lon1,
                                Rgb8 ink, PenNib nib = PenNib::Fine,
                                const DashPattern& pattern = DashPattern::solid(),
                                float alpha = 0.90f, bool drawArrow = true,
                                float dpiScale = 1.0f);

void drawGeoContours(HoloFb& fb, const GeoCamera& cam,
                     const float* grid, unsigned rows, unsigned cols,
                     std::span<const float> levels,
                     const DraftingPalette& pal,
                     bool drawWash = true, float dpiScale = 1.0f);

} // namespace nuski::holo
