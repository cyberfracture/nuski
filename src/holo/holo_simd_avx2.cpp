// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "holo_simd.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>

#if defined(__AVX2__) && (defined(__x86_64__) || defined(_M_X64))
#define NUSKI_HOLO_HAS_AVX2_TU 1
#include <immintrin.h>
#else
#define NUSKI_HOLO_HAS_AVX2_TU 0
#endif

namespace nuski::holo::simd {
namespace {

void fillTail(std::uint8_t* dst, std::size_t count, std::uint32_t packed) noexcept {
    for (std::size_t i = 0; i < count; ++i) {
        storePxU32(dst + i * 4u, packed);
    }
}

void blendOverTail(std::uint8_t* dst, std::size_t count, std::uint32_t src,
                   std::uint32_t a) noexcept {
    for (std::size_t i = 0; i < count; ++i) {
        std::uint8_t* px = dst + i * 4u;
        storePxU32(px, overPacked(loadPxU32(px), src, a));
    }
}

void scanlinesTail(std::uint8_t* row, std::size_t count, std::uint32_t bgPacked,
                   std::uint32_t mul) noexcept {
    constexpr std::uint32_t kRb = 0x00FF00FFu;
    constexpr std::uint32_t kG = 0x0000FF00u;
    for (std::size_t i = 0; i < count; ++i) {
        std::uint8_t* px = row + i * 4u;
        const std::uint32_t v = loadPxU32(px);
        if (v == bgPacked) continue;
        const std::uint32_t rb = (((v & kRb) * mul) >> 8u) & kRb;
        const std::uint32_t g = (((v & kG) * mul) >> 8u) & kG;
        storePxU32(px, (v & 0xFF000000u) | rb | g);
    }
}

void afterglowTail(std::uint8_t* curr, std::uint8_t* prev, std::size_t count, Rgb8 bg,
                   std::uint8_t decayQ8) noexcept {
    const std::uint16_t decay = decayQ8;
    const std::uint8_t bgArr[3]{bg.r, bg.g, bg.b};
    for (std::size_t i = 0; i < count; ++i) {
        std::uint8_t* c = curr + i * 4u;
        std::uint8_t* p = prev + i * 4u;
        for (int ch = 0; ch < 3; ++ch) {
            const std::uint16_t d = p[ch] > bgArr[ch] ? static_cast<std::uint16_t>(p[ch] - bgArr[ch]) : 0u;
            const auto faded = static_cast<std::uint8_t>(bgArr[ch] + ((d * decay) >> 8u));
            const std::uint8_t out = std::max(c[ch], faded);
            c[ch] = out;
            p[ch] = out;
        }
        c[3] = 255u;
        p[3] = 255u;
    }
}

#if NUSKI_HOLO_HAS_AVX2_TU

int packU32ToInt(std::uint32_t v) noexcept {
    int out{};
    std::memcpy(&out, &v, sizeof(out));
    return out;
}

__m256i load256u(const std::uint8_t* ptr) noexcept {
    __m256i v;
    std::memcpy(&v, ptr, sizeof(v));
    return v;
}

void store256u(std::uint8_t* ptr, __m256i v) noexcept {
    std::memcpy(ptr, &v, sizeof(v));
}

void store128u(std::uint8_t* ptr, __m128i v) noexcept {
    std::memcpy(ptr, &v, sizeof(v));
}

__m256i mixAvx2(__m256i dst, __m256i src, __m256i a) noexcept {
    const __m256i delta = _mm256_sub_epi16(src, dst);
    return _mm256_add_epi16(_mm256_slli_epi16(dst, 8), _mm256_mullo_epi16(delta, a));
}

__m256i compositeAvx2(__m256i dst, __m256i src, __m256i a) noexcept {
    const __m256i mask = _mm256_set1_epi32(0x00FF00FF);
    const __m256i rb = mixAvx2(_mm256_and_si256(dst, mask), _mm256_and_si256(src, mask), a);
    const __m256i ga = mixAvx2(_mm256_srli_epi16(dst, 8), _mm256_srli_epi16(src, 8), a);
    const __m256i rgb =
        _mm256_or_si256(_mm256_srli_epi16(rb, 8), _mm256_andnot_si256(mask, ga));
    return _mm256_or_si256(rgb, _mm256_set1_epi32(packU32ToInt(0xFF000000u)));
}

__m256i addOverdriveHalf(__m256i pixels16, __m256i vAdd, __m256i maskRgb,
                         __m256i v255, __m256i v611, __m256i v107,
                         __m256i vAlpha255) noexcept {
    const __m256i sum = _mm256_add_epi16(_mm256_and_si256(pixels16, maskRgb), vAdd);
    const __m256i rot1 =
        _mm256_shufflehi_epi16(_mm256_shufflelo_epi16(sum, _MM_SHUFFLE(3, 0, 2, 1)),
                               _MM_SHUFFLE(3, 0, 2, 1));
    const __m256i m1 = _mm256_max_epi16(sum, rot1);
    const __m256i rot2 =
        _mm256_shufflehi_epi16(_mm256_shufflelo_epi16(m1, _MM_SHUFFLE(3, 0, 2, 1)),
                               _MM_SHUFFLE(3, 0, 2, 1));
    const __m256i peak = _mm256_max_epi16(m1, rot2);
    const __m256i excess = _mm256_min_epi16(_mm256_subs_epu16(peak, v255), v611);
    const __m256i overflow = _mm256_srli_epi16(_mm256_mullo_epi16(excess, v107), 8);
    return _mm256_or_si256(_mm256_add_epi16(sum, overflow), vAlpha255);
}

#endif // NUSKI_HOLO_HAS_AVX2_TU

} // namespace

#if NUSKI_HOLO_HAS_AVX2_TU

bool avx2KernelsAvailable() noexcept {
    return true;
}

void fillRgbaAvx2(std::uint8_t* dst, std::size_t pixelCount, Rgb8 rgb,
                  std::uint8_t alpha) noexcept {
    const std::uint32_t packed = packRgba(rgb, alpha);
    const __m256i v256 = _mm256_set1_epi32(packU32ToInt(packed));
    std::size_t i = 0;
    for (; i + 8u <= pixelCount; i += 8u) {
        store256u(dst + i * 4u, v256);
    }
    if (i + 4u <= pixelCount) {
        store128u(dst + i * 4u, _mm256_castsi256_si128(v256));
        i += 4u;
    }
    fillTail(dst + i * 4u, pixelCount - i, packed);
}

void blendSpanOverAvx2(std::uint8_t* dst, std::size_t pixelCount, Rgb8 rgb,
                       std::uint32_t alpha256) noexcept {
    const std::uint32_t a = std::min(alpha256, 256u);
    if (a == 0u || pixelCount == 0u) return;
    if (a == 256u) {
        fillRgbaAvx2(dst, pixelCount, rgb, 255u);
        return;
    }
    const std::uint32_t srcPacked = packRgba(rgb, 0u);
    const __m256i vSrc = _mm256_set1_epi32(packU32ToInt(srcPacked));
    const __m256i vWeight = _mm256_set1_epi16(static_cast<short>(a));
    std::size_t i = 0;
    for (; i + 8u <= pixelCount; i += 8u) {
        store256u(dst + i * 4u, compositeAvx2(load256u(dst + i * 4u), vSrc, vWeight));
    }
    blendOverTail(dst + i * 4u, pixelCount - i, srcPacked, a);
}

void blendSpanAddAvx2(std::uint8_t* dst, std::size_t pixelCount, Rgb8 rgb,
                      std::uint32_t alpha256) noexcept {
    if (alpha256 == 0u || pixelCount == 0u) return;
    const auto addR = static_cast<std::uint32_t>(
        std::min<std::uint64_t>((std::uint64_t(rgb.r) * alpha256) >> 8u, 1020u));
    const auto addG = static_cast<std::uint32_t>(
        std::min<std::uint64_t>((std::uint64_t(rgb.g) * alpha256) >> 8u, 1020u));
    const auto addB = static_cast<std::uint32_t>(
        std::min<std::uint64_t>((std::uint64_t(rgb.b) * alpha256) >> 8u, 1020u));
    const auto r16 = static_cast<short>(addR);
    const auto g16 = static_cast<short>(addG);
    const auto b16 = static_cast<short>(addB);
    const __m256i vAdd =
        _mm256_setr_epi16(r16, g16, b16, 0, r16, g16, b16, 0,
                          r16, g16, b16, 0, r16, g16, b16, 0);
    const __m256i maskRgb =
        _mm256_setr_epi16(-1, -1, -1, 0, -1, -1, -1, 0, -1, -1, -1, 0, -1, -1, -1, 0);
    const __m256i vAlpha255 =
        _mm256_setr_epi16(0, 0, 0, 255, 0, 0, 0, 255, 0, 0, 0, 255, 0, 0, 0, 255);
    const __m256i vZero = _mm256_setzero_si256();
    const __m256i v255 = _mm256_set1_epi16(255);
    const __m256i v611 = _mm256_set1_epi16(611);
    const __m256i v107 = _mm256_set1_epi16(107);

    std::size_t i = 0;
    for (; i + 8u <= pixelCount; i += 8u) {
        const __m256i d = load256u(dst + i * 4u);
        const __m256i lo = addOverdriveHalf(
            _mm256_unpacklo_epi8(d, vZero), vAdd, maskRgb, v255, v611, v107, vAlpha255);
        const __m256i hi = addOverdriveHalf(
            _mm256_unpackhi_epi8(d, vZero), vAdd, maskRgb, v255, v611, v107, vAlpha255);
        store256u(dst + i * 4u, _mm256_packus_epi16(lo, hi));
    }
    for (; i < pixelCount; ++i) {
        blendPxAddScaled(dst + i * 4u, addR, addG, addB);
    }
}

void applyScanlinesRowAvx2(std::uint8_t* row, std::size_t pixelCount,
                           std::uint32_t bgPacked, std::uint16_t mul256) noexcept {
    const std::uint32_t m = std::min<std::uint32_t>(mul256, 256u);
    const __m256i mask = _mm256_set1_epi32(0x00FF00FF);
    const __m256i factor = _mm256_set1_epi16(static_cast<short>(m));
    const __m256i vBg = _mm256_set1_epi32(packU32ToInt(bgPacked));
    const __m256i vAlphaKeep = _mm256_set1_epi32(packU32ToInt(0xFF000000u));
    std::size_t i = 0;
    for (; i + 8u <= pixelCount; i += 8u) {
        const __m256i dst = load256u(row + i * 4u);
        const __m256i keep = _mm256_or_si256(_mm256_cmpeq_epi32(dst, vBg), vAlphaKeep);
        const __m256i rb = _mm256_mullo_epi16(_mm256_and_si256(dst, mask), factor);
        const __m256i ga = _mm256_mullo_epi16(_mm256_srli_epi16(dst, 8), factor);
        const __m256i dim =
            _mm256_or_si256(_mm256_srli_epi16(rb, 8), _mm256_andnot_si256(mask, ga));
        store256u(row + i * 4u, _mm256_blendv_epi8(dim, dst, keep));
    }
    scanlinesTail(row + i * 4u, pixelCount - i, bgPacked, m);
}

void afterglowRowAvx2(std::uint8_t* curr, std::uint8_t* prev, std::size_t pixelCount,
                      Rgb8 bg, std::uint8_t decayQ8) noexcept {
    const __m256i vBg = _mm256_set1_epi32(packU32ToInt(packRgba(bg, 255u)));
    const __m256i mask = _mm256_set1_epi32(0x00FF00FF);
    const __m256i vDecay = _mm256_set1_epi16(static_cast<short>(decayQ8));
    std::size_t i = 0;
    for (; i + 8u <= pixelCount; i += 8u) {
        const __m256i c = load256u(curr + i * 4u);
        const __m256i p = load256u(prev + i * 4u);
        const __m256i diff = _mm256_subs_epu8(p, vBg);
        const __m256i rb =
            _mm256_srli_epi16(_mm256_mullo_epi16(_mm256_and_si256(diff, mask), vDecay), 8);
        const __m256i ga =
            _mm256_andnot_si256(mask, _mm256_mullo_epi16(_mm256_srli_epi16(diff, 8), vDecay));
        const __m256i faded = _mm256_adds_epu8(vBg, _mm256_or_si256(rb, ga));
        const __m256i out = _mm256_max_epu8(c, faded);
        store256u(curr + i * 4u, out);
        store256u(prev + i * 4u, out);
    }
    afterglowTail(curr + i * 4u, prev + i * 4u, pixelCount - i, bg, decayQ8);
}

void dotHaloRowAvx2(std::uint8_t* row, std::size_t pixelCount, unsigned x0,
                    const HaloParams& params) noexcept {
    if (pixelCount < 8u || !canUseFastHalo(params)) {
        dotHaloScalarTail(row, pixelCount, x0, params);
        return;
    }
    const __m256i vSrc = _mm256_set1_epi32(packU32ToInt(packRgba(params.rgb, 0u)));
    const __m256i vZeroI = _mm256_setzero_si256();
    const __m256 vCx = _mm256_set1_ps(params.cx);
    const __m256 vDy2 = _mm256_set1_ps(params.dy2);
    const __m256 vCore = _mm256_set1_ps(params.core);
    const __m256 vInvGr = _mm256_set1_ps(params.invGlowR);
    const __m256 vOne = _mm256_set1_ps(1.0f);
    const __m256 vZeroF = _mm256_setzero_ps();
    const __m256 vHaloK = _mm256_set1_ps(0.22f);
    const __m256 vScale = _mm256_set1_ps(params.alphaScale);
    const __m256 vStep = _mm256_set1_ps(8.0f);
    __m256 x = _mm256_add_ps(_mm256_set1_ps(static_cast<float>(x0)),
                             _mm256_setr_ps(0.5f, 1.5f, 2.5f, 3.5f, 4.5f, 5.5f, 6.5f, 7.5f));

    std::size_t i = 0;
    for (; i + 8u <= pixelCount; i += 8u) {
        const __m256 dx = _mm256_sub_ps(x, vCx);
        const __m256 d =
            _mm256_sub_ps(_mm256_sqrt_ps(_mm256_add_ps(_mm256_mul_ps(dx, dx), vDy2)), vCore);
        const __m256 t = _mm256_max_ps(vZeroF, _mm256_sub_ps(vOne, _mm256_mul_ps(d, vInvGr)));
        const __m256 glow = _mm256_mul_ps(_mm256_mul_ps(t, t), vHaloK);
        const __m256i a = _mm256_cvttps_epi32(_mm256_mul_ps(glow, vScale));
        const __m256i weights = _mm256_or_si256(a, _mm256_slli_epi32(a, 16));
        const __m256i dst = load256u(row + i * 4u);
        const __m256i blended = compositeAvx2(dst, vSrc, weights);
        const __m256i out = params.additive ? _mm256_max_epu8(dst, blended) : blended;
        const __m256i zeroMask = _mm256_cmpeq_epi32(a, vZeroI);
        store256u(row + i * 4u, _mm256_blendv_epi8(out, dst, zeroMask));
        x = _mm256_add_ps(x, vStep);
    }
    if (i < pixelCount) {
        dotHaloScalarTail(row + i * 4u, pixelCount - i, x0 + static_cast<unsigned>(i), params);
    }
}

#else

bool avx2KernelsAvailable() noexcept {
    return false;
}

void fillRgbaAvx2(std::uint8_t* dst, std::size_t pixelCount, Rgb8 rgb,
                  std::uint8_t alpha) noexcept {
    fillTail(dst, pixelCount, packRgba(rgb, alpha));
}

void blendSpanOverAvx2(std::uint8_t* dst, std::size_t pixelCount, Rgb8 rgb,
                       std::uint32_t alpha256) noexcept {
    const std::uint32_t a = std::min(alpha256, 256u);
    if (a == 0u || pixelCount == 0u) return;
    blendOverTail(dst, pixelCount, packRgba(rgb, 0u), a);
}

void blendSpanAddAvx2(std::uint8_t* dst, std::size_t pixelCount, Rgb8 rgb,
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

void applyScanlinesRowAvx2(std::uint8_t* row, std::size_t pixelCount,
                           std::uint32_t bgPacked, std::uint16_t mul256) noexcept {
    scanlinesTail(row, pixelCount, bgPacked, std::min<std::uint32_t>(mul256, 256u));
}

void afterglowRowAvx2(std::uint8_t* curr, std::uint8_t* prev, std::size_t pixelCount,
                      Rgb8 bg, std::uint8_t decayQ8) noexcept {
    afterglowTail(curr, prev, pixelCount, bg, decayQ8);
}

void dotHaloRowAvx2(std::uint8_t* row, std::size_t pixelCount, unsigned x0,
                    const HaloParams& params) noexcept {
    dotHaloScalarTail(row, pixelCount, x0, params);
}

#endif // NUSKI_HOLO_HAS_AVX2_TU

} // namespace nuski::holo::simd
