// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "nuski/gfx/software_backend.h"

#include "nuski/core/thread_pool.h"
#include "nuski/gfx/damage_plan.h"
#include "nuski/gfx/sdf_common.h"
#include "raster_bounds.h"
#include "simd_dispatch.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cctype>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

#if defined(__SSE2__) || (defined(_MSC_VER) && (defined(_M_X64) || _M_IX86_FP >= 2))
#define NUSKI_SW_SSE2 1
#include <emmintrin.h>
#elif defined(__ARM_NEON) || defined(__aarch64__)
#define NUSKI_SW_NEON 1
#include <arm_neon.h>
#endif

#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
#include <intrin.h>
#endif

namespace nuski::gfx {
namespace {

using detail::PixelBox;
constexpr unsigned kTileSize = DamageTracker::kTileSize;
constexpr std::uint16_t kExtendedPrimFlags = Rotated | TileRepeat | RoundedSprite;

struct FrameTarget {
    std::uint8_t* pixels{};
    unsigned width{};
    unsigned height{};
    FramebufferFormat format{FramebufferFormat::BGRA8};
};

std::uint8_t coverageByte(float value) {
    if (!(value > 0)) return 0;
    return static_cast<std::uint8_t>(std::min(value, 1.0f) * 255 + 0.5f);
}

std::uint8_t mul255Fast(std::uint8_t value, std::uint8_t alpha) noexcept {
    const unsigned v = unsigned(value) * alpha;
    const unsigned t = v + 128u;
    return static_cast<std::uint8_t>((t + (t >> 8)) >> 8);
}

std::uint8_t saturatingAdd(std::uint8_t a, std::uint8_t b) noexcept {
    const unsigned sum = unsigned(a) + b;
    return static_cast<std::uint8_t>(sum > 255u ? 255u : sum);
}

Rgba8 scale(Rgba8 color, std::uint8_t factor) noexcept {
    return {mul255Fast(color.r, factor), mul255Fast(color.g, factor),
            mul255Fast(color.b, factor), mul255Fast(color.a, factor)};
}

void storePacked(std::uint8_t* dst, std::uint32_t packed) noexcept {
    std::memcpy(dst, &packed, sizeof(packed));
}

void blendPixelNative(std::uint8_t* dst, Rgba8 src, std::uint8_t invA) noexcept {
    dst[0] = saturatingAdd(src.r, mul255Fast(dst[0], invA));
    dst[1] = saturatingAdd(src.g, mul255Fast(dst[1], invA));
    dst[2] = saturatingAdd(src.b, mul255Fast(dst[2], invA));
    dst[3] = saturatingAdd(src.a, mul255Fast(dst[3], invA));
}

void blendGlyphScalar(std::uint8_t* dst, const std::uint8_t* mask,
                      std::size_t count, Rgba8 fbTint, bool darken) noexcept {
    for (std::size_t i = 0; i < count; ++i, dst += 4) {
        const std::uint8_t raw = mask[i];
        if (raw == 0) continue;
        const std::uint8_t a = darken ? glyphStemDarkening[raw] : raw;
        const Rgba8 c = scale(fbTint, a);
        if (c.a == 0) continue;
        if (c.a == 255) {
            dst[0] = c.r;
            dst[1] = c.g;
            dst[2] = c.b;
            dst[3] = c.a;
            continue;
        }
        blendPixelNative(dst, c, static_cast<std::uint8_t>(255u - c.a));
    }
}

Rgba8 add(Rgba8 a, Rgba8 b) noexcept {
    return {saturatingAdd(a.r, b.r), saturatingAdd(a.g, b.g),
            saturatingAdd(a.b, b.b), saturatingAdd(a.a, b.a)};
}

std::uint8_t lerpByte(std::uint8_t a, std::uint8_t b, unsigned t) noexcept {
    return static_cast<std::uint8_t>((a * (256 - t) + b * t + 128) / 256);
}

Rgba8 lerp(Rgba8 a, Rgba8 b, unsigned t) noexcept {
    return {lerpByte(a.r, b.r, t), lerpByte(a.g, b.g, t),
            lerpByte(a.b, b.b, t), lerpByte(a.a, b.a, t)};
}

Rgba8 toFramebufferColor(Rgba8 color, FramebufferFormat format) noexcept {
    if (format == FramebufferFormat::BGRA8) std::swap(color.r, color.b);
    return color;
}

std::uint32_t packFramebufferColor(Rgba8 color, FramebufferFormat format) noexcept {
    const Rgba8 fb = toFramebufferColor(color, format);
    const std::array<std::uint8_t, 4> bytes{fb.r, fb.g, fb.b, fb.a};
    return std::bit_cast<std::uint32_t>(bytes);
}

void fillSpanScalar(std::uint8_t* dst, std::size_t count, std::uint32_t packed) noexcept {
    for (std::size_t i = 0; i < count; ++i) {
        storePacked(dst + i * 4, packed);
    }
}

void blendSpanConstScalar(std::uint8_t* dst, std::size_t count, Rgba8 src) noexcept {
    const std::uint8_t invA = static_cast<std::uint8_t>(255u - src.a);
    for (std::size_t i = 0; i < count; ++i) {
        blendPixelNative(dst + i * 4, src, invA);
    }
}

#if defined(NUSKI_SW_SSE2)
__m128i load128u(const std::uint8_t* ptr) noexcept {
    __m128i v;
    std::memcpy(&v, ptr, sizeof(v));
    return v;
}

void store128u(std::uint8_t* ptr, __m128i v) noexcept {
    std::memcpy(ptr, &v, sizeof(v));
}

__m128i mul255Sse2(__m128i v, __m128i a, __m128i v128) noexcept {
    const __m128i t = _mm_add_epi16(_mm_mullo_epi16(v, a), v128);
    return _mm_srli_epi16(_mm_add_epi16(t, _mm_srli_epi16(t, 8)), 8);
}

void fillSpanSse2(std::uint8_t* dst, std::size_t count, std::uint32_t packed) noexcept {
    std::size_t i = 0;
    const __m128i v = _mm_set1_epi32(std::bit_cast<int>(packed));
    for (; i + 4 <= count; i += 4) {
        store128u(dst + i * 4, v);
    }
    for (; i < count; ++i) {
        storePacked(dst + i * 4, packed);
    }
}

void blendSpanConstSse2(std::uint8_t* dst, std::size_t count, Rgba8 src) noexcept {
    const std::uint8_t invA = static_cast<std::uint8_t>(255u - src.a);
    std::size_t i = 0;
    const std::array<std::uint8_t, 4> srcBytes{src.r, src.g, src.b, src.a};
    const __m128i vSrc = _mm_set1_epi32(std::bit_cast<int>(srcBytes));
    const __m128i vZero = _mm_setzero_si128();
    const __m128i vInvA = _mm_set1_epi16(static_cast<short>(invA));
    const __m128i v128 = _mm_set1_epi16(128);
    for (; i + 4 <= count; i += 4) {
        const __m128i d = load128u(dst + i * 4);
        const __m128i lo = mul255Sse2(_mm_unpacklo_epi8(d, vZero), vInvA, v128);
        const __m128i hi = mul255Sse2(_mm_unpackhi_epi8(d, vZero), vInvA, v128);
        store128u(dst + i * 4, _mm_adds_epu8(vSrc, _mm_packus_epi16(lo, hi)));
    }
    for (; i < count; ++i) {
        blendPixelNative(dst + i * 4, src, invA);
    }
}

void blendGlyph4Sse2(std::uint8_t* dst, const std::uint8_t* mask, bool darken,
                     __m128i vTint16, __m128i vZero, __m128i v128, __m128i v255) noexcept {
    std::array<short, 4> a{};
    for (std::size_t k = 0; k < 4; ++k) {
        const std::uint8_t raw = mask[k];
        a[k] = static_cast<short>(darken ? glyphStemDarkening[raw] : raw);
    }
    const __m128i aLo = _mm_setr_epi16(a[0], a[0], a[0], a[0], a[1], a[1], a[1], a[1]);
    const __m128i aHi = _mm_setr_epi16(a[2], a[2], a[2], a[2], a[3], a[3], a[3], a[3]);
    const __m128i cLo = mul255Sse2(vTint16, aLo, v128);
    const __m128i cHi = mul255Sse2(vTint16, aHi, v128);
    const __m128i cBytes = _mm_packus_epi16(cLo, cHi);
    const __m128i alphaLo = _mm_shufflehi_epi16(_mm_shufflelo_epi16(cLo, 0xFF), 0xFF);
    const __m128i alphaHi = _mm_shufflehi_epi16(_mm_shufflelo_epi16(cHi, 0xFF), 0xFF);
    const __m128i invALo = _mm_sub_epi16(v255, alphaLo);
    const __m128i invAHi = _mm_sub_epi16(v255, alphaHi);
    const __m128i d = load128u(dst);
    const __m128i dLo = mul255Sse2(_mm_unpacklo_epi8(d, vZero), invALo, v128);
    const __m128i dHi = mul255Sse2(_mm_unpackhi_epi8(d, vZero), invAHi, v128);
    store128u(dst, _mm_adds_epu8(cBytes, _mm_packus_epi16(dLo, dHi)));
}

bool isValidPremul(Rgba8 c) noexcept {
    return c.r <= c.a && c.g <= c.a && c.b <= c.a;
}

void blendGlyphSpanSse2(std::uint8_t* dst, const std::uint8_t* mask, std::size_t count,
                        Rgba8 fbTint, bool darken) noexcept {
    if (!isValidPremul(fbTint)) {
        blendGlyphScalar(dst, mask, count, fbTint, darken);
        return;
    }
    const short r = static_cast<short>(fbTint.r);
    const short g = static_cast<short>(fbTint.g);
    const short b = static_cast<short>(fbTint.b);
    const short a = static_cast<short>(fbTint.a);
    const __m128i vTint16 = _mm_setr_epi16(r, g, b, a, r, g, b, a);
    const __m128i vZero = _mm_setzero_si128();
    const __m128i v128 = _mm_set1_epi16(128);
    const __m128i v255 = _mm_set1_epi16(255);

    std::size_t i = 0;
    for (; i + 4 <= count; i += 4) {
        std::uint32_t m4{};
        std::memcpy(&m4, mask + i, sizeof(m4));
        if (m4 == 0) continue;
        blendGlyph4Sse2(dst + i * 4, mask + i, darken, vTint16, vZero, v128, v255);
    }
    if (i < count) {
        blendGlyphScalar(dst + i * 4, mask + i, count - i, fbTint, darken);
    }
}
#elif defined(NUSKI_SW_NEON)
void fillSpanNeon(std::uint8_t* dst, std::size_t count, std::uint32_t packed) noexcept {
    std::size_t i = 0;
    const uint8x16_t v = vreinterpretq_u8_u32(vdupq_n_u32(packed));
    for (; i + 4 <= count; i += 4) {
        vst1q_u8(dst + i * 4, v);
    }
    for (; i < count; ++i) {
        storePacked(dst + i * 4, packed);
    }
}

void blendSpanConstNeon(std::uint8_t* dst, std::size_t count, Rgba8 src) noexcept {
    const std::uint8_t invA = static_cast<std::uint8_t>(255u - src.a);
    std::size_t i = 0;
    const std::array<std::uint8_t, 4> srcBytes{src.r, src.g, src.b, src.a};
    const uint8x16_t vSrc =
        vreinterpretq_u8_u32(vdupq_n_u32(std::bit_cast<std::uint32_t>(srcBytes)));
    const uint8x8_t vInvA = vdup_n_u8(invA);
    const uint16x8_t v128 = vdupq_n_u16(128);
    for (; i + 4 <= count; i += 4) {
        std::uint8_t* ptr = dst + i * 4;
        const uint8x16_t d = vld1q_u8(ptr);
        uint16x8_t lo = vmlal_u8(v128, vget_low_u8(d), vInvA);
        uint16x8_t hi = vmlal_u8(v128, vget_high_u8(d), vInvA);
        lo = vshrq_n_u16(vaddq_u16(lo, vshrq_n_u16(lo, 8)), 8);
        hi = vshrq_n_u16(vaddq_u16(hi, vshrq_n_u16(hi, 8)), 8);
        const uint8x16_t scaled = vcombine_u8(vmovn_u16(lo), vmovn_u16(hi));
        vst1q_u8(ptr, vqaddq_u8(vSrc, scaled));
    }
    for (; i < count; ++i) {
        blendPixelNative(dst + i * 4, src, invA);
    }
}
#endif

void fillSpan(std::uint8_t* dst, std::size_t count, std::uint32_t packed) noexcept {
    simd::activeSpanOps().fillSpan(dst, count, packed);
}

void blendSpanNative(std::uint8_t* dst, std::size_t count, Rgba8 src) noexcept {
    simd::activeSpanOps().blendSpanConst(dst, count, src);
}

void blendPixel(std::uint8_t* dst, Rgba8 color, FramebufferFormat format) noexcept {
    if (color.a == 0) return;
    const Rgba8 fb = toFramebufferColor(color, format);
    if (fb.a == 255) {
        dst[0] = fb.r;
        dst[1] = fb.g;
        dst[2] = fb.b;
        dst[3] = fb.a;
        return;
    }
    blendPixelNative(dst, fb, static_cast<std::uint8_t>(255u - fb.a));
}

void applyConstantSpan(std::uint8_t* dst, std::size_t count, Rgba8 color,
                       FramebufferFormat format) noexcept {
    if (color.a == 0 || count == 0) return;
    if (color.a == 255) {
        fillSpan(dst, count, packFramebufferColor(color, format));
        return;
    }
    blendSpanNative(dst, count, toFramebufferColor(color, format));
}

void fillBoxPacked(FrameTarget target, PixelBox box, std::uint32_t packed) noexcept {
    if (box.empty()) return;
    const std::size_t count = static_cast<std::size_t>(box.right - box.left);
    const std::size_t rowStride = std::size_t(target.width) * 4;
    std::size_t offset = (std::size_t(box.top) * target.width + std::size_t(box.left)) * 4;
    if (count == 1) {
        for (int y = box.top; y < box.bottom; ++y) {
            std::memcpy(target.pixels + offset, &packed, sizeof(packed));
            offset += rowStride;
        }
        return;
    }
    if (count == 2) {
        const std::array<std::uint32_t, 2> pair{packed, packed};
        for (int y = box.top; y < box.bottom; ++y) {
            std::memcpy(target.pixels + offset, pair.data(), sizeof(pair));
            offset += rowStride;
        }
        return;
    }
    const auto fill = simd::activeSpanOps().fillSpan;
    for (int y = box.top; y < box.bottom; ++y) {
        fill(target.pixels + offset, count, packed);
        offset += rowStride;
    }
}

float boxDistance(float x, float y, ClipRect box) {
    const float hw = (box.x1 - box.x0) * 0.5f, hh = (box.y1 - box.y0) * 0.5f;
    return sdf::sdRoundedBox(x - box.x0 - hw, y - box.y0 - hh, hw, hh,
                             box.r_tl, box.r_tr, box.r_br, box.r_bl);
}

bool contains(ClipRect box, float x, float y) {
    return x >= box.x0 && x < box.x1 && y >= box.y0 && y < box.y1;
}

bool hasCorners(ClipRect box) {
    return box.r_tl > 0 || box.r_tr > 0 || box.r_br > 0 || box.r_bl > 0;
}

std::uint8_t clipCoverage(const DrawList& list, std::uint16_t id, float x, float y) {
    std::uint8_t coverage = 255;
    while (id != 0) {
        const auto box = list.clips()[id];
        if (!contains(box, x, y)) return 0;
        if (hasCorners(box)) {
            coverage = std::min(coverage, coverageByte(sdf::sdfCoverage(boxDistance(x, y, box))));
        }
        id = list.clipParents()[id];
    }
    return coverage;
}

ClipRect primBox(const DrawPrim& p) {
    return {p.x0, p.y0, p.x1, p.y1, p.p0, p.p1, p.p2, p.p3};
}

struct Texture {
    std::span<const std::uint8_t> pixels;
    unsigned size{};
    AtlasFormat format{};

