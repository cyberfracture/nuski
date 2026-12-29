// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include "nuski/holo/fb.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace nuski::holo::simd {

enum class SimdLevel : std::uint8_t {
    Scalar = 0,
    Avx2 = 1,
};

struct HaloParams {
    float cx{};
    float dy2{};
    float core{};
    float invGlowR{};
    float alphaScale{};
    Rgb8 rgb{};
    bool additive{true};
};

struct Ops {
    using FillRgbaFn = void (*)(std::uint8_t* dst, std::size_t pixelCount, Rgb8 rgb,
                                std::uint8_t alpha) noexcept;
    using BlendSpanOverFn = void (*)(std::uint8_t* dst, std::size_t pixelCount, Rgb8 rgb,
                                     std::uint32_t alpha256) noexcept;
    using BlendSpanAddFn = void (*)(std::uint8_t* dst, std::size_t pixelCount, Rgb8 rgb,
                                    std::uint32_t alpha256) noexcept;
    using ApplyScanlinesRowFn = void (*)(std::uint8_t* row, std::size_t pixelCount,
                                         std::uint32_t bgPacked, std::uint16_t mul256) noexcept;
    using AfterglowRowFn = void (*)(std::uint8_t* curr, std::uint8_t* prev,
                                    std::size_t pixelCount, Rgb8 bg,
                                    std::uint8_t decayQ8) noexcept;
    using DotHaloRowFn = void (*)(std::uint8_t* row, std::size_t pixelCount,
                                  unsigned x0, const HaloParams& params) noexcept;

    FillRgbaFn fillRgba{};
    BlendSpanOverFn blendSpanOver{};
    BlendSpanAddFn blendSpanAdd{};
    ApplyScanlinesRowFn applyScanlinesRow{};
    AfterglowRowFn afterglowRow{};
    DotHaloRowFn dotHaloRow{};
    SimdLevel level{SimdLevel::Scalar};
};

// Runtime-dispatched kernel table and test hooks (defined in holo_simd_scalar.cpp).
const Ops& activeOps() noexcept;
const Ops& opsFor(SimdLevel level) noexcept;
SimdLevel activeSimdLevel() noexcept;
bool simdLevelSupported(SimdLevel level) noexcept;
bool setSimdLevel(SimdLevel level) noexcept;
void resetSimdLevel() noexcept;

// Isolated AVX2 TU entrypoints (defined strictly in holo_simd_avx2.cpp).
bool avx2KernelsAvailable() noexcept;
void fillRgbaAvx2(std::uint8_t* dst, std::size_t pixelCount, Rgb8 rgb,
                  std::uint8_t alpha) noexcept;
void blendSpanOverAvx2(std::uint8_t* dst, std::size_t pixelCount, Rgb8 rgb,
                       std::uint32_t alpha256) noexcept;
void blendSpanAddAvx2(std::uint8_t* dst, std::size_t pixelCount, Rgb8 rgb,
                      std::uint32_t alpha256) noexcept;
void applyScanlinesRowAvx2(std::uint8_t* row, std::size_t pixelCount,
                           std::uint32_t bgPacked, std::uint16_t mul256) noexcept;
void afterglowRowAvx2(std::uint8_t* curr, std::uint8_t* prev, std::size_t pixelCount,
                      Rgb8 bg, std::uint8_t decayQ8) noexcept;
void dotHaloRowAvx2(std::uint8_t* row, std::size_t pixelCount, unsigned x0,
                    const HaloParams& params) noexcept;

// Shared inline fixed-point pixel primitives.
inline std::uint32_t packRgba(Rgb8 rgb, std::uint8_t a = 255) noexcept {
    const std::uint8_t bytes[4]{rgb.r, rgb.g, rgb.b, a};
    std::uint32_t out{};
    std::memcpy(&out, bytes, sizeof(out));
    return out;
}

inline std::uint32_t loadPxU32(const std::uint8_t* px) noexcept {
    std::uint32_t out{};
    std::memcpy(&out, px, sizeof(out));
    return out;
}

inline void storePxU32(std::uint8_t* px, std::uint32_t v) noexcept {
    std::memcpy(px, &v, sizeof(v));
}

inline std::uint32_t overPacked(std::uint32_t dst, std::uint32_t src, std::uint32_t a) noexcept {
    constexpr std::uint32_t kRb = 0x00FF00FFu;
    constexpr std::uint32_t kG = 0x0000FF00u;
    const std::uint32_t inv = 256u - a;
    const std::uint32_t rb = (dst & kRb) * inv + (src & kRb) * a;
    const std::uint32_t g = (dst & kG) * inv + (src & kG) * a;
    return 0xFF000000u | ((rb >> 8u) & kRb) | ((g >> 8u) & kG);
}

