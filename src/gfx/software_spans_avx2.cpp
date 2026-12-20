// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "simd_dispatch.h"

#include <cstring>

#if defined(__AVX2__) && (defined(__x86_64__) || defined(_M_X64))
#define NUSKI_HAS_AVX2_TU 1
#include <immintrin.h>
#else
#define NUSKI_HAS_AVX2_TU 0
#endif

namespace nuski::gfx::simd {
namespace {

std::uint8_t mul255FastTail(std::uint8_t value, std::uint8_t alpha) noexcept {
    const unsigned v = unsigned(value) * alpha;
    const unsigned t = v + 128u;
    return static_cast<std::uint8_t>((t + (t >> 8)) >> 8);
}

std::uint8_t saturatingAddTail(std::uint8_t a, std::uint8_t b) noexcept {
    const unsigned sum = unsigned(a) + b;
    return static_cast<std::uint8_t>(sum > 255u ? 255u : sum);
}

Rgba8 scaleRgbaTail(Rgba8 color, std::uint8_t factor) noexcept {
    return {mul255FastTail(color.r, factor), mul255FastTail(color.g, factor),
            mul255FastTail(color.b, factor), mul255FastTail(color.a, factor)};
}

void storePackedTail(std::uint8_t* dst, std::uint32_t packed) noexcept {
    std::memcpy(dst, &packed, sizeof(packed));
}

void blendPixelNativeTail(std::uint8_t* dst, Rgba8 src, std::uint8_t invA) noexcept {
    dst[0] = saturatingAddTail(src.r, mul255FastTail(dst[0], invA));
    dst[1] = saturatingAddTail(src.g, mul255FastTail(dst[1], invA));
    dst[2] = saturatingAddTail(src.b, mul255FastTail(dst[2], invA));
    dst[3] = saturatingAddTail(src.a, mul255FastTail(dst[3], invA));
}

void blendGlyphTail(std::uint8_t* dst, const std::uint8_t* mask,
                    std::size_t count, Rgba8 fbTint, bool darken) noexcept {
    const std::uint8_t* const lut = kGlyphStemDarkeningLut;
    for (std::size_t i = 0; i < count; ++i, dst += 4) {
        const std::uint8_t raw = mask[i];
        if (raw == 0) continue;
        const std::uint8_t a = darken ? lut[raw] : raw;
        const Rgba8 c = scaleRgbaTail(fbTint, a);
        if (c.a == 0) continue;
        if (c.a == 255) {
            dst[0] = c.r;
            dst[1] = c.g;
            dst[2] = c.b;
            dst[3] = c.a;
            continue;
        }
        blendPixelNativeTail(dst, c, static_cast<std::uint8_t>(255u - c.a));
    }
}

#if NUSKI_HAS_AVX2_TU
bool isValidPremulTail(Rgba8 c) noexcept {
    return c.r <= c.a && c.g <= c.a && c.b <= c.a;
}

int packU32ToInt(std::uint32_t packed) noexcept {
    int out{};
    std::memcpy(&out, &packed, sizeof(out));
    return out;
}

int packRgbaToInt(Rgba8 c) noexcept {
    const std::uint8_t bytes[4]{c.r, c.g, c.b, c.a};
    int out{};
    std::memcpy(&out, bytes, sizeof(out));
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

__m128i load128u(const std::uint8_t* ptr) noexcept {
    __m128i v;
    std::memcpy(&v, ptr, sizeof(v));
    return v;
}

void store128u(std::uint8_t* ptr, __m128i v) noexcept {
    std::memcpy(ptr, &v, sizeof(v));
}

__m256i mul255Avx2(__m256i v, __m256i a, __m256i v128) noexcept {
    const __m256i t = _mm256_add_epi16(_mm256_mullo_epi16(v, a), v128);
    return _mm256_srli_epi16(_mm256_add_epi16(t, _mm256_srli_epi16(t, 8)), 8);
}

__m128i mul255Sse2(__m128i v, __m128i a, __m128i v128) noexcept {
    const __m128i t = _mm_add_epi16(_mm_mullo_epi16(v, a), v128);
    return _mm_srli_epi16(_mm_add_epi16(t, _mm_srli_epi16(t, 8)), 8);
}

void blendGlyph8Avx2(std::uint8_t* dst, const std::uint8_t* mask, bool darken,
                     __m256i vTint16, __m256i vZero, __m256i v128,
                     __m256i v255) noexcept {
    const std::uint8_t* const lut = kGlyphStemDarkeningLut;
    short a[8]{};
    for (std::size_t k = 0; k < 8; ++k) {
        const std::uint8_t raw = mask[k];
        a[k] = static_cast<short>(darken ? lut[raw] : raw);
    }
    const __m256i aLo = _mm256_setr_epi16(
        a[0], a[0], a[0], a[0], a[1], a[1], a[1], a[1],
        a[4], a[4], a[4], a[4], a[5], a[5], a[5], a[5]);
    const __m256i aHi = _mm256_setr_epi16(
        a[2], a[2], a[2], a[2], a[3], a[3], a[3], a[3],
        a[6], a[6], a[6], a[6], a[7], a[7], a[7], a[7]);

    const __m256i cLo = mul255Avx2(vTint16, aLo, v128);
    const __m256i cHi = mul255Avx2(vTint16, aHi, v128);
    const __m256i cBytes = _mm256_packus_epi16(cLo, cHi);

    const __m256i alphaLo = _mm256_shufflehi_epi16(_mm256_shufflelo_epi16(cLo, 0xFF), 0xFF);
    const __m256i alphaHi = _mm256_shufflehi_epi16(_mm256_shufflelo_epi16(cHi, 0xFF), 0xFF);
    const __m256i invALo = _mm256_sub_epi16(v255, alphaLo);
    const __m256i invAHi = _mm256_sub_epi16(v255, alphaHi);

    const __m256i d = load256u(dst);
    const __m256i dLo = mul255Avx2(_mm256_unpacklo_epi8(d, vZero), invALo, v128);
    const __m256i dHi = mul255Avx2(_mm256_unpackhi_epi8(d, vZero), invAHi, v128);
    store256u(dst, _mm256_adds_epu8(cBytes, _mm256_packus_epi16(dLo, dHi)));
}
#endif

} // namespace

#if NUSKI_HAS_AVX2_TU

bool avx2KernelsAvailable() noexcept {
    return true;
}

void fillSpanAvx2(std::uint8_t* dst, std::size_t count, std::uint32_t packed) noexcept {
    std::size_t i = 0;
    const __m256i v256 = _mm256_set1_epi32(packU32ToInt(packed));
    for (; i + 8 <= count; i += 8) {
        store256u(dst + i * 4, v256);
    }
    if (i + 4 <= count) {
        store128u(dst + i * 4, _mm256_castsi256_si128(v256));
        i += 4;
    }
    for (; i < count; ++i) {
        storePackedTail(dst + i * 4, packed);
    }
}

void blendSpanConstAvx2(std::uint8_t* dst, std::size_t count, Rgba8 fbSrc) noexcept {
    const std::uint8_t invA = static_cast<std::uint8_t>(255u - fbSrc.a);
    const __m256i vSrc = _mm256_set1_epi32(packRgbaToInt(fbSrc));
    const __m256i vZero = _mm256_setzero_si256();
    const __m256i vInvA = _mm256_set1_epi16(static_cast<short>(invA));
    const __m256i v128 = _mm256_set1_epi16(128);

    std::size_t i = 0;
    for (; i + 8 <= count; i += 8) {
        const __m256i d = load256u(dst + i * 4);
        const __m256i lo = mul255Avx2(_mm256_unpacklo_epi8(d, vZero), vInvA, v128);
        const __m256i hi = mul255Avx2(_mm256_unpackhi_epi8(d, vZero), vInvA, v128);
        store256u(dst + i * 4, _mm256_adds_epu8(vSrc, _mm256_packus_epi16(lo, hi)));
    }
    if (i + 4 <= count) {
        const __m128i d = load128u(dst + i * 4);
        const __m128i vZero128 = _mm256_castsi256_si128(vZero);
        const __m128i vInvA128 = _mm256_castsi256_si128(vInvA);
        const __m128i v128_128 = _mm256_castsi256_si128(v128);
        const __m128i lo = mul255Sse2(_mm_unpacklo_epi8(d, vZero128), vInvA128, v128_128);
        const __m128i hi = mul255Sse2(_mm_unpackhi_epi8(d, vZero128), vInvA128, v128_128);
        store128u(dst + i * 4,
                  _mm_adds_epu8(_mm256_castsi256_si128(vSrc), _mm_packus_epi16(lo, hi)));
        i += 4;
    }
    for (; i < count; ++i) {
        blendPixelNativeTail(dst + i * 4, fbSrc, invA);
    }
}

void blendGlyphSpanAvx2(std::uint8_t* dst, const std::uint8_t* mask, std::size_t count,
                        Rgba8 fbTint, bool darken) noexcept {
    if (!isValidPremulTail(fbTint)) {
        blendGlyphTail(dst, mask, count, fbTint, darken);
        return;
    }
    const short r = static_cast<short>(fbTint.r);
    const short g = static_cast<short>(fbTint.g);
    const short b = static_cast<short>(fbTint.b);
    const short a = static_cast<short>(fbTint.a);
    const __m256i vTint16 = _mm256_setr_epi16(
        r, g, b, a, r, g, b, a, r, g, b, a, r, g, b, a);
    const __m256i vZero = _mm256_setzero_si256();
    const __m256i v128 = _mm256_set1_epi16(128);
    const __m256i v255 = _mm256_set1_epi16(255);

    std::size_t i = 0;
    for (; i + 8 <= count; i += 8) {
        std::uint64_t m8{};
        std::memcpy(&m8, mask + i, sizeof(m8));
        if (m8 == 0) continue;
        blendGlyph8Avx2(dst + i * 4, mask + i, darken, vTint16, vZero, v128, v255);
    }
    if (i < count) {
        blendGlyphTail(dst + i * 4, mask + i, count - i, fbTint, darken);
    }
}

#else

bool avx2KernelsAvailable() noexcept {
    return false;
}

void fillSpanAvx2(std::uint8_t* dst, std::size_t count, std::uint32_t packed) noexcept {
    for (std::size_t i = 0; i < count; ++i) {
        storePackedTail(dst + i * 4, packed);
    }
}

void blendSpanConstAvx2(std::uint8_t* dst, std::size_t count, Rgba8 fbSrc) noexcept {
    const std::uint8_t invA = static_cast<std::uint8_t>(255u - fbSrc.a);
    for (std::size_t i = 0; i < count; ++i) {
        blendPixelNativeTail(dst + i * 4, fbSrc, invA);
    }
}

void blendGlyphSpanAvx2(std::uint8_t* dst, const std::uint8_t* mask, std::size_t count,
                        Rgba8 fbTint, bool darken) noexcept {
    blendGlyphTail(dst, mask, count, fbTint, darken);
}

#endif

} // namespace nuski::gfx::simd