    Rgba8 texel(unsigned x, unsigned y) const {
        const auto index = y * size + x;
        if (format == AtlasFormat::R8) return {0, 0, 0, pixels[index]};
        const auto* p = pixels.data() + index * 4;
        return {p[0], p[1], p[2], p[3]};
    }

    Rgba8 sample(float x, float y, bool bilinear) const;
    Rgba8 sampleTiled(float p0, float p1, float p2, float p3,
                      float tu, float tv, bool bilinear) const;
};

Rgba8 Texture::sample(float x, float y, bool bilinear) const {
    if (size == 0 || !std::isfinite(x) || !std::isfinite(y)) return {};
    const float offset = bilinear ? 0.5f : 0.0f;
    x = std::clamp(x - offset, 0.0f, float(size - 1));
    y = std::clamp(y - offset, 0.0f, float(size - 1));
    const auto x0 = unsigned(x), y0 = unsigned(y);
    if (!bilinear) return texel(x0, y0);
    const auto x1 = std::min(x0 + 1, size - 1), y1 = std::min(y0 + 1, size - 1);
    const auto u = unsigned((x - x0) * 256 + 0.5f), v = unsigned((y - y0) * 256 + 0.5f);
    return lerp(lerp(texel(x0, y0), texel(x1, y0), u), lerp(texel(x0, y1), texel(x1, y1), u), v);
}

Rgba8 Texture::sampleTiled(float p0, float p1, float p2, float p3,
                           float tu, float tv, bool bilinear) const {
    if (size == 0 || !std::isfinite(tu) || !std::isfinite(tv)) return {};
    const int side = static_cast<int>(size);
    const int subX0 = std::clamp(static_cast<int>(std::floor(p0 * SkylineAtlas::maxSize + 0.5f)), 0, side - 1);
    const int subY0 = std::clamp(static_cast<int>(std::floor(p1 * SkylineAtlas::maxSize + 0.5f)), 0, side - 1);
    const int subX1 = std::clamp(static_cast<int>(std::floor(p2 * SkylineAtlas::maxSize + 0.5f)), subX0 + 1, side);
    const int subY1 = std::clamp(static_cast<int>(std::floor(p3 * SkylineAtlas::maxSize + 0.5f)), subY0 + 1, side);
    const int subW = subX1 - subX0;
    const int subH = subY1 - subY0;
    const float lx = tu * float(subW);
    const float ly = tv * float(subH);
    if (!bilinear) {
        const int wx = sdf::sdfWrapTexel(static_cast<int>(std::floor(lx)), subW);
        const int wy = sdf::sdfWrapTexel(static_cast<int>(std::floor(ly)), subH);
        return texel(unsigned(subX0 + wx), unsigned(subY0 + wy));
    }
    const float xyX = lx - 0.5f, xyY = ly - 0.5f;
    const float flX = std::floor(xyX), flY = std::floor(xyY);
    const int loRawX = static_cast<int>(flX), loRawY = static_cast<int>(flY);
    const auto x0 = unsigned(subX0 + sdf::sdfWrapTexel(loRawX, subW));
    const auto y0 = unsigned(subY0 + sdf::sdfWrapTexel(loRawY, subH));
    const auto x1 = unsigned(subX0 + sdf::sdfWrapTexel(loRawX + 1, subW));
    const auto y1 = unsigned(subY0 + sdf::sdfWrapTexel(loRawY + 1, subH));
    const auto u = unsigned(std::clamp(xyX - flX, 0.0f, 1.0f) * 256.0f + 0.5f);
    const auto v = unsigned(std::clamp(xyY - flY, 0.0f, 1.0f) * 256.0f + 0.5f);
    return lerp(lerp(texel(x0, y0), texel(x1, y0), u), lerp(texel(x0, y1), texel(x1, y1), u), v);
}

Texture makeTexture(const DrawPrim& p, const SkylineAtlas& atlas) {
    if (p.kind != std::uint8_t(PrimKind::GlyphMask) &&
        p.kind != std::uint8_t(PrimKind::SpriteRgba)) {
        return {};
    }
    return {atlas.pagePixels(p.atlas_page), atlas.pageSize(p.atlas_page), atlas.format()};
}

unsigned gradientStep(float y, float y0, float y1) noexcept {
    const float span = y1 - y0;
    if (!(span > 0.0f) || !std::isfinite(span)) return 0;
    const float ratio = (y - y0) / span;
    if (!std::isfinite(ratio)) return 0;
    return static_cast<unsigned>(std::clamp(ratio, 0.0f, 1.0f) * 256.0f + 0.5f);
}

void primRelCoords(const DrawPrim& p, float x, float y, float hw, float hh,
                   float& lx, float& ly) noexcept {
    if ((p.flags & Rotated) == 0) {
        lx = x - p.x0 - hw;
        ly = y - p.y0 - hh;
        return;
    }
    const float dx = x - (p.x0 + p.x1) * 0.5f;
    const float dy = y - (p.y0 + p.y1) * 0.5f;
    const float c = sdf::unpackRotCos(p.reserved);
    const float s = sdf::unpackRotSin(p.reserved);
    lx = sdf::invRotateX(dx, dy, c, s);
    ly = sdf::invRotateY(dx, dy, c, s);
}

Rgba8 rectColor(const DrawPrim& p, float x, float y) {
    const float hw = (p.x1 - p.x0) * 0.5f, hh = (p.y1 - p.y0) * 0.5f;
    float lx{}, ly{};
    primRelCoords(p, x, y, hw, hh, lx, ly);
    const float distance = sdf::sdRoundedBox(lx, ly, hw, hh, p.p0, p.p1, p.p2, p.p3);
    const auto fill = Rgba8::unpack(p.fill_rgba);
    const auto aux = Rgba8::unpack(p.aux_rgba);
    const auto outer = coverageByte(sdf::sdfCoverage(distance));
    if (p.param_8_8 != 0) {
        const auto border = coverageByte(sdf::insetBorderCoverage(distance, p.param_8_8 / 256.0f));
        return add(scale(fill, std::uint8_t(outer - std::min(outer, border))), scale(aux, border));
    }
    if (p.flags & VerticalGradient) {
        const float gy = (p.flags & Rotated) != 0 ? (p.y0 + ly + hh) : y;
        return scale(lerp(fill, aux, gradientStep(gy, p.y0, p.y1)), outer);
    }
    return scale(fill, outer);
}

Rgba8 shadowColor(const DrawPrim& p, float x, float y) {
    float rx = x - (p.x0 + (p.x1 - p.x0) * 0.5f);
    float ry = y - (p.y0 + (p.y1 - p.y0) * 0.5f);
    if ((p.flags & Rotated) != 0) {
        const float dx = x - (p.x0 + p.x1) * 0.5f;
        const float dy = y - (p.y0 + p.y1) * 0.5f;
        const float c = sdf::unpackRotCos(p.reserved);
        const float s = sdf::unpackRotSin(p.reserved);
        rx = sdf::invRotateX(dx, dy, c, s);
        ry = sdf::invRotateY(dx, dy, c, s);
    }
    const float coverage = sdf::roundedBoxShadow(rx, ry, p.aux0, p.aux1,
                                                 p.p0, p.p1, p.p2, p.p3, p.param_8_8 / 256.0f);
    return scale(Rgba8::unpack(p.fill_rgba), coverageByte(coverage));
}

Rgba8 sampleSpriteTexel(const DrawPrim& p, const Texture& texture,
                        float localX, float localY, float w, float h, bool rounded) {
    const bool bilinear = (p.flags & Bilinear) != 0;
    if ((p.flags & TileRepeat) != 0 && p.aux0 > 0.0f && p.aux1 > 0.0f) {
        const float rawU = localX / p.aux0, rawV = localY / p.aux1;
        return texture.sampleTiled(p.p0, p.p1, p.p2, p.p3,
                                   rawU - std::floor(rawU), rawV - std::floor(rawV), bilinear);
    }
    float u = localX / w, v = localY / h;
    if (rounded) {
        u = std::clamp(u, 0.0f, 1.0f);
        v = std::clamp(v, 0.0f, 1.0f);
    }
    return texture.sample((p.p0 + u * (p.p2 - p.p0)) * SkylineAtlas::maxSize,
                          (p.p1 + v * (p.p3 - p.p1)) * SkylineAtlas::maxSize, bilinear);
}

bool imageLocalCoords(const DrawPrim& p, float x, float y,
                      float& localX, float& localY, std::uint8_t& roundCov) {
    const float w = p.x1 - p.x0, h = p.y1 - p.y0;
    if (!(w > 0.0f && h > 0.0f)) return false;
    const float hw = w * 0.5f, hh = h * 0.5f;
    float lx{}, ly{};
    if ((p.flags & Rotated) != 0) {
        primRelCoords(p, x, y, hw, hh, lx, ly);
        localX = lx + hw;
        localY = ly + hh;
    } else {
        localX = x - p.x0;
        localY = y - p.y0;
        lx = localX - hw;
        ly = localY - hh;
    }
    if (p.kind == std::uint8_t(PrimKind::SpriteRgba) && (p.flags & RoundedSprite) != 0) {
        const float r = sdf::sdfClamp(p.param_8_8 / 256.0f, 0.0f, std::min(hw, hh));
        roundCov = coverageByte(sdf::sdfCoverage(sdf::sdRoundedBox(lx, ly, hw, hh, r, r, r, r)));
        return roundCov != 0;
    }
    roundCov = 255;
    if ((p.flags & Rotated) != 0) {
        return localX >= 0.0f && localX < w && localY >= 0.0f && localY < h;
    }
    return contains(primBox(p), x, y);
}

Rgba8 imageColor(const DrawPrim& p, float x, float y, const Texture& texture) {
    float localX{}, localY{};
    std::uint8_t roundCov = 255;
    if (!imageLocalCoords(p, x, y, localX, localY, roundCov)) return {};
    const float w = p.x1 - p.x0, h = p.y1 - p.y0;
    const auto tint = Rgba8::unpack(p.fill_rgba);
    if (p.kind == std::uint8_t(PrimKind::GlyphMask)) {
        const float u = localX / w, v = localY / h;
        const auto sample = texture.sample((p.p0 + u * (p.p2 - p.p0)) * SkylineAtlas::maxSize,
                                           (p.p1 + v * (p.p3 - p.p1)) * SkylineAtlas::maxSize,
                                           (p.flags & Bilinear) != 0);
        return scale(tint, p.flags & StemDarkening ? glyphStemDarkening[sample.a] : sample.a);
    }
    const bool rounded = (p.flags & RoundedSprite) != 0;
    const auto sample = sampleSpriteTexel(p, texture, localX, localY, w, h, rounded);
    const Rgba8 tinted{mul255Fast(sample.r, tint.r), mul255Fast(sample.g, tint.g),
                       mul255Fast(sample.b, tint.b), mul255Fast(sample.a, tint.a)};
    return rounded ? scale(tinted, roundCov) : tinted;
}

Rgba8 shade(const DrawPrim& p, float x, float y, const Texture& texture) {
    switch (static_cast<PrimKind>(p.kind)) {
    case PrimKind::RoundedRect: return rectColor(p, x, y);
    case PrimKind::Shadow: return shadowColor(p, x, y);
    case PrimKind::GlyphMask:
    case PrimKind::SpriteRgba: return imageColor(p, x, y, texture);
    case PrimKind::Capsule:
        return scale(Rgba8::unpack(p.fill_rgba), coverageByte(sdf::sdfCoverage(
            sdf::sdCapsule(x, y, p.p0, p.p1, p.p2, p.p3, p.param_8_8 / 256.0f))));
    }
    return {};
}

bool safeInteriorCoord(float v) {
    return std::isfinite(v) && std::abs(v) <= 65536.0f;
}

bool safeInteriorBounds(const DrawPrim& p) {
    for (float v : {p.x0, p.y0, p.x1, p.y1, p.p0, p.p1, p.p2, p.p3}) {
        if (!safeInteriorCoord(v)) return false;
    }
    return true;
}

bool safeRoundedInterior(const DrawPrim& p) {
    return safeInteriorBounds(p) && p.p0 >= 0.0f && p.p1 >= 0.0f && p.p2 >= 0.0f && p.p3 >= 0.0f;
}

bool isInteger(float v) {
    return std::floor(v) == v;
}

bool allInteger(float a, float b, float c, float d) {
    return isInteger(a) && isInteger(b) && isInteger(c) && isInteger(d);
}

bool inAtlasRange(float x0, float y0, float x1, float y1, unsigned size) {
    const float limit = float(size);
    return x0 >= 0.0f && y0 >= 0.0f && x1 <= limit && y1 <= limit;
}

bool validExactGlyphBox(const DrawPrim& p, float uvX0, float uvY0, float uvX1, float uvY1) {
    const float w = p.x1 - p.x0, h = p.y1 - p.y0;
    return w > 0.0f && h > 0.0f && uvX1 - uvX0 == w && uvY1 - uvY0 == h;
}

bool isUnfilteredR8Glyph(const DrawPrim& p, const Texture& tex) {
    return p.kind == std::uint8_t(PrimKind::GlyphMask) && (p.flags & Bilinear) == 0 &&
           tex.format == AtlasFormat::R8 && tex.size > 0 &&
           tex.pixels.size() >= std::size_t(tex.size) * tex.size && safeInteriorBounds(p);
}

struct ExactGlyphInfo {
    int x0{}, y0{};
    unsigned uvX0{}, uvY0{};
    bool valid{};
};

ExactGlyphInfo matchExact1to1Glyph(const DrawPrim& p, const Texture& tex) {
    if ((p.flags & kExtendedPrimFlags) != 0) return {};
    if (!isUnfilteredR8Glyph(p, tex) || !allInteger(p.x0, p.y0, p.x1, p.y1)) return {};
    const float uvX0 = p.p0 * SkylineAtlas::maxSize, uvY0 = p.p1 * SkylineAtlas::maxSize;
    const float uvX1 = p.p2 * SkylineAtlas::maxSize, uvY1 = p.p3 * SkylineAtlas::maxSize;
    if (!allInteger(uvX0, uvY0, uvX1, uvY1)) return {};
    if (!inAtlasRange(uvX0, uvY0, uvX1, uvY1, tex.size)) return {};
    if (!validExactGlyphBox(p, uvX0, uvY0, uvX1, uvY1)) return {};
    return {int(p.x0), int(p.y0), unsigned(uvX0), unsigned(uvY0), true};
}

enum class RectInteriorKind : std::uint8_t { Skip, SolidOpaque, SolidTranslucent, Gradient };

RectInteriorKind classifyRectInterior(const DrawPrim& p) noexcept {
    if (p.param_8_8 == 0 && (p.flags & VerticalGradient) != 0) return RectInteriorKind::Gradient;
    const std::uint8_t alpha = static_cast<std::uint8_t>(p.fill_rgba >> 24);
    if (alpha == 0) return RectInteriorKind::Skip;
    return alpha == 255 ? RectInteriorKind::SolidOpaque : RectInteriorKind::SolidTranslucent;
}

bool isOpaqueSolidInterior(const DrawPrim& p, bool fastClip) noexcept {
    if ((p.flags & kExtendedPrimFlags) != 0) return false;
    if (!fastClip || p.kind != std::uint8_t(PrimKind::RoundedRect)) return false;
    if ((p.fill_rgba >> 24) != 255) return false;
    return p.param_8_8 != 0 || (p.flags & VerticalGradient) == 0;
}

unsigned coveredTileEnd(int edge, unsigned limit, unsigned tiles, unsigned tileSize) noexcept {
    return unsigned(edge) >= limit ? tiles : unsigned(edge) / tileSize;
}

bool inRange(unsigned value, unsigned begin, unsigned end) noexcept {
    return value >= begin && value < end;
}

PixelBox computeRectInterior(const DrawPrim& p, unsigned width, unsigned height, PixelBox clip) {
    if (!safeRoundedInterior(p)) return {};
    const float maxRadius = std::max({0.0f, p.p0, p.p1, p.p2, p.p3});
    const float borderWidth = p.param_8_8 / 256.0f;
    const float margin = std::max(maxRadius, borderWidth) + 1.0f;
    const int left = static_cast<int>(std::clamp(std::ceil(p.x0 + margin), 0.0f, float(width)));
    const int right = static_cast<int>(std::clamp(std::floor(p.x1 - margin), 0.0f, float(width)));
    const int top = static_cast<int>(std::clamp(std::ceil(p.y0 + margin), 0.0f, float(height)));
    const int bottom = static_cast<int>(std::clamp(std::floor(p.y1 - margin), 0.0f, float(height)));
    return PixelBox{left, right, top, bottom}.intersected(clip);
}

void drawRoundedRectEdgeSpan(FrameTarget target, const DrawPrim& p, int y, int left, int right) {
    auto* row = target.pixels + std::size_t(y) * target.width * 4;
    const float py = float(y) + 0.5f;
    for (int x = left; x < right; ++x) {
        blendPixel(row + std::size_t(x) * 4, rectColor(p, float(x) + 0.5f, py), target.format);
    }
}

void fillRectInteriorRow(FrameTarget target, const DrawPrim& p, RectInteriorKind kind,
                         std::uint32_t packedFill, Rgba8 fbFill, int y, int left, int right) {
    if (kind == RectInteriorKind::Skip || left >= right) return;
    auto* dst = target.pixels + (std::size_t(y) * target.width + std::size_t(left)) * 4;
    const std::size_t count = static_cast<std::size_t>(right - left);
    if (kind == RectInteriorKind::SolidOpaque) {
        fillSpan(dst, count, packedFill);
        return;
    }
    if (kind == RectInteriorKind::SolidTranslucent) {
        blendSpanNative(dst, count, fbFill);
        return;
    }
    const float py = float(y) + 0.5f;
    const Rgba8 rowColor =
        lerp(Rgba8::unpack(p.fill_rgba), Rgba8::unpack(p.aux_rgba), gradientStep(py, p.y0, p.y1));
    applyConstantSpan(dst, count, rowColor, target.format);
}

int clampSpanLeft(float x, PixelBox box) noexcept {
    const float lo = float(box.left);
    const float hi = float(box.right);
    return static_cast<int>(std::clamp(std::ceil(x - 0.5f), lo, hi));
}

int clampSpanRight(float x, PixelBox box) noexcept {
    const float lo = float(box.left);
    const float hi = float(box.right);
    return static_cast<int>(std::clamp(std::floor(x - 0.5f) + 1.0f, lo, hi));
}

bool computeScanlineInteriorSpan(const DrawPrim& p, float ay, float hh,
                                 float rL, float rR, PixelBox box,
                                 int& outL, int& outR) noexcept {
    const float borderW = p.param_8_8 / 256.0f;
    if (ay > hh - borderW - 1.0f) return false;
    const float marginL = (ay <= hh - rL - 1.0f ? borderW : std::max(rL, borderW)) + 1.0f;
    const float marginR = (ay <= hh - rR - 1.0f ? borderW : std::max(rR, borderW)) + 1.0f;
    outL = clampSpanLeft(p.x0 + marginL, box);
    outR = clampSpanRight(p.x1 - marginR, box);
    return outL < outR;
}

bool computeScanlineFlatEdgeSpan(const DrawPrim& p, float ay, float hh,
                                 float rL, float rR, PixelBox box,
                                 int& outL, int& outR) noexcept {
    const float qyL = ay - hh + rL;
    const float qyR = ay - hh + rR;
    const float flatLeft = p.x0 + rL - std::min(0.0f, qyL) + 1.0f;
    const float flatRight = p.x1 - rR + std::min(0.0f, qyR) - 1.0f;
    outL = clampSpanLeft(flatLeft, box);
    outR = clampSpanRight(flatRight, box);
    return outL < outR;
}

void drawRoundedRectFlatEdgeRow(FrameTarget target, const DrawPrim& p, PixelBox box,
                                int y, float py, float rL, float rR,
                                int flatL, int flatR) {
    const Rgba8 cL = rectColor(p, float(flatL) + 0.5f, py);
    const Rgba8 cR = (rL == rR) ? cL : rectColor(p, float(flatR - 1) + 0.5f, py);
    if (cL != cR) {
        drawRoundedRectEdgeSpan(target, p, y, box.left, box.right);
        return;
    }
    drawRoundedRectEdgeSpan(target, p, y, box.left, flatL);
    auto* dst = target.pixels + (std::size_t(y) * target.width + std::size_t(flatL)) * 4;
    applyConstantSpan(dst, static_cast<std::size_t>(flatR - flatL), cL, target.format);
    drawRoundedRectEdgeSpan(target, p, y, flatR, box.right);
}

void drawRoundedRectClassifiedRow(FrameTarget target, const DrawPrim& p, PixelBox box,
                                  RectInteriorKind kind, std::uint32_t packedFill,
                                  Rgba8 fbFill, int y) {
    const float hh = (p.y1 - p.y0) * 0.5f;
    const float py = float(y) + 0.5f;
    const float ly = (py - p.y0) - hh;
    const float ay = std::abs(ly);
    const float rL = ly >= 0.0f ? p.p3 : p.p0;
    const float rR = ly >= 0.0f ? p.p2 : p.p1;
    int flatL = 0;
    int flatR = 0;
    if (computeScanlineInteriorSpan(p, ay, hh, rL, rR, box, flatL, flatR)) {
        drawRoundedRectEdgeSpan(target, p, y, box.left, flatL);
        fillRectInteriorRow(target, p, kind, packedFill, fbFill, y, flatL, flatR);
        drawRoundedRectEdgeSpan(target, p, y, flatR, box.right);
        return;
    }
    if (computeScanlineFlatEdgeSpan(p, ay, hh, rL, rR, box, flatL, flatR)) {
        drawRoundedRectFlatEdgeRow(target, p, box, y, py, rL, rR, flatL, flatR);
        return;
    }
    drawRoundedRectEdgeSpan(target, p, y, box.left, box.right);
}

bool coversFullBoxWidth(PixelBox inner, PixelBox box) noexcept {
    return !inner.empty() && inner.left == box.left && inner.right == box.right;
}

void drawRoundedRectInteriorBand(FrameTarget target, const DrawPrim& p, PixelBox box,
                                 PixelBox inner, RectInteriorKind kind,
                                 std::uint32_t packedFill, Rgba8 fbFill) {
    for (int y = box.top; y < inner.top; ++y) {
        drawRoundedRectClassifiedRow(target, p, box, kind, packedFill, fbFill, y);
    }
    if (kind != RectInteriorKind::Skip) {
        for (int y = inner.top; y < inner.bottom; ++y) {
            fillRectInteriorRow(target, p, kind, packedFill, fbFill, y, inner.left, inner.right);
        }
    }
    for (int y = inner.bottom; y < box.bottom; ++y) {
        drawRoundedRectClassifiedRow(target, p, box, kind, packedFill, fbFill, y);
    }
}

// Pixel centers on either side of an integer edge have exactly 0 or 1
// coverage. Discard the conservative AA fringe, even for one-pixel lines.
bool isPlainPixelRect(const DrawPrim& p, RectInteriorKind kind) {
    return kind == RectInteriorKind::SolidOpaque && p.param_8_8 == 0 &&
           p.p0 == 0 && p.p1 == 0 && p.p2 == 0 && p.p3 == 0 &&
           allInteger(p.x0, p.y0, p.x1, p.y1);
}

bool isPlainOpaquePixelRectPrim(const DrawList& list, const DrawPrim& p,
                                unsigned width, unsigned height) {
    if (p.kind != std::uint8_t(PrimKind::RoundedRect) ||
        (p.flags & kExtendedPrimFlags) != 0) {
        return false;
    }
    const auto bounds = detail::rasterBounds(list, p, width, height);
    if (!bounds.fastClip || !safeRoundedInterior(p) || p.x1 <= p.x0 || p.y1 <= p.y0) {
        return false;
    }
    return isPlainPixelRect(p, classifyRectInterior(p));
}

bool containsOnlyPlainOpaquePixelRects(const DrawList& list, unsigned width, unsigned height) {
    for (const auto& prim : list.prims()) {
        if (!isPlainOpaquePixelRectPrim(list, prim, width, height)) return false;
    }
    return true;
}

void drawRoundedRectFast(FrameTarget target, const DrawPrim& p, PixelBox box) {
    if ((p.flags & kExtendedPrimFlags) != 0 || !safeRoundedInterior(p) ||
        p.x1 <= p.x0 || p.y1 <= p.y0) {
        for (int y = box.top; y < box.bottom; ++y) {
            drawRoundedRectEdgeSpan(target, p, y, box.left, box.right);
        }
        return;
    }
    const RectInteriorKind kind = classifyRectInterior(p);
    const Rgba8 fill = Rgba8::unpack(p.fill_rgba);
    const std::uint32_t packedFill = packFramebufferColor(fill, target.format);
    if (isPlainPixelRect(p, kind)) {
        const auto visible = box.intersected({int(p.x0), int(p.x1), int(p.y0), int(p.y1)});
        if (!visible.empty()) fillBoxPacked(target, visible, packedFill);
        return;
    }
    const Rgba8 fbFill = toFramebufferColor(fill, target.format);
    const PixelBox inner = computeRectInterior(p, target.width, target.height, box);
    if (coversFullBoxWidth(inner, box)) {
        drawRoundedRectInteriorBand(target, p, box, inner, kind, packedFill, fbFill);
        return;
    }
    for (int y = box.top; y < box.bottom; ++y) {
        drawRoundedRectClassifiedRow(target, p, box, kind, packedFill, fbFill, y);
    }
}

void drawGlyphRow1to1(std::uint8_t* dst, const std::uint8_t* src, int count,
                      Rgba8 fbTint, bool darken) noexcept {
    if (count <= 0) return;
    simd::activeSpanOps().blendGlyphSpan(dst, src, static_cast<std::size_t>(count), fbTint, darken);
}

void drawGlyphExact1to1(FrameTarget target, const DrawPrim& p, const ExactGlyphInfo& info,
                       const Texture& texture, PixelBox box) {
    const Rgba8 tint = Rgba8::unpack(p.fill_rgba);
    if (tint.a == 0) return;
    const PixelBox clipped = box.intersected({info.x0, int(p.x1), info.y0, int(p.y1)});
    if (clipped.empty()) return;
    const Rgba8 fbTint = toFramebufferColor(tint, target.format);
    const bool darken = (p.flags & StemDarkening) != 0;
    const std::uint8_t* const maskBase = texture.pixels.data();
    const std::size_t maskOffsetX = std::size_t(info.uvX0) + std::size_t(clipped.left - info.x0);
    const int count = clipped.right - clipped.left;
    for (int y = clipped.top; y < clipped.bottom; ++y) {
        const std::size_t maskRow =
            std::size_t(info.uvY0 + unsigned(y - info.y0)) * texture.size + maskOffsetX;
        auto* dst = target.pixels + (std::size_t(y) * target.width + std::size_t(clipped.left)) * 4;
        drawGlyphRow1to1(dst, maskBase + maskRow, count, fbTint, darken);
    }
}

void drawGeneralFast(FrameTarget target, const DrawPrim& p, const Texture& texture, PixelBox box) {
    for (int y = box.top; y < box.bottom; ++y) {
        auto* row = target.pixels + std::size_t(y) * target.width * 4;
        const float py = float(y) + 0.5f;
        for (int x = box.left; x < box.right; ++x) {
            blendPixel(row + std::size_t(x) * 4, shade(p, float(x) + 0.5f, py, texture), target.format);
        }
    }
}

void drawClipped(FrameTarget target, const DrawList& list, const DrawPrim& p,
                 const Texture& texture, PixelBox box) {
    for (int y = box.top; y < box.bottom; ++y) {
        auto* row = target.pixels + std::size_t(y) * target.width * 4;
        const float py = float(y) + 0.5f;
        for (int x = box.left; x < box.right; ++x) {
            const float px = float(x) + 0.5f;
            const auto clip = clipCoverage(list, p.clip_id, px, py);
            if (clip == 0) continue;
            blendPixel(row + std::size_t(x) * 4, scale(shade(p, px, py, texture), clip), target.format);
        }
    }
}

bool asciiEqualIgnoreCase(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        const auto ca = static_cast<unsigned char>(a[i]);
        const auto cb = static_cast<unsigned char>(b[i]);
        if (std::tolower(ca) != std::tolower(cb)) return false;
    }
    return true;
}

std::optional<std::string> readSimdEnvVar() {
#if defined(_MSC_VER)
    char* buf = nullptr;
    std::size_t len = 0;
    if (_dupenv_s(&buf, &len, "NUSKI_SIMD") != 0 || buf == nullptr) return std::nullopt;
    std::string value(buf);
    std::free(buf);
    return value;
#else
    const char* env = std::getenv("NUSKI_SIMD");
    if (env == nullptr) return std::nullopt;
    return std::string(env);
#endif
}

bool cpuSupportsSse2() noexcept {
#if defined(NUSKI_SW_SSE2)
#if defined(__x86_64__) || defined(_M_X64)
    return true;
#elif defined(__GNUC__) || defined(__clang__)
    __builtin_cpu_init();
    return __builtin_cpu_supports("sse2") != 0;
#else
    return true;
#endif
#else
    return false;
#endif
}

bool cpuSupportsAvx2() noexcept {
    if (!simd::avx2KernelsAvailable()) return false;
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

const std::array<simd::SpanOps, 3> kSpanOpsTable{{
    {fillSpanScalar, blendSpanConstScalar, blendGlyphScalar, simd::SimdLevel::Scalar},
#if defined(NUSKI_SW_SSE2)
    {fillSpanSse2, blendSpanConstSse2, blendGlyphSpanSse2, simd::SimdLevel::Sse2},
#elif defined(NUSKI_SW_NEON)
    {fillSpanNeon, blendSpanConstNeon, blendGlyphScalar, simd::SimdLevel::Sse2},
#else
    {fillSpanScalar, blendSpanConstScalar, blendGlyphScalar, simd::SimdLevel::Scalar},
#endif
    {simd::fillSpanAvx2, simd::blendSpanConstAvx2, simd::blendGlyphSpanAvx2, simd::SimdLevel::Avx2},
}};

std::atomic<int>& simdOverrideSlot() noexcept {
    static std::atomic<int> slot{-1};
    return slot;
}

simd::SimdLevel detectBestSimdLevel() noexcept {
    if (simd::simdLevelSupported(simd::SimdLevel::Avx2)) return simd::SimdLevel::Avx2;
    if (simd::simdLevelSupported(simd::SimdLevel::Sse2)) return simd::SimdLevel::Sse2;
    return simd::SimdLevel::Scalar;
}

simd::SimdLevel clampSupportedSimdLevel(simd::SimdLevel requested) noexcept {
    if (requested == simd::SimdLevel::Avx2 && simd::simdLevelSupported(simd::SimdLevel::Avx2)) {
        return simd::SimdLevel::Avx2;
    }
    if (requested != simd::SimdLevel::Scalar && simd::simdLevelSupported(simd::SimdLevel::Sse2)) {
        return simd::SimdLevel::Sse2;
    }
    return simd::SimdLevel::Scalar;
}

simd::SimdLevel detectInitialSimdLevel() noexcept {
    if (const auto env = readSimdEnvVar(); env.has_value()) {
        if (const auto parsed = simd::parseSimdEnv(*env); parsed.has_value()) {
            return clampSupportedSimdLevel(*parsed);
        }
    }
    return detectBestSimdLevel();
}

simd::SimdLevel initialSimdLevel() noexcept {
    static const simd::SimdLevel level = detectInitialSimdLevel();
    return level;
}

#if defined(NUSKI_SW_NEON)
bool envRequestsScalar() noexcept {
    static const bool requested = [] {
        if (const auto env = readSimdEnvVar(); env.has_value()) {
            return simd::parseSimdEnv(*env) == simd::SimdLevel::Scalar;
        }
        return false;
    }();
    return requested;
}
#endif

} // namespace

namespace simd {

const std::uint8_t* const kGlyphStemDarkeningLut = glyphStemDarkening.data();

std::optional<SimdLevel> parseSimdEnv(std::string_view value) noexcept {
    if (asciiEqualIgnoreCase(value, "scalar")) return SimdLevel::Scalar;
    if (asciiEqualIgnoreCase(value, "sse2")) return SimdLevel::Sse2;
    if (asciiEqualIgnoreCase(value, "avx2")) return SimdLevel::Avx2;
    return std::nullopt;
}

std::string_view simdLevelName(SimdLevel level) noexcept {
    switch (level) {
    case SimdLevel::Scalar: return "scalar";
    case SimdLevel::Sse2: return "sse2";
    case SimdLevel::Avx2: return "avx2";
    }
    return "scalar";
}

bool simdLevelSupported(SimdLevel level) noexcept {
    static const bool hasSse2 = cpuSupportsSse2();
    static const bool hasAvx2 = cpuSupportsAvx2();
    switch (level) {
    case SimdLevel::Scalar: return true;
    case SimdLevel::Sse2: return hasSse2;
    case SimdLevel::Avx2: return hasAvx2;
    }
    return false;
}

SimdLevel activeSimdLevel() noexcept {
    const int ov = simdOverrideSlot().load(std::memory_order_relaxed);
    if (ov >= 0 && ov <= static_cast<int>(SimdLevel::Avx2)) {
        return static_cast<SimdLevel>(ov);
    }
    return initialSimdLevel();
}

const SpanOps& spanOpsFor(SimdLevel level) noexcept {
    const SimdLevel safe = clampSupportedSimdLevel(level);
    return kSpanOpsTable[static_cast<std::size_t>(safe)];
}

const SpanOps& activeSpanOps() noexcept {
    const SimdLevel level = activeSimdLevel();
#if defined(NUSKI_SW_NEON)
    if (level == SimdLevel::Scalar &&
        simdOverrideSlot().load(std::memory_order_relaxed) < 0 &&
        !envRequestsScalar()) {
        return kSpanOpsTable[static_cast<std::size_t>(SimdLevel::Sse2)];
    }
#endif
    return kSpanOpsTable[static_cast<std::size_t>(level)];
}

bool setSimdLevel(SimdLevel level) noexcept {
    if (!simdLevelSupported(level)) return false;
    simdOverrideSlot().store(static_cast<int>(level), std::memory_order_relaxed);
    return true;
}

void resetSimdLevel() noexcept {
    simdOverrideSlot().store(-1, std::memory_order_relaxed);
}

} // namespace simd

struct SoftwareBackend::SharedBandState {
    struct CloseGuard {
        std::shared_ptr<SharedBandState> state;
        ~CloseGuard() { state->closeAndWait(); }
    };

