// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "holo_simd.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>

#if defined(__aarch64__) || defined(_M_ARM64)
#define NUSKI_HOLO_NEON 1
#include <arm_neon.h>
#else
#define NUSKI_HOLO_NEON 0
#endif

#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
#include <intrin.h>
#endif

namespace nuski::holo::simd {
namespace {

void fillRgbaSwar(std::uint8_t* dst, std::size_t pixelCount, Rgb8 rgb,
                  std::uint8_t alpha) noexcept {
    const std::uint32_t packed = packRgba(rgb, alpha);
    const std::uint64_t pair =
        static_cast<std::uint64_t>(packed) | (static_cast<std::uint64_t>(packed) << 32u);
    std::size_t i = 0;
    for (; i + 2u <= pixelCount; i += 2u) {
        std::memcpy(dst + i * 4u, &pair, sizeof(pair));
    }
    if (i < pixelCount) {
        storePxU32(dst + i * 4u, packed);
    }
}

void blendSpanOverSwar(std::uint8_t* dst, std::size_t pixelCount, Rgb8 rgb,
                       std::uint32_t alpha256) noexcept {
    const std::uint32_t a = std::min(alpha256, 256u);
    if (a == 0u || pixelCount == 0u) return;
    if (a == 256u) {
        fillRgbaSwar(dst, pixelCount, rgb, 255u);
        return;
    }
    const std::uint32_t src = packRgba(rgb, 0u);
    for (std::size_t i = 0; i < pixelCount; ++i) {
        std::uint8_t* px = dst + i * 4u;
        storePxU32(px, overPacked(loadPxU32(px), src, a));
    }
}

void blendSpanAddSwar(std::uint8_t* dst, std::size_t pixelCount, Rgb8 rgb,
                      std::uint32_t alpha256) noexcept {
    if (alpha256 == 0u || pixelCount == 0u) return;
    const auto addR = static_cast<std::uint32_t>(
        std::min<std::uint64_t>((std::uint64_t(rgb.r) * alpha256) >> 8u, 1020u));
    const auto addG = static_cast<std::uint32_t>(
        std::min<std::uint64_t>((std::uint64_t(rgb.g) * alpha256) >> 8u, 1020u));
    const auto addB = static_cast<std::uint32_t>(
        std::min<std::uint64_t>((std::uint64_t(rgb.b) * alpha256) >> 8u, 1020u));
    for (std::size_t i = 0; i < pixelCount; ++i) {
        blendPxAddScaled(dst + i * 4u, addR, addG, addB);
    }
}

void applyScanlinesRowSwar(std::uint8_t* row, std::size_t pixelCount,
                           std::uint32_t bgPacked, std::uint16_t mul256) noexcept {
    const std::uint32_t m = std::min<std::uint32_t>(mul256, 256u);
    constexpr std::uint32_t kRb = 0x00FF00FFu;
    constexpr std::uint32_t kG = 0x0000FF00u;
    for (std::size_t i = 0; i < pixelCount; ++i) {
        std::uint8_t* px = row + i * 4u;
        const std::uint32_t v = loadPxU32(px);
        if (v == bgPacked) continue;
        const std::uint32_t rb = (((v & kRb) * m) >> 8u) & kRb;
        const std::uint32_t g = (((v & kG) * m) >> 8u) & kG;
        storePxU32(px, (v & 0xFF000000u) | rb | g);
    }
}

std::uint8_t decayChannel(std::uint8_t cur, std::uint8_t prv, std::uint8_t bg,
                          std::uint16_t decay) noexcept {
    const std::uint16_t diff = prv > bg ? static_cast<std::uint16_t>(prv - bg) : 0u;
    const auto faded = static_cast<std::uint8_t>(bg + ((diff * decay) >> 8u));
    return std::max(cur, faded);
}

void afterglowRowSwar(std::uint8_t* curr, std::uint8_t* prev, std::size_t pixelCount,
                      Rgb8 bg, std::uint8_t decayQ8) noexcept {
    const std::uint16_t decay = decayQ8;
    for (std::size_t i = 0; i < pixelCount; ++i) {
        std::uint8_t* c = curr + i * 4u;
        std::uint8_t* p = prev + i * 4u;
        const std::uint8_t nr = decayChannel(c[0], p[0], bg.r, decay);
        const std::uint8_t ng = decayChannel(c[1], p[1], bg.g, decay);
        const std::uint8_t nb = decayChannel(c[2], p[2], bg.b, decay);
        c[0] = nr;
        c[1] = ng;
        c[2] = nb;
        c[3] = 255u;
        p[0] = nr;
        p[1] = ng;
        p[2] = nb;
        p[3] = 255u;
    }
}

#if !NUSKI_HOLO_NEON
void dotHaloRowSwar(std::uint8_t* row, std::size_t pixelCount, unsigned x0,
                    const HaloParams& params) noexcept {
    dotHaloScalarTail(row, pixelCount, x0, params);
}
#endif

#if NUSKI_HOLO_NEON

uint16x8_t mixNeon(uint16x8_t dst, uint16x8_t src, uint16x8_t a) noexcept {
    return vmlaq_u16(vshlq_n_u16(dst, 8), vsubq_u16(src, dst), a);
}

uint8x16_t compositeNeon(uint8x16_t dst, uint16x8_t src, uint16x8_t a) noexcept {
    const uint16x8_t dst16 = vreinterpretq_u16_u8(dst);
    const uint16x8_t mask = vdupq_n_u16(0x00FFu);
    const uint16x8_t rb = mixNeon(vandq_u16(dst16, mask), vandq_u16(src, mask), a);
    const uint16x8_t ga = mixNeon(vshrq_n_u16(dst16, 8), vshrq_n_u16(src, 8), a);
    const uint16x8_t rgb = vbslq_u16(mask, vshrq_n_u16(rb, 8), ga);
    return vreinterpretq_u8_u32(
        vorrq_u32(vreinterpretq_u32_u16(rgb), vdupq_n_u32(0xFF000000u)));
}

void fillRgbaNeon(std::uint8_t* dst, std::size_t pixelCount, Rgb8 rgb,
                  std::uint8_t alpha) noexcept {
    const std::uint32_t packed = packRgba(rgb, alpha);
    const uint8x16_t v = vreinterpretq_u8_u32(vdupq_n_u32(packed));
    std::size_t i = 0;
    for (; i + 4u <= pixelCount; i += 4u) {
        vst1q_u8(dst + i * 4u, v);
    }
    if (i < pixelCount) {
        fillRgbaSwar(dst + i * 4u, pixelCount - i, rgb, alpha);
    }
}

void blendSpanOverNeon(std::uint8_t* dst, std::size_t pixelCount, Rgb8 rgb,
                       std::uint32_t alpha256) noexcept {
    const std::uint32_t a = std::min(alpha256, 256u);
    if (a == 0u || pixelCount == 0u) return;
    const uint16x8_t src = vreinterpretq_u16_u32(vdupq_n_u32(packRgba(rgb, 0u)));
    const uint16x8_t w = vdupq_n_u16(static_cast<std::uint16_t>(a));
    std::size_t i = 0;
    for (; i + 4u <= pixelCount; i += 4u) {
        vst1q_u8(dst + i * 4u, compositeNeon(vld1q_u8(dst + i * 4u), src, w));
    }
    if (i < pixelCount) {
        blendSpanOverSwar(dst + i * 4u, pixelCount - i, rgb, a);
    }
}

void applyScanlinesRowNeon(std::uint8_t* row, std::size_t pixelCount,
                           std::uint32_t bgPacked, std::uint16_t mul256) noexcept {
    const std::uint16_t m = std::min<std::uint16_t>(mul256, 256u);
    const uint16x8_t mask = vdupq_n_u16(0x00FFu);
    const uint32x4_t vBg = vdupq_n_u32(bgPacked);
    const uint32x4_t vAlpha = vdupq_n_u32(0xFF000000u);
    std::size_t i = 0;
    for (; i + 4u <= pixelCount; i += 4u) {
        const uint8x16_t dst = vld1q_u8(row + i * 4u);
        const uint32x4_t keep = vorrq_u32(vceqq_u32(vreinterpretq_u32_u8(dst), vBg), vAlpha);
        const uint16x8_t lanes = vreinterpretq_u16_u8(dst);
        const uint16x8_t rb = vmulq_n_u16(vandq_u16(lanes, mask), m);
        const uint16x8_t ga = vmulq_n_u16(vshrq_n_u16(lanes, 8), m);
        const uint16x8_t dim = vbslq_u16(mask, vshrq_n_u16(rb, 8), ga);
        vst1q_u8(row + i * 4u,
                 vbslq_u8(vreinterpretq_u8_u32(keep), dst, vreinterpretq_u8_u16(dim)));
    }
    if (i < pixelCount) {
        applyScanlinesRowSwar(row + i * 4u, pixelCount - i, bgPacked, m);
    }
}

void afterglowRowNeon(std::uint8_t* curr, std::uint8_t* prev, std::size_t pixelCount,
                      Rgb8 bg, std::uint8_t decayQ8) noexcept {
    const uint8x16_t vBg = vreinterpretq_u8_u32(vdupq_n_u32(packRgba(bg, 255u)));
    const uint16x8_t mask = vdupq_n_u16(0x00FFu);
    const std::uint16_t decay = decayQ8;
    std::size_t i = 0;
    for (; i + 4u <= pixelCount; i += 4u) {
        const uint8x16_t c = vld1q_u8(curr + i * 4u);
        const uint8x16_t p = vld1q_u8(prev + i * 4u);
        const uint16x8_t diff = vreinterpretq_u16_u8(vqsubq_u8(p, vBg));
        const uint16x8_t rb = vmulq_n_u16(vandq_u16(diff, mask), decay);
        const uint16x8_t ga = vmulq_n_u16(vshrq_n_u16(diff, 8), decay);
        const uint8x16_t scaled = vreinterpretq_u8_u16(vbslq_u16(mask, vshrq_n_u16(rb, 8), ga));
        const uint8x16_t out = vmaxq_u8(c, vqaddq_u8(vBg, scaled));
        vst1q_u8(curr + i * 4u, out);
        vst1q_u8(prev + i * 4u, out);
    }
    if (i < pixelCount) {
        afterglowRowSwar(curr + i * 4u, prev + i * 4u, pixelCount - i, bg, decayQ8);
    }
}

void dotHaloRowNeon(std::uint8_t* row, std::size_t pixelCount, unsigned x0,
                    const HaloParams& params) noexcept {
    if (pixelCount < 4u || !canUseFastHalo(params)) {
        dotHaloScalarTail(row, pixelCount, x0, params);
        return;
    }
    const uint16x8_t src = vreinterpretq_u16_u32(vdupq_n_u32(packRgba(params.rgb, 0u)));
    const float offsets[4]{0.5f, 1.5f, 2.5f, 3.5f};
    float32x4_t x = vaddq_f32(vdupq_n_f32(static_cast<float>(x0)), vld1q_f32(offsets));
    const float32x4_t vCx = vdupq_n_f32(params.cx);
    const float32x4_t vDy2 = vdupq_n_f32(params.dy2);
    const float32x4_t vCore = vdupq_n_f32(params.core);
    const float32x4_t vInvGr = vdupq_n_f32(params.invGlowR);
    const float32x4_t vOne = vdupq_n_f32(1.0f);
    const float32x4_t vZero = vdupq_n_f32(0.0f);
    const float32x4_t vScale = vdupq_n_f32(params.alphaScale);
    const float32x4_t vStep = vdupq_n_f32(4.0f);
    std::size_t i = 0;
    for (; i + 4u <= pixelCount; i += 4u) {
        const float32x4_t dx = vsubq_f32(x, vCx);
        const float32x4_t d = vsubq_f32(vsqrtq_f32(vaddq_f32(vmulq_f32(dx, dx), vDy2)), vCore);
        const float32x4_t t = vmaxq_f32(vZero, vsubq_f32(vOne, vmulq_f32(d, vInvGr)));
        const float32x4_t glow = vmulq_n_f32(vmulq_f32(t, t), 0.22f);
        const uint32x4_t a = vcvtq_u32_f32(vmulq_f32(glow, vScale));
        const uint16x8_t w = vreinterpretq_u16_u32(vorrq_u32(a, vshlq_n_u32(a, 16)));
        const uint8x16_t dst = vld1q_u8(row + i * 4u);
        const uint8x16_t blended = compositeNeon(dst, src, w);
        const uint8x16_t out = params.additive ? vmaxq_u8(dst, blended) : blended;
        const uint8x16_t zeroMask = vreinterpretq_u8_u32(vceqzq_u32(a));
        vst1q_u8(row + i * 4u, vbslq_u8(zeroMask, dst, out));
        x = vaddq_f32(x, vStep);
    }
    if (i < pixelCount) {
        dotHaloScalarTail(row + i * 4u, pixelCount - i, x0 + static_cast<unsigned>(i), params);
    }
}

#endif // NUSKI_HOLO_NEON

bool cpuSupportsAvx2() noexcept {
    if (!avx2KernelsAvailable()) return false;
#if defined(__x86_64__) || defined(_M_X64)
#if defined(_MSC_VER)
    int regs[4]{};
    __cpuidex(regs, 0, 0);
    if (regs[0] < 7) return false;
    __cpuidex(regs, 1, 0);
    const bool osxsave = (regs[2] & (1 << 27)) != 0;
    const bool avx = (regs[2] & (1 << 28)) != 0;
    if (!osxsave || !avx) return false;
    if ((_xgetbv(0) & 0x6ull) != 0x6ull) return false;
    __cpuidex(regs, 7, 0);
    return (regs[1] & (1 << 5)) != 0;
#elif defined(__GNUC__) || defined(__clang__)
    __builtin_cpu_init();
    return __builtin_cpu_supports("avx2") != 0;
#else
    return false;
#endif
#else
    return false;
#endif
}

const std::array<Ops, 2> kOpsTable{{
#if NUSKI_HOLO_NEON
    {fillRgbaNeon, blendSpanOverNeon, blendSpanAddSwar, applyScanlinesRowNeon, afterglowRowNeon,
     dotHaloRowNeon, SimdLevel::Scalar},
#else
    {fillRgbaSwar, blendSpanOverSwar, blendSpanAddSwar, applyScanlinesRowSwar, afterglowRowSwar,
     dotHaloRowSwar, SimdLevel::Scalar},
#endif
    {fillRgbaAvx2, blendSpanOverAvx2, blendSpanAddAvx2, applyScanlinesRowAvx2, afterglowRowAvx2,
     dotHaloRowAvx2, SimdLevel::Avx2},
}};

std::atomic<int>& simdOverrideSlot() noexcept {
    static std::atomic<int> slot{-1};
    return slot;
}

SimdLevel initialLevel() noexcept {
    static const SimdLevel detected =
        simdLevelSupported(SimdLevel::Avx2) ? SimdLevel::Avx2 : SimdLevel::Scalar;
    return detected;
}

} // namespace

bool simdLevelSupported(SimdLevel level) noexcept {
    static const bool hasAvx2 = cpuSupportsAvx2();
    if (level == SimdLevel::Scalar) return true;
    if (level == SimdLevel::Avx2) return hasAvx2;
    return false;
}

SimdLevel activeSimdLevel() noexcept {
    const int ov = simdOverrideSlot().load(std::memory_order_relaxed);
    if (ov >= 0 && ov <= static_cast<int>(SimdLevel::Avx2)) {
        return static_cast<SimdLevel>(ov);
    }
    return initialLevel();
}

const Ops& opsFor(SimdLevel level) noexcept {
    const SimdLevel safe =
        (level == SimdLevel::Avx2 && simdLevelSupported(SimdLevel::Avx2))
            ? SimdLevel::Avx2
            : SimdLevel::Scalar;
    return kOpsTable[static_cast<std::size_t>(safe)];
}

const Ops& activeOps() noexcept {
    return kOpsTable[static_cast<std::size_t>(activeSimdLevel())];
}

bool setSimdLevel(SimdLevel level) noexcept {
    if (!simdLevelSupported(level)) return false;
    simdOverrideSlot().store(static_cast<int>(level), std::memory_order_relaxed);
    return true;
}

void resetSimdLevel() noexcept {
    simdOverrideSlot().store(-1, std::memory_order_relaxed);
}

} // namespace nuski::holo::simd
