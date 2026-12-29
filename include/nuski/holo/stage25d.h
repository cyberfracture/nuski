// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/holo/fb.h>

#include <cstdint>
#include <span>
#include <string_view>

namespace nuski::holo {

struct Vec3 {
    float x{};
    float y{};
    float z{};

    constexpr bool operator==(const Vec3&) const = default;
};

constexpr Vec3 add(Vec3 a, Vec3 b) noexcept {
    return Vec3{a.x + b.x, a.y + b.y, a.z + b.z};
}

constexpr Vec3 sub(Vec3 a, Vec3 b) noexcept {
    return Vec3{a.x - b.x, a.y - b.y, a.z - b.z};
}

constexpr Vec3 scale(Vec3 v, float s) noexcept {
    return Vec3{v.x * s, v.y * s, v.z * s};
}

constexpr float dot(Vec3 a, Vec3 b) noexcept {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

constexpr Vec3 cross(Vec3 a, Vec3 b) noexcept {
    return Vec3{
        a.y * b.z - a.z * b.y,
        a.z * b.x - a.x * b.z,
        a.x * b.y - a.y * b.x,
    };
}

constexpr Vec3 operator+(Vec3 a, Vec3 b) noexcept {
    return add(a, b);
}

constexpr Vec3 operator-(Vec3 a, Vec3 b) noexcept {
    return sub(a, b);
}

constexpr Vec3 operator*(Vec3 v, float s) noexcept {
    return scale(v, s);
}

constexpr Vec3 operator*(float s, Vec3 v) noexcept {
    return scale(v, s);
}

float length(Vec3 v) noexcept;
Vec3 normalized(Vec3 v) noexcept;

struct OrbitCamera {
    float yaw{0.55f};
    float pitch{0.42f};
    float distance{3.1f};
    float panX{0.0f};
    float panY{0.0f};
    float fovScale{1.0f};

    void orbitDrag(float dxPx, float dyPx) noexcept;
    void zoomBy(float factor) noexcept;
    void reset() noexcept;
};

struct ProjectedPt {
    float sx{};
    float sy{};
    float depth{};
    float scale{};
    bool visible{true};
};

// Perspective-assisted 2.5D axonometric camera for scientific chambers and stages.
class OrthoCam25 {
public:
    OrthoCam25() noexcept;
    OrthoCam25(float yaw, float pitch, float cx, float cy, float scale,
               float perspD = 4.6f) noexcept;

    static OrthoCam25 fromOrbit(const OrbitCamera& cam, float w, float h) noexcept;

    ProjectedPt project(Vec3 p) const noexcept;
    float depthFade(float dz, float zMin, float zMax) const noexcept;

    float yaw() const noexcept { return yaw_; }
    float pitch() const noexcept { return pitch_; }
    float cx() const noexcept { return cx_; }
    float cy() const noexcept { return cy_; }
    float scale() const noexcept { return scale_; }
    float perspD() const noexcept { return perspD_; }
    float sinYaw() const noexcept { return sinY_; }
    float cosYaw() const noexcept { return cosY_; }
    float sinPitch() const noexcept { return sinP_; }
    float cosPitch() const noexcept { return cosP_; }

private:
    float yaw_{0.55f};
    float pitch_{0.42f};
    float sinY_{0.0f};
    float cosY_{1.0f};
    float sinP_{0.0f};
    float cosP_{1.0f};
    float cx_{0.0f};
    float cy_{0.0f};
    float scale_{1.0f};
    float perspD_{4.6f};
};

void drawCage3D(HoloFb& fb, const OrthoCam25& cam, Vec3 halfExtents,
                Rgb8 gridRgb, Rgb8 edgeRgb);

struct HeightfieldDesc {
    const float* values{};
    unsigned rows{};
    unsigned cols{};
    float minVal{0.0f};
    float maxVal{1.0f};
    ColorRamp ramp{ColorRamp::Hypsometric};
    int transectRow{-1};
    int transectCol{-1};
    float heightScale{0.55f};
    bool drawSkirt{true};
    bool drawContours{true};
};

void renderHeightfield3D(HoloFb& fb, const OrbitCamera& cam,
                         const HeightfieldDesc& desc, const HoloPalette& pal);

struct StageSeries {
    std::string_view label;
    std::span<const float> y;
    Rgb8 color{};
};

void renderStage25D(HoloFb& fb, const OrbitCamera& cam,
                    std::span<const StageSeries> series, const HoloPalette& pal);

} // namespace nuski::holo