    SharedBandState(SoftwareBackend* b, const DrawList* l, const SkylineAtlas* m,
                    const SkylineAtlas* s, std::uint32_t clear, bool dirty,
                    unsigned count, const std::array<RowBand, kMaxParallelBands>& rowBands)
        : backend(b),
          list(l),
          masks(m),
          sprites(s),
          clearPacked(clear),
          onlyDirty(dirty),
          bandCount(count),
          bands(rowBands) {}

    static void submitWorkers(ThreadPool& pool, const std::shared_ptr<SharedBandState>& state,
                              unsigned workerCount) {
        for (unsigned i = 0; i < workerCount; ++i) {
            try {
                (void)pool.submit([state] { state->runWorker(); });
            } catch (const std::length_error&) {
                return;
            }
        }
    }

    void recordFailure(std::exception_ptr err) noexcept {
        nextBand.store(bandCount, std::memory_order_relaxed);
        std::lock_guard lock(mutex);
        if (!workerError) workerError = std::move(err);
    }

    void claimAndRun() noexcept {
        for (;;) {
            const unsigned idx = nextBand.fetch_add(1, std::memory_order_relaxed);
            if (idx >= bandCount) return;
            try {
                const RowBand band = bands[idx];
                backend->renderTileRowBand(*list, *masks, *sprites, clearPacked,
                                           onlyDirty, band.y0, band.y1);
            } catch (...) {
                recordFailure(std::current_exception());
                return;
            }
        }
    }

