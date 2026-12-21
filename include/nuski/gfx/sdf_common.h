// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#ifndef NUSKI_GFX_SDF_COMMON_H
#define NUSKI_GFX_SDF_COMMON_H

// Shader callers can override the scalar math intrinsics before including this file.
// Include Metal's standard library before this header in an MSL shader.
#if defined(__cplusplus) && !defined(__METAL_VERSION__) && !defined(NUSKI_SDF_SHADER)
#define NUSKI_SDF_CPP
#include <algorithm>
#include <cmath>
namespace nuski::gfx::sdf {
#define NUSKI_SDF_INLINE inline
#define NUSKI_SDF_ABS std::abs
#define NUSKI_SDF_MIN std::min
#define NUSKI_SDF_MAX std::max
#define NUSKI_SDF_SQRT std::sqrt
#else
#ifdef __METAL_VERSION__
#define NUSKI_SDF_INTRINSIC(name) metal::name
#else
#define NUSKI_SDF_INTRINSIC(name) name
#endif
#ifndef NUSKI_SDF_INLINE
#ifdef __METAL_VERSION__
#define NUSKI_SDF_INLINE static inline
#else
#define NUSKI_SDF_INLINE
#endif
#endif
#ifndef NUSKI_SDF_ABS
#define NUSKI_SDF_ABS NUSKI_SDF_INTRINSIC(abs)
#endif
#ifndef NUSKI_SDF_MIN
#define NUSKI_SDF_MIN NUSKI_SDF_INTRINSIC(min)
#endif
#ifndef NUSKI_SDF_MAX
#define NUSKI_SDF_MAX NUSKI_SDF_INTRINSIC(max)
#endif
#ifndef NUSKI_SDF_SQRT
#define NUSKI_SDF_SQRT NUSKI_SDF_INTRINSIC(sqrt)
#endif
#endif

NUSKI_SDF_INLINE float sdfClamp(float x, float low, float high) {
    return x >= low ? (x > high ? high : x) : low;
}

NUSKI_SDF_INLINE float sdRoundedBox(float x, float y, float halfWidth, float halfHeight,
                                    float tl, float tr, float br, float bl) {
    // Quilez's quadrant-selected rounded box, with y increasing downwards.
    float radius = x >= 0.0f ? (y >= 0.0f ? br : tr) : (y >= 0.0f ? bl : tl);
    float qx = NUSKI_SDF_ABS(x) - halfWidth + radius;
    float qy = NUSKI_SDF_ABS(y) - halfHeight + radius;
    float u = NUSKI_SDF_MAX(qx, 0.0f);
    float v = NUSKI_SDF_MAX(qy, 0.0f);
    return NUSKI_SDF_MIN(NUSKI_SDF_MAX(qx, qy), 0.0f) + NUSKI_SDF_SQRT(u * u + v * v) - radius;
}

NUSKI_SDF_INLINE float sdfCoverage(float distance) {
    return sdfClamp(0.5f - distance, 0.0f, 1.0f);
}

NUSKI_SDF_INLINE float insetBorderCoverage(float distance, float width) {
    return sdfCoverage(distance) - sdfCoverage(distance + NUSKI_SDF_MAX(width, 0.0f));
}

NUSKI_SDF_INLINE float sdCapsule(float x, float y, float ax, float ay,
                                 float bx, float by, float radius) {
    float vx = bx - ax;
    float vy = by - ay;
    float dx = x - ax;
    float dy = y - ay;
    float lengthSquared = vx * vx + vy * vy;
    float t = lengthSquared > 0.0f ? sdfClamp((dx * vx + dy * vy) / lengthSquared, 0.0f, 1.0f) : 0.0f;
    dx -= t * vx;
    dy -= t * vy;
    return NUSKI_SDF_SQRT(dx * dx + dy * dy) - radius;
}

NUSKI_SDF_INLINE float sdfErf(float x) {
    // Polynomial approximation of 1/(1-erf(x))^(1/4), for x >= 0.
    float a = NUSKI_SDF_ABS(x);
    float p = 1.0f + a * (0.278393f + a * (0.230389f + a * (0.000972f + a * 0.078108f)));
    p *= p;
    float value = 1.0f - 1.0f / (p * p);
    return x < 0.0f ? -value : value;
}

NUSKI_SDF_INLINE float sdfGaussianCdf(float x, float sigma) {
    return 0.5f + 0.5f * sdfErf(x * (0.707106781f / sigma));
}

NUSKI_SDF_INLINE float sdfCornerInset(float y, float halfHeight, float radius) {
    float dy = sdfClamp(NUSKI_SDF_ABS(y) - halfHeight + radius, 0.0f, radius);
    return radius - NUSKI_SDF_SQRT(NUSKI_SDF_MAX(radius * radius - dy * dy, 0.0f));
}

NUSKI_SDF_INLINE float roundedBoxShadow(float x, float y, float halfWidth, float halfHeight,
                                        float tl, float tr, float br, float bl, float sigma) {
    float result = 0.0f;
    if (sigma <= 0.0f) {
        result = sdfCoverage(sdRoundedBox(x, y, halfWidth, halfHeight, tl, tr, br, bl));
    } else {
        // Evan Wallace's separable approximation: integrate the Gaussian over each
        // horizontal slice with erf, and evaluate the changing corner inset at four midpoints.
        float low = NUSKI_SDF_MAX(-halfHeight, y - 3.0f * sigma);
        float high = NUSKI_SDF_MIN(halfHeight, y + 3.0f * sigma);
        if (high > low) {
            float step = (high - low) * 0.25f;
            float weight = sdfGaussianCdf(low - y, sigma);
            for (int i = 0; i < 4; ++i) {
                float middle = low + 0.5f * step;
                float left = -halfWidth + sdfCornerInset(middle, halfHeight, middle < 0.0f ? tl : bl);
                float right = halfWidth - sdfCornerInset(middle, halfHeight, middle < 0.0f ? tr : br);
                float horizontal = sdfGaussianCdf(right - x, sigma) - sdfGaussianCdf(left - x, sigma);
                low += step;
                float nextWeight = sdfGaussianCdf(low - y, sigma);
                result += horizontal * (nextWeight - weight);
                weight = nextWeight;
            }
        }
    }
    return result;
}

#ifdef NUSKI_SDF_CPP
} // namespace nuski::gfx::sdf
#undef NUSKI_SDF_CPP
#undef NUSKI_SDF_INLINE
#undef NUSKI_SDF_ABS
#undef NUSKI_SDF_MIN
#undef NUSKI_SDF_MAX
#undef NUSKI_SDF_SQRT
#endif
#endif