inline void blendPxOver(std::uint8_t* px, Rgb8 rgb, std::uint32_t alpha256) noexcept {
    const std::uint32_t a = std::min(alpha256, 256u);
    if (a == 0u) return;
    const std::uint32_t src = packRgba(rgb, 0u);
    storePxU32(px, overPacked(loadPxU32(px), src, a));
}

inline void blendPxLaser(std::uint8_t* px, Rgb8 rgb, std::uint32_t alpha256) noexcept {
    const std::uint32_t a = std::min(alpha256, 256u);
    if (a == 0u) return;
    std::uint32_t src = packRgba(rgb, 0u);
    if (a > 225u) {
        const std::uint32_t hot = ((a - 225u) * 313u) >> 7u;
        src = overPacked(src, 0x00FFFFFFu, std::min(hot, 256u));
    }
    const std::uint32_t blended = overPacked(loadPxU32(px), src, a);
    std::uint8_t n[4]{};
    std::memcpy(n, &blended, sizeof(n));
    px[0] = std::max(px[0], n[0]);
    px[1] = std::max(px[1], n[1]);
    px[2] = std::max(px[2], n[2]);
    px[3] = 255u;
}

inline void blendPxAddScaled(std::uint8_t* px, std::uint32_t addR, std::uint32_t addG,
                             std::uint32_t addB) noexcept {
    const std::uint32_t r = std::uint32_t(px[0]) + addR;
    const std::uint32_t g = std::uint32_t(px[1]) + addG;
    const std::uint32_t b = std::uint32_t(px[2]) + addB;
    const std::uint32_t peak = std::max(r, std::max(g, b));
    const std::uint32_t excess = peak > 255u ? (peak - 255u) : 0u;
    const std::uint32_t overflow = (std::min(excess, 611u) * 107u) >> 8u;
    px[0] = static_cast<std::uint8_t>(std::min(r + overflow, 255u));
    px[1] = static_cast<std::uint8_t>(std::min(g + overflow, 255u));
    px[2] = static_cast<std::uint8_t>(std::min(b + overflow, 255u));
    px[3] = 255u;
}

inline void blendPxAdd(std::uint8_t* px, Rgb8 rgb, std::uint32_t alpha256) noexcept {
    if (alpha256 == 0u) return;
    const auto addR = static_cast<std::uint32_t>(
        std::min<std::uint64_t>((std::uint64_t(rgb.r) * alpha256) >> 8u, 1020u));
    const auto addG = static_cast<std::uint32_t>(
        std::min<std::uint64_t>((std::uint64_t(rgb.g) * alpha256) >> 8u, 1020u));
    const auto addB = static_cast<std::uint32_t>(
        std::min<std::uint64_t>((std::uint64_t(rgb.b) * alpha256) >> 8u, 1020u));
    blendPxAddScaled(px, addR, addG, addB);
}

inline float strokeWeightFast(float dist, float halfWidth, float invGlowR) noexcept {
    if (dist <= halfWidth) return 1.0f;
    const float edge = std::clamp(halfWidth + 0.9f - dist, 0.0f, 1.0f);
    if (invGlowR <= 0.0f) return edge;
    const float t = std::max(0.0f, 1.0f - (dist - halfWidth) * invGlowR);
    const float halo = t * t * 0.22f;
    return std::max(edge, halo);
}

inline bool canUseFastHalo(const HaloParams& params) noexcept {
    const float minD = std::max(params.core, 0.0f) + 0.9f;
    return params.invGlowR > 0.0f && params.alphaScale > 0.0f &&
           params.alphaScale <= 256.0f && params.dy2 >= minD * minD;
}

inline void dotHaloScalarTail(std::uint8_t* row, std::size_t pixelCount, unsigned x0,
                              const HaloParams& params) noexcept {
    for (std::size_t i = 0; i < pixelCount; ++i) {
        const float dx = static_cast<float>(x0 + i) + 0.5f - params.cx;
        const float d = std::sqrt(dx * dx + params.dy2);
        const float w = strokeWeightFast(d, params.core, params.invGlowR) * params.alphaScale;
        const auto a = static_cast<std::uint32_t>(w > 0.0f ? w : 0.0f);
        std::uint8_t* px = row + i * 4u;
        if (params.additive) {
            blendPxLaser(px, params.rgb, a);
        } else {
            blendPxOver(px, params.rgb, a);
        }
    }
}

} // namespace nuski::holo::simd