    void runWorker() noexcept {
        {
            std::lock_guard lock(mutex);
            if (closed) return;
            ++activeWorkers;
        }
        claimAndRun();
        bool lastWorker = false;
        {
            std::lock_guard lock(mutex);
            --activeWorkers;
            lastWorker = (activeWorkers == 0);
        }
        if (lastWorker) cv.notify_one();
    }

    void closeAndWait() noexcept {
        std::unique_lock lock(mutex);
        closed = true;
        cv.wait(lock, [this] { return activeWorkers == 0; });
    }

    SoftwareBackend* backend;
    const DrawList* list;
    const SkylineAtlas* masks;
    const SkylineAtlas* sprites;
    std::uint32_t clearPacked;
    bool onlyDirty;
    unsigned bandCount;
    std::array<RowBand, kMaxParallelBands> bands;

    std::mutex mutex;
    std::condition_variable cv;
    std::atomic<unsigned> nextBand{0};
    unsigned activeWorkers{0};
    bool closed{false};
    std::exception_ptr workerError;
};

bool SoftwareBackend::resize(unsigned width, unsigned height, FramebufferFormat format) {
    if (width == width_ && height == height_ && format == format_ && !pixels_.empty()) {
        return true;
    }
    hasCachedFrame_ = false;
    tileHashes_.clear();
    damagedRects_.clear();
    if (!DamageTracker::validDimensions(width, height)) {
        width_ = height_ = tilesX_ = tilesY_ = 0;
        pixels_.clear();
        return false;
    }
    pixels_.resize(std::size_t(width) * height * 4);
    width_ = width;
    height_ = height;
    tilesX_ = static_cast<unsigned>(DamageTracker::tileCountFor(width));
    tilesY_ = static_cast<unsigned>(DamageTracker::tileCountFor(height));
    format_ = format;
    return true;
}

void SoftwareBackend::clearBox(PixelBox box, Rgba8 premultiplied) {
    if (box.empty()) return;
    const FrameTarget target{pixels_.data(), width_, height_, format_};
    fillBoxPacked(target, box, packFramebufferColor(premultiplied, format_));
}

void SoftwareBackend::draw(const DrawList& list, const DrawPrim& p,
                           const SkylineAtlas& atlas, PixelBox clip) {
    const auto [bounds, fastClip] = detail::rasterBounds(list, p, width_, height_);
    const auto box = bounds.intersected(clip);
    if (box.empty()) return;
    const FrameTarget target{pixels_.data(), width_, height_, format_};
    if (fastClip && p.kind == std::uint8_t(PrimKind::RoundedRect) &&
        (p.flags & kExtendedPrimFlags) == 0) {
        drawRoundedRectFast(target, p, box);
        return;
    }
    const Texture texture = makeTexture(p, atlas);
    if (fastClip) {
        if (const auto glyph = matchExact1to1Glyph(p, texture); glyph.valid) {
            drawGlyphExact1to1(target, p, glyph, texture, box);
            return;
        }
        drawGeneralFast(target, p, texture, box);
        return;
    }
    drawClipped(target, list, p, texture, box);
}

void SoftwareBackend::drawRange(const DrawList& list, std::size_t begin, std::size_t end,
                                const SkylineAtlas& masks, const SkylineAtlas& sprites) {
    if (pixels_.empty()) return;
    const auto prims = list.prims();
    const std::size_t clampedEnd = std::min(end, prims.size());
    if (begin >= clampedEnd) return;
    hasCachedFrame_ = false;
    const PixelBox full{0, int(width_), 0, int(height_)};
    for (std::size_t i = begin; i < clampedEnd; ++i) {
        const auto& prim = prims[i];
        const auto& atlas = prim.kind == std::uint8_t(PrimKind::GlyphMask) ? masks : sprites;
        draw(list, prim, atlas, full);
    }
}

PixelBox SoftwareBackend::tileBox(unsigned tx, unsigned ty) const {
    const unsigned x0 = tx * kTileSize;
    const unsigned y0 = ty * kTileSize;
    return {int(x0), int(std::min(x0 + kTileSize, width_)),
            int(y0), int(std::min(y0 + kTileSize, height_))};
}

void SoftwareBackend::clearDirtyTiles(Rgba8 premultiplied) {
    for (unsigned ty = 0; ty < tilesY_; ++ty) {
        const std::size_t rowOff = std::size_t(ty) * tilesX_;
        for (unsigned tx = 0; tx < tilesX_; ++tx) {
            if (dirtyTiles_[rowOff + tx] != 0) clearBox(tileBox(tx, ty), premultiplied);
        }
    }
}

std::size_t SoftwareBackend::incrementTileCounts(const PrimBin& bin, bool onlyDirty) {
    std::size_t added = 0;
    for (unsigned ty = bin.ty0; ty <= bin.ty1; ++ty) {
        const std::size_t rowOff = std::size_t(ty) * tilesX_;
        for (unsigned tx = bin.tx0; tx <= bin.tx1; ++tx) {
            if (onlyDirty && dirtyTiles_[rowOff + tx] == 0) continue;
            ++tileCounts_[rowOff + tx];
            ++added;
        }
    }
    return added;
}

void SoftwareBackend::computeOpaqueCover(const DrawPrim& p, bool fastClip, PixelBox box,
                                         PrimBin& out) const {
    if (!isOpaqueSolidInterior(p, fastClip)) return;
    const PixelBox inner = computeRectInterior(p, width_, height_, box);
    if (inner.empty()) return;
    const unsigned covTx0 = (unsigned(inner.left) + kTileSize - 1) / kTileSize;
    const unsigned covTx1 = coveredTileEnd(inner.right, width_, tilesX_, kTileSize);
    const unsigned covTy0 = (unsigned(inner.top) + kTileSize - 1) / kTileSize;
    const unsigned covTy1 = coveredTileEnd(inner.bottom, height_, tilesY_, kTileSize);
    if (covTx0 >= covTx1 || covTy0 >= covTy1) return;
    out.covTx0 = covTx0;
    out.covTx1 = covTx1;
    out.covTy0 = covTy0;
    out.covTy1 = covTy1;
    out.opaqueColor = packFramebufferColor(Rgba8::unpack(p.fill_rgba), format_);
    out.hasOpaqueCover = true;
}

std::size_t SoftwareBackend::countPrimInTiles(const DrawList& list, const DrawPrim& p,
                                              std::uint32_t primIndex, bool onlyDirty) {
    const auto [box, fastClip] = detail::rasterBounds(list, p, width_, height_);
    if (box.empty()) return 0;
    PrimBin bin{};
    bin.primIndex = primIndex;
    bin.tx0 = unsigned(box.left) / kTileSize;
    bin.tx1 = unsigned(box.right - 1) / kTileSize;
    bin.ty0 = unsigned(box.top) / kTileSize;
    bin.ty1 = unsigned(box.bottom - 1) / kTileSize;
    const std::size_t added = incrementTileCounts(bin, onlyDirty);
    if (added == 0) return 0;
    computeOpaqueCover(p, fastClip, box, bin);
    primBins_.push_back(bin);
    return added;
}

void SoftwareBackend::scatterPrimBin(const PrimBin& bin, bool onlyDirty) {
    for (unsigned ty = bin.ty0; ty <= bin.ty1; ++ty) {
        const std::size_t rowOff = std::size_t(ty) * tilesX_;
        const bool rowCovered = bin.hasOpaqueCover && inRange(ty, bin.covTy0, bin.covTy1);
        for (unsigned tx = bin.tx0; tx <= bin.tx1; ++tx) {
            const std::size_t idx = rowOff + tx;
            if (onlyDirty && dirtyTiles_[idx] == 0) continue;
            const std::uint32_t pos = tileCounts_[idx]++;
            tilePrims_[pos] = bin.primIndex;
            if (rowCovered && inRange(tx, bin.covTx0, bin.covTx1)) {
                tileOpaqueFloor_[idx] = pos;
                tileOpaqueColor_[idx] = bin.opaqueColor;
            }
        }
    }
}

bool SoftwareBackend::buildTileBins(const DrawList& list, bool onlyDirty) {
    const auto prims = list.prims();
    if (prims.size() > std::numeric_limits<std::uint32_t>::max()) return false;
    const std::size_t tileCount = std::size_t(tilesX_) * tilesY_;
    tileCounts_.assign(tileCount, 0);
    primBins_.clear();
    std::size_t totalEntries = 0;
    for (std::size_t i = 0; i < prims.size(); ++i) {
        totalEntries += countPrimInTiles(list, prims[i], std::uint32_t(i), onlyDirty);
        if (totalEntries > kMaxBinEntries) return false;
    }
    tileOffsets_.resize(tileCount + 1);
    std::uint32_t running = 0;
    for (std::size_t t = 0; t < tileCount; ++t) {
        tileOffsets_[t] = running;
        running += tileCounts_[t];
        tileCounts_[t] = tileOffsets_[t];
    }
    tileOffsets_[tileCount] = running;
    tilePrims_.resize(running);
    tileOpaqueFloor_.assign(tileCount, kNoOpaqueFloor);
    tileOpaqueColor_.resize(tileCount);
    for (const auto& bin : primBins_) scatterPrimBin(bin, onlyDirty);
    return true;
}

void SoftwareBackend::renderTile(const DrawList& list, const SkylineAtlas& masks,
                                 const SkylineAtlas& sprites, std::uint32_t clearPacked,
                                 unsigned tx, unsigned ty) {
    const std::size_t idx = std::size_t(ty) * tilesX_ + tx;
    const PixelBox tb = tileBox(tx, ty);
    const std::uint32_t end = tileOffsets_[idx + 1];
    std::uint32_t start = tileOffsets_[idx];
    const FrameTarget target{pixels_.data(), width_, height_, format_};
    if (tileOpaqueFloor_[idx] != kNoOpaqueFloor) {
        fillBoxPacked(target, tb, tileOpaqueColor_[idx]);
        start = tileOpaqueFloor_[idx] + 1;
    } else {
        fillBoxPacked(target, tb, clearPacked);
    }
    const auto prims = list.prims();
    for (std::uint32_t pos = start; pos < end; ++pos) {
        const auto& prim = prims[tilePrims_[pos]];
        const auto& atlas = prim.kind == std::uint8_t(PrimKind::GlyphMask) ? masks : sprites;
        draw(list, prim, atlas, tb);
    }
}

void SoftwareBackend::renderTileRowBand(const DrawList& list, const SkylineAtlas& masks,
                                        const SkylineAtlas& sprites, std::uint32_t clearPacked,
                                        bool onlyDirty, unsigned y0, unsigned y1) {
    for (unsigned ty = y0; ty < y1; ++ty) {
        const std::size_t rowOff = std::size_t(ty) * tilesX_;
        for (unsigned tx = 0; tx < tilesX_; ++tx) {
            if (onlyDirty && dirtyTiles_[rowOff + tx] == 0) continue;
            renderTile(list, masks, sprites, clearPacked, tx, ty);
        }
    }
}

unsigned SoftwareBackend::countRowDirty(unsigned ty, bool onlyDirty) const noexcept {
    if (!onlyDirty) return tilesX_;
    const std::size_t rowOff = std::size_t(ty) * tilesX_;
    unsigned count = 0;
    for (unsigned tx = 0; tx < tilesX_; ++tx) {
        count += dirtyTiles_[rowOff + tx] != 0 ? 1u : 0u;
    }
    return count;
}

unsigned SoftwareBackend::partitionTileBands(
    bool onlyDirty, unsigned dirtyCount,
    std::array<RowBand, kMaxParallelBands>& bands) const noexcept {
    unsigned bandCount = 0;
    unsigned remaining = dirtyCount;
    unsigned acc = 0;
    unsigned bandStart = 0;
    for (unsigned ty = 0; ty < tilesY_; ++ty) {
        const unsigned rowDirty = countRowDirty(ty, onlyDirty);
        if (rowDirty == 0) continue;
        if (acc == 0) bandStart = ty;
        acc += rowDirty;
        const unsigned remBands = kMaxParallelBands - bandCount;
        const unsigned target = (remaining + remBands - 1) / remBands;
        if (acc >= target && bandCount + 1 < kMaxParallelBands) {
            bands[bandCount++] = {bandStart, ty + 1};
            remaining -= acc;
            acc = 0;
        }
    }
    if (acc > 0) bands[bandCount++] = {bandStart, tilesY_};
    return bandCount;
}

void SoftwareBackend::executeTileBands(const DrawList& list, const SkylineAtlas& masks,
                                       const SkylineAtlas& sprites, std::uint32_t clearPacked,
                                       bool onlyDirty, unsigned dirtyCount) {
    if (!pool_ || dirtyCount < kParallelTileThreshold) {
        renderTileRowBand(list, masks, sprites, clearPacked, onlyDirty, 0, tilesY_);
        return;
    }
    std::array<RowBand, kMaxParallelBands> bands{};
    const unsigned bandCount = partitionTileBands(onlyDirty, dirtyCount, bands);
    if (bandCount <= 1) {
        renderTileRowBand(list, masks, sprites, clearPacked, onlyDirty, 0, tilesY_);
        return;
    }
    auto state = std::make_shared<SharedBandState>(
        this, &list, &masks, &sprites, clearPacked, onlyDirty, bandCount, bands);
    {
        SharedBandState::CloseGuard guard{state};
        SharedBandState::submitWorkers(*pool_, state, bandCount - 1);
        state->claimAndRun();
    }
    if (state->workerError) std::rethrow_exception(state->workerError);
}

void SoftwareBackend::renderFullFrameSerial(const DrawList& list, const SkylineAtlas& masks,
                                            const SkylineAtlas& sprites, Rgba8 clearPremul) {
    const PixelBox full{0, int(width_), 0, int(height_)};
    clearBox(full, clearPremul);
    for (const auto& prim : list.prims()) {
        const auto& atlas = prim.kind == std::uint8_t(PrimKind::GlyphMask) ? masks : sprites;
        draw(list, prim, atlas, full);
    }
}

void SoftwareBackend::renderDirtyTilesSerial(const DrawList& list, const SkylineAtlas& masks,
                                             const SkylineAtlas& sprites, Rgba8 clearPremul) {
    clearDirtyTiles(clearPremul);
    for (const auto& prim : list.prims()) {
        const auto box = detail::rasterBounds(list, prim, width_, height_).box;
        if (box.empty()) continue;
        const auto& atlas = prim.kind == std::uint8_t(PrimKind::GlyphMask) ? masks : sprites;
        const unsigned tx0 = unsigned(box.left) / kTileSize;
        const unsigned tx1 = unsigned(box.right - 1) / kTileSize;
        const unsigned ty0 = unsigned(box.top) / kTileSize;
        const unsigned ty1 = unsigned(box.bottom - 1) / kTileSize;
        for (unsigned ty = ty0; ty <= ty1; ++ty) {
            const std::size_t rowOff = std::size_t(ty) * tilesX_;
            for (unsigned tx = tx0; tx <= tx1; ++tx) {
                if (dirtyTiles_[rowOff + tx] != 0) draw(list, prim, atlas, tileBox(tx, ty));
            }
        }
    }
}

void SoftwareBackend::renderFullFrame(const DrawList& list, const SkylineAtlas& masks,
                                      const SkylineAtlas& sprites, Rgba8 clearColor) {
    const Rgba8 clearPremul = clearColor.premultiply();
    if (list.prims().empty()) {
        clearBox({0, int(width_), 0, int(height_)}, clearPremul);
    } else if (!pool_ && containsOnlyPlainOpaquePixelRects(list, width_, height_)) {
        renderFullFrameSerial(list, masks, sprites, clearPremul);
    } else if (buildTileBins(list, false)) {
        const unsigned tileCount = static_cast<unsigned>(std::size_t(tilesX_) * tilesY_);
        executeTileBands(list, masks, sprites, packFramebufferColor(clearPremul, format_),
                         false, tileCount);
    } else {
        renderFullFrameSerial(list, masks, sprites, clearPremul);
    }
    damagedRects_.assign(1, toOutwardRectF({0, 0, static_cast<std::int32_t>(width_),
                                            static_cast<std::int32_t>(height_)}));
}

void SoftwareBackend::renderDirtyTiles(const DrawList& list, const SkylineAtlas& masks,
                                       const SkylineAtlas& sprites, Rgba8 clearColor,
                                       unsigned dirtyCount) {
    const Rgba8 clearPremul = clearColor.premultiply();
    if (list.prims().empty()) {
        clearDirtyTiles(clearPremul);
        return;
    }
    if (buildTileBins(list, true)) {
        executeTileBands(list, masks, sprites, packFramebufferColor(clearPremul, format_),
                         true, dirtyCount);
        return;
    }
    renderDirtyTilesSerial(list, masks, sprites, clearPremul);
}

void SoftwareBackend::coalesceDamagedTiles() {
    std::array<RectI, DamageTracker::kMaxCoalescedRects> rects{};
    const std::size_t count = DamageTracker::coalesceDirtyTiles(
        dirtyTiles_, tilesX_, tilesY_, width_, height_, rects);
    damagedRects_.clear();
    damagedRects_.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        damagedRects_.push_back(toOutwardRectF(rects[i]));
    }
}

