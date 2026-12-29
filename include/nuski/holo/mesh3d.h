// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/holo/fb.h>
#include <nuski/holo/stage25d.h>

#include <cstdint>
#include <span>

namespace nuski::holo {

enum class ParametricMesh : std::uint8_t {
    Trefoil = 0,
    Torus,
    Mobius,
    Klein,
    Hyperboloid,
    HarmonicSphere,
    Lorenz,
    DoubleHelix
};

void renderParametricMesh3D(HoloFb& fb, ParametricMesh mesh,
                            const OrbitCamera& cam, float timeSec,
                            const HoloPalette& pal);

void renderIndexedMesh3D(HoloFb& fb, std::span<const Vec3> verts,
                         std::span<const std::uint32_t> indices,
                         const OrbitCamera& cam, Rgb8 hullRgb, Rgb8 wireRgb,
                         float glassAlpha = 0.25f);

struct PlanetDesc {
    float radiusScale{0.40f};
    Vec3 sunDir{0.58f, 0.34f, 0.74f};
    Rgb8 baseColor{120, 145, 190};
    Rgb8 bandColor{180, 165, 140};
    Rgb8 atmColor{110, 210, 255};
    bool banded{false};
    bool craters{false};
    float axialTiltRad{0.0f};
};

void renderPlanetSphere3D(HoloFb& fb, const OrbitCamera& cam,
                          const PlanetDesc& desc, const HoloPalette& pal);

struct RingSample {
    float radiusNorm{};
    float opticalDepth{};
    float transparency{};
};

void renderPlanetaryRings3D(HoloFb& fb, const OrbitCamera& cam,
                            const PlanetDesc& planet,
                            std::span<const RingSample> rings,
                            float laserRadiusNorm, const HoloPalette& pal);

} // namespace nuski::holo