void SoftwareBackend::render(const DrawList& list, const SkylineAtlas& masks, const SkylineAtlas& sprites,
                             Rgba8 clearColor) {
    hasCachedFrame_ = false;
    tileHashes_.clear();
    if (pixels_.empty()) {
        damagedRects_.clear();
        return;
    }
    renderFullFrame(list, masks, sprites, clearColor);
}

void SoftwareBackend::renderIncremental(const DrawList& list, const SkylineAtlas& masks,
                                        const SkylineAtlas& sprites, Rgba8 clearColor) {
    if (pixels_.empty()) {
        damagedRects_.clear();
        return;
    }
    DamageTracker::computeTileHashes(list, masks, sprites, clearColor, width_, height_,
                                     static_cast<std::uint64_t>(format_), clipHashes_, nextTileHashes_);
    const std::size_t tileCount = nextTileHashes_.size();
    const bool fullFallback = !hasCachedFrame_ || tileHashes_.size() != tileCount ||
                              cachedClearColor_ != clearColor;
    if (fullFallback) {
        hasCachedFrame_ = false;
        renderFullFrame(list, masks, sprites, clearColor);
    } else {
        const auto dirtyCount = DamageTracker::diffTileHashes(tileHashes_, nextTileHashes_, dirtyTiles_);
        if (dirtyCount == 0) {
            damagedRects_.clear();
            return;
        }
        hasCachedFrame_ = false;
        if (DamageTracker::isFullRedrawRatio(dirtyCount, tileCount)) {
            renderFullFrame(list, masks, sprites, clearColor);
        } else {
            renderDirtyTiles(list, masks, sprites, clearColor, dirtyCount);
            coalesceDamagedTiles();
        }
    }
    tileHashes_.swap(nextTileHashes_);
    cachedClearColor_ = clearColor;
    hasCachedFrame_ = true;
}

std::uint64_t SoftwareBackend::frameDigest() const {
    std::uint64_t hash = 14695981039346656037ull;
    for (auto byte : pixels_) {
        hash ^= byte;
        hash *= 1099511628211ull;
    }
    return hash;
}

} // namespace nuski::gfx
