// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "nuski/core/thread_pool.h"
#include "nuski/gfx/damage_plan.h"
#include "nuski/gfx/painter.h"
#include "nuski/gfx/software_backend.h"
#include "nuski/window/software_presenter.h"
#include "nuski/window/window.h"
#include "../src/gfx/simd_dispatch.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <thread>
#include <utility>
#include <vector>

using namespace nuski::gfx;

namespace {

void require(bool ok, const char* msg) {
    if (ok) return;
    std::cerr << "FAIL: " << msg << '\n';
    std::abort();
}

struct SimdScopeGuard {
    ~SimdScopeGuard() { simd::resetSimdLevel(); }
};

struct XorShift64 {
    std::uint64_t state{0x9e3779b97f4a7c15ull};

    std::uint64_t next() noexcept {
        std::uint64_t x = state;
        x ^= x << 13;
        x ^= x >> 7;
        x ^= x << 17;
        state = x;
        return x;
    }

    unsigned range(unsigned limit) noexcept {
        return limit == 0 ? 0 : static_cast<unsigned>(next() % limit);
    }
};

struct TestAssets {
    SkylineAtlas masks{AtlasFormat::R8, 1};
    SkylineAtlas sprites{AtlasFormat::RGBA8, 1};
    AtlasRegion glyph{};
    AtlasRegion sprite{};

    TestAssets() {
        glyph = masks.allocate(16, 16).value();
        sprite = sprites.allocate(16, 16).value();
        writePattern(0);
    }

    void writePattern(unsigned seed) {
        std::vector<std::uint8_t> maskBytes(256);
        std::vector<std::uint8_t> spriteBytes(1024);
        for (unsigned y = 0; y < 16; ++y) {
            for (unsigned x = 0; x < 16; ++x) {
                const unsigned idx = y * 16 + x;
                const unsigned v = (x * 17 + y * 11 + seed * 29) % 256;
                maskBytes[idx] = (x + y + seed) % 4 == 0 ? 0 : static_cast<std::uint8_t>(v);
                spriteBytes[idx * 4 + 0] = static_cast<std::uint8_t>((x * 13 + seed * 7) % 210);
                spriteBytes[idx * 4 + 1] = static_cast<std::uint8_t>((y * 13 + seed * 5) % 210);
                spriteBytes[idx * 4 + 2] = static_cast<std::uint8_t>((200 - x * 5 + seed * 3) % 210);
                spriteBytes[idx * 4 + 3] = 210;
            }
        }
        require(masks.write(glyph, maskBytes), "write test glyph");
        require(sprites.write(sprite, spriteBytes), "write test sprite");
    }
};

void testSimdEnvParsing() {
    require(simd::parseSimdEnv("scalar") == simd::SimdLevel::Scalar, "parse scalar");
    require(simd::parseSimdEnv("sse2") == simd::SimdLevel::Sse2, "parse sse2");
    require(simd::parseSimdEnv("avx2") == simd::SimdLevel::Avx2, "parse avx2");
    require(simd::parseSimdEnv("SCALAR") == simd::SimdLevel::Scalar, "parse SCALAR");
    require(simd::parseSimdEnv("SSE2") == simd::SimdLevel::Sse2, "parse SSE2");
    require(simd::parseSimdEnv("AVX2") == simd::SimdLevel::Avx2, "parse AVX2");
    require(!simd::parseSimdEnv("").has_value(), "reject empty env");
    require(!simd::parseSimdEnv("avx512").has_value(), "reject unknown env");
    require(simd::simdLevelName(simd::SimdLevel::Scalar) == "scalar", "scalar name");
    require(simd::simdLevelName(simd::SimdLevel::Sse2) == "sse2", "sse2 name");
    require(simd::simdLevelName(simd::SimdLevel::Avx2) == "avx2", "avx2 name");
}

void testSimdLevelSwitching() {
    SimdScopeGuard guard;
    require(simd::simdLevelSupported(simd::SimdLevel::Scalar), "scalar always supported");
    require(simd::setSimdLevel(simd::SimdLevel::Scalar), "switch to scalar");
    require(simd::activeSimdLevel() == simd::SimdLevel::Scalar, "active is scalar");
    require(simd::activeSpanOps().level == simd::SimdLevel::Scalar, "ops level is scalar");

    if (simd::simdLevelSupported(simd::SimdLevel::Sse2)) {
        require(simd::setSimdLevel(simd::SimdLevel::Sse2), "switch to sse2");
        require(simd::activeSimdLevel() == simd::SimdLevel::Sse2, "active is sse2");
    }
    if (simd::simdLevelSupported(simd::SimdLevel::Avx2)) {
        require(simd::setSimdLevel(simd::SimdLevel::Avx2), "switch to avx2");
        require(simd::activeSimdLevel() == simd::SimdLevel::Avx2, "active is avx2");
    }
    simd::resetSimdLevel();
    require(simd::simdLevelSupported(simd::activeSimdLevel()), "reset restores supported level");
}

std::vector<std::uint8_t> makeDstPattern(std::size_t pixels, std::size_t seed) {
    std::vector<std::uint8_t> buf(pixels * 4);
    for (std::size_t i = 0; i < buf.size(); ++i) {
        buf[i] = static_cast<std::uint8_t>((i * 53 + seed * 19 + 7) & 255u);
    }
    return buf;
}

std::vector<std::uint8_t> makeMaskPattern(std::size_t count, std::size_t seed) {
    std::vector<std::uint8_t> mask(count);
    for (std::size_t i = 0; i < count; ++i) {
        if ((i + seed) % 11 == 0 || (i >= 8 && i < 16 && seed % 2 == 0)) {
            mask[i] = 0;
        } else {
            mask[i] = static_cast<std::uint8_t>((i * 37 + seed * 13 + 1) & 255u);
        }
    }
    return mask;
}

void verifyFillKernelAgainstScalar(simd::SimdLevel level) {
    const auto& ref = simd::spanOpsFor(simd::SimdLevel::Scalar);
    const auto& dut = simd::spanOpsFor(level);
    constexpr std::array<std::size_t, 12> lengths{0, 1, 2, 3, 4, 5, 7, 8, 9, 15, 16, 67};
    constexpr std::uint32_t packed = 0xff804020u;
    for (std::size_t len : lengths) {
        for (std::size_t off = 0; off < 4; ++off) {
            auto a = makeDstPattern(len + off + 4, len + off);
            auto b = a;
            ref.fillSpan(a.data() + off * 4, len, packed);
            dut.fillSpan(b.data() + off * 4, len, packed);
            require(a == b, "fillSpan bit-exact vs scalar");
        }
    }
}

void verifyBlendConstKernelAgainstScalar(simd::SimdLevel level) {
    const auto& ref = simd::spanOpsFor(simd::SimdLevel::Scalar);
    const auto& dut = simd::spanOpsFor(level);
    constexpr std::array<std::size_t, 10> lengths{0, 1, 3, 4, 7, 8, 9, 15, 16, 35};
    for (std::size_t len : lengths) {
        for (unsigned alpha : {0u, 1u, 64u, 127u, 128u, 191u, 254u, 255u}) {
            const Rgba8 src{static_cast<std::uint8_t>(alpha),
                            static_cast<std::uint8_t>(alpha / 2),
                            static_cast<std::uint8_t>(255u),
                            static_cast<std::uint8_t>(alpha)};
            auto a = makeDstPattern(len + 3, alpha + len);
            auto b = a;
            ref.blendSpanConst(a.data() + 4, len, src);
            dut.blendSpanConst(b.data() + 4, len, src);
            require(a == b, "blendSpanConst bit-exact vs scalar");
        }
    }
    for (unsigned alpha = 0; alpha <= 255; ++alpha) {
        const Rgba8 src{static_cast<std::uint8_t>(alpha),
                        static_cast<std::uint8_t>(alpha / 3),
                        static_cast<std::uint8_t>(alpha / 2),
                        static_cast<std::uint8_t>(alpha)};
        auto a = makeDstPattern(37, alpha);
        auto b = a;
        ref.blendSpanConst(a.data() + 4, 35, src);
        dut.blendSpanConst(b.data() + 4, 35, src);
        require(a == b, "blendSpanConst exhaustive alpha bit-exact vs scalar");
    }
}

void verifyBlendGlyphKernelAgainstScalar(simd::SimdLevel level) {
    const auto& ref = simd::spanOpsFor(simd::SimdLevel::Scalar);
    const auto& dut = simd::spanOpsFor(level);
    constexpr std::array<std::size_t, 10> lengths{0, 1, 3, 4, 7, 8, 9, 15, 16, 37};
    constexpr std::array<Rgba8, 5> tints{{
        {0, 0, 0, 0},
        {1, 1, 1, 1},
        {80, 120, 40, 128},
        {240, 200, 100, 255},
        {255, 128, 64, 1},
    }};
    for (std::size_t len : lengths) {
        const auto mask = makeMaskPattern(len, len);
        for (const Rgba8 tint : tints) {
            for (bool darken : {false, true}) {
                auto a = makeDstPattern(len + 3, len + tint.a);
                auto b = a;
                ref.blendGlyphSpan(a.data() + 4, mask.data(), len, tint, darken);
                dut.blendGlyphSpan(b.data() + 4, mask.data(), len, tint, darken);
                require(a == b, "blendGlyphSpan bit-exact vs scalar");
            }
        }
    }
}

void testDirectSpanKernelsBitExact() {
    if (simd::simdLevelSupported(simd::SimdLevel::Sse2)) {
        verifyFillKernelAgainstScalar(simd::SimdLevel::Sse2);
        verifyBlendConstKernelAgainstScalar(simd::SimdLevel::Sse2);
        verifyBlendGlyphKernelAgainstScalar(simd::SimdLevel::Sse2);
    }
    if (simd::simdLevelSupported(simd::SimdLevel::Avx2)) {
        verifyFillKernelAgainstScalar(simd::SimdLevel::Avx2);
        verifyBlendConstKernelAgainstScalar(simd::SimdLevel::Avx2);
        verifyBlendGlyphKernelAgainstScalar(simd::SimdLevel::Avx2);
    }
}

void populateParityShapes(Painter& p) {
    p.fillRoundedRect({0, 0, 320, 256}, {}, {22, 28, 40, 255});
    p.fillRoundedRect({8, 8, 160, 36}, CornerRadii::uniform(18.0f), {48, 120, 210, 255});
    p.drawRoundedRect({176, 8, 136, 36}, CornerRadii::uniform(18.0f),
                      {40, 60, 90, 220}, 2.0f, {245, 200, 60, 255});
    p.drawRoundedRect({12.25f, 52.75f, 180.5f, 92.25f}, {12.25f, 8.5f, 14.75f, 6.25f},
                      {70, 96, 130, 255}, 3.5f, {240, 190, 60, 255});
    p.strokeRoundedRect({200, 54, 108, 88}, CornerRadii::uniform(11.5f), 2.5f,
                        {255, 130, 90, 230});
    p.drawRoundedRect({16, 152, 92, 18}, CornerRadii::uniform(6.0f),
                      {200, 40, 80, 180}, 12.0f, {90, 220, 170, 210});
    p.fillVerticalGradient({116, 152, 96, 88}, {5.5f, 9.25f, 7.5f, 4.75f},
                           {30, 120, 210, 255}, {180, 60, 160, 255});
    p.fillVerticalGradient({220, 152, 88, 88}, CornerRadii::uniform(10.0f),
                           {250, 200, 40, 190}, {60, 220, 180, 90});
}

void populateParityOverlays(Painter& p, const TestAssets& assets) {
    p.drawShadow({60, 72, 104, 68}, CornerRadii::uniform(9.5f), {3, 4}, 4.5f, {0, 0, 0, 150});
    p.drawCapsule({18, 236}, {296, 20}, 4.25f, {255, 245, 180, 210});
    p.drawGlyph({24, 180, 16, 16}, assets.glyph, {245, 245, 250, 255}, StemDarkening);
    p.drawGlyph({48, 180, 16, 16}, assets.glyph, {255, 210, 120, 180}, 0);
    p.drawGlyph({72, 180, 24, 24}, assets.glyph, {140, 230, 255, 255}, Bilinear | StemDarkening);
    p.drawSprite({24, 208, 16, 16}, assets.sprite, {255, 255, 255, 255}, 0);
    p.drawSprite({48, 208, 28, 24}, assets.sprite, {240, 220, 255, 220}, Bilinear);
    p.pushClip({20, 20, 280, 216});
    p.fillRoundedRect({128, 100, 120, 64}, CornerRadii::uniform(8), {220, 60, 90, 128});
    p.popClip();
    p.pushClip({196, 148, 100, 90}, CornerRadii::uniform(18));
    p.fillRoundedRect({186, 138, 120, 110}, {}, {90, 210, 110, 200});
    p.popClip();
}

void verifyBackendLevelParity(const DrawList& fastList, const TestAssets& assets,
                              FramebufferFormat fmt, Rgba8 clear,
                              std::uint64_t refDigest,
                              const std::vector<std::uint8_t>& refPixels,
                              simd::SimdLevel level, nuski::ThreadPool* pool) {
    require(simd::setSimdLevel(level), "activate simd level for parity");
    SoftwareBackend sw;
    require(sw.resize(320, 256, fmt), "resize parity backend");
    sw.setThreadPool(pool);
    sw.render(fastList, assets.masks, assets.sprites, clear);
    require(sw.frameDigest() == refDigest, "backend frameDigest matches scalar reference");
    require(std::ranges::equal(sw.pixels(), refPixels), "backend pixels match scalar reference");
}

void verifyFormatParity(const TestAssets& assets, FramebufferFormat fmt) {
    SimdScopeGuard guard;
    const Rgba8 clear{11, 17, 29, 255};
    DrawList fastList, slowList;
    {
        Painter fp(fastList);
        populateParityShapes(fp);
        populateParityOverlays(fp, assets);
    }
    {
        Painter sp(slowList);
        sp.pushClip({-1000, -1000, 3000, 3000}, CornerRadii::uniform(1));
        populateParityShapes(sp);
        populateParityOverlays(sp, assets);
        sp.popClip();
    }

    require(simd::setSimdLevel(simd::SimdLevel::Scalar), "scalar baseline");
    SoftwareBackend refSw;
    require(refSw.resize(320, 256, fmt), "resize refSw");
    refSw.render(slowList, assets.masks, assets.sprites, clear);
    const std::uint64_t refDigest = refSw.frameDigest();
    const std::vector<std::uint8_t> refPixels(refSw.pixels().begin(), refSw.pixels().end());

    nuski::ThreadPool pool(4);
    for (simd::SimdLevel level : {simd::SimdLevel::Scalar, simd::SimdLevel::Sse2,
                                  simd::SimdLevel::Avx2}) {
        if (!simd::simdLevelSupported(level)) continue;
        verifyBackendLevelParity(fastList, assets, fmt, clear, refDigest, refPixels, level, nullptr);
        verifyBackendLevelParity(fastList, assets, fmt, clear, refDigest, refPixels, level, &pool);
    }
}

void testBackendSimdAndScanlineParity() {
    TestAssets assets;
    verifyFormatParity(assets, FramebufferFormat::RGBA8);
    verifyFormatParity(assets, FramebufferFormat::BGRA8);
}

void testAlignedBarClipping() {
    TestAssets assets;
    DrawList list;
    Painter painter(list);
    painter.pushClip({3, 1, 64, 67});
    painter.fillRoundedRect({-2, 2, 6, 72}, {}, {30, 70, 140, 255});
    painter.fillRoundedRect({63, -4, 2, 71}, {}, {30, 70, 140, 255});
    painter.fillRoundedRect({67, 1, 1, 64}, {}, {30, 70, 140, 255});
    painter.popClip();
    SoftwareBackend sw;
    require(sw.resize(72, 72, FramebufferFormat::RGBA8), "bar framebuffer");
    sw.renderIncremental(list, assets.masks, assets.sprites, {0, 0, 0, 255});
    for (int y = 0; y < 72; ++y) {
        for (int x = 0; x < 72; ++x) {
            const bool left = x == 3 && y >= 2 && y < 68;
            const bool right = (x == 63 || x == 64) && y >= 1 && y < 67;
            const auto px = sw.pixels().subspan(4 * (y * 72 + x), 4);
            require(px[2] == (left || right ? 140 : 0), "clipped opaque bar edge");
        }
    }
}

constexpr int kNarrowFillWidth = 132;
constexpr int kNarrowFillHeight = 70;
constexpr int kNarrowClipX0 = 1;
constexpr int kNarrowClipY0 = 2;
constexpr int kNarrowClipX1 = 131;
constexpr int kNarrowClipY1 = 67;

struct NarrowRectCase {
    int x0{}, y0{}, x1{}, y1{};
    Rgba8 color{};
    bool clipped{};
};

std::vector<NarrowRectCase> narrowRectCases() {
    return {
        {4, -3, 5, 67, {201, 34, 76, 255}, true},
        {63, 1, 65, 67, {12, 222, 98, 255}, true},
        {62, 62, 65, 69, {231, 105, 7, 255}, true},
        {126, 8, 134, 14, {44, 88, 233, 255}, true},
        {0, 4, 1, 12, {250, 250, 20, 255}, true},
        {20, 66, 23, 72, {120, 24, 220, 255}, true},
        {60, 62, 61, 68, {19, 190, 230, 255}, false},
        {63, 0, 65, 2, {230, 60, 120, 255}, false},
        {127, 1, 132, 7, {80, 220, 40, 255}, false},
        {-2, 10, 3, 18, {190, 140, 30, 255}, false},
        {31, 68, 34, 75, {35, 75, 185, 255}, false},
        {40, 69, 41, 75, {5, 160, 240, 255}, false},
        {43, 69, 45, 75, {170, 45, 210, 255}, false},
    };
}

void appendNarrowRect(Painter& painter, const NarrowRectCase& rect) {
    painter.fillRoundedRect({float(rect.x0), float(rect.y0), float(rect.x1 - rect.x0),
                             float(rect.y1 - rect.y0)}, {}, rect.color);
}

DrawList buildNarrowRectScene(const std::vector<NarrowRectCase>& cases) {
    DrawList list;
    Painter painter(list);
    painter.pushClip({float(kNarrowClipX0), float(kNarrowClipY0),
                      float(kNarrowClipX1 - kNarrowClipX0),
                      float(kNarrowClipY1 - kNarrowClipY0)});
    for (const auto& rect : cases) {
        if (rect.clipped) appendNarrowRect(painter, rect);
    }
    painter.popClip();
    for (const auto& rect : cases) {
        if (!rect.clipped) appendNarrowRect(painter, rect);
    }
    return list;
}

std::array<std::uint8_t, 4> narrowFramebufferBytes(Rgba8 color, FramebufferFormat fmt) {
    if (fmt == FramebufferFormat::BGRA8) return {color.b, color.g, color.r, color.a};
    return {color.r, color.g, color.b, color.a};
}

void fillExpectedNarrowRect(std::vector<std::uint8_t>& pixels, FramebufferFormat fmt,
                            const NarrowRectCase& rect) {
    int left = std::max(0, rect.x0);
    int right = std::min(kNarrowFillWidth, rect.x1);
    int top = std::max(0, rect.y0);
    int bottom = std::min(kNarrowFillHeight, rect.y1);
    if (rect.clipped) {
        left = std::max(left, kNarrowClipX0);
        right = std::min(right, kNarrowClipX1);
        top = std::max(top, kNarrowClipY0);
        bottom = std::min(bottom, kNarrowClipY1);
    }
    const auto bytes = narrowFramebufferBytes(rect.color, fmt);
    for (int y = top; y < bottom; ++y) {
        for (int x = left; x < right; ++x) {
            auto* px = pixels.data() + 4 * (y * kNarrowFillWidth + x);
            px[0] = bytes[0];
            px[1] = bytes[1];
            px[2] = bytes[2];
            px[3] = bytes[3];
        }
    }
}

std::vector<std::uint8_t> makeExpectedNarrowFrame(const std::vector<NarrowRectCase>& cases,
                                                  FramebufferFormat fmt, Rgba8 clear) {
    std::vector<std::uint8_t> pixels(std::size_t(kNarrowFillWidth) * kNarrowFillHeight * 4);
    const auto clearBytes = narrowFramebufferBytes(clear, fmt);
    for (std::size_t off = 0; off < pixels.size(); off += 4) {
        pixels[off] = clearBytes[0];
        pixels[off + 1] = clearBytes[1];
        pixels[off + 2] = clearBytes[2];
        pixels[off + 3] = clearBytes[3];
    }
    for (const auto& rect : cases) fillExpectedNarrowRect(pixels, fmt, rect);
    return pixels;
}

void requireFramebufferPixel(std::span<const std::uint8_t> pixels, int x, int y,
                             std::array<std::uint8_t, 4> bytes, const char* msg) {
    const auto px = pixels.subspan(std::size_t(4 * (y * kNarrowFillWidth + x)), 4);
    require(px[0] == bytes[0] && px[1] == bytes[1] && px[2] == bytes[2] && px[3] == bytes[3], msg);
}

void requireNarrowRectGuardPixels(std::span<const std::uint8_t> pixels,
                                  std::array<std::uint8_t, 4> clearBytes) {
    requireFramebufferPixel(pixels, 3, 20, clearBytes, "width-1 left guard pixel");
    requireFramebufferPixel(pixels, 5, 20, clearBytes, "width-1 right guard pixel");
    requireFramebufferPixel(pixels, 62, 1, clearBytes, "width-2 left guard pixel");
    requireFramebufferPixel(pixels, 65, 1, clearBytes, "width-2 right guard pixel");
    requireFramebufferPixel(pixels, 61, 63, clearBytes, "width-3 left guard pixel");
    requireFramebufferPixel(pixels, 65, 63, clearBytes, "width-3 right guard pixel");
    requireFramebufferPixel(pixels, 0, 4, clearBytes, "clip-excluded guard pixel");
    requireFramebufferPixel(pixels, 4, 67, clearBytes, "clip-bottom guard pixel");
    requireFramebufferPixel(pixels, 39, 69, clearBytes, "bottom width-1 left guard pixel");
    requireFramebufferPixel(pixels, 41, 69, clearBytes, "bottom width-1 right guard pixel");
    requireFramebufferPixel(pixels, 42, 69, clearBytes, "bottom width-2 left guard pixel");
    requireFramebufferPixel(pixels, 45, 69, clearBytes, "bottom width-2 right guard pixel");
}

void requireNarrowFrameExact(const SoftwareBackend& backend,
                             const std::vector<std::uint8_t>& expected,
                             std::array<std::uint8_t, 4> clearBytes, const char* msg) {
    require(backend.pixels().size() == expected.size(), msg);
    require(std::ranges::equal(backend.pixels(), expected), msg);
    requireNarrowRectGuardPixels(backend.pixels(), clearBytes);
}

void verifyNarrowRectFormat(FramebufferFormat fmt) {
    TestAssets assets;
    const Rgba8 clear{9, 18, 27, 255};
    const auto clearBytes = narrowFramebufferBytes(clear, fmt);
    const auto cases = narrowRectCases();
    const DrawList scene = buildNarrowRectScene(cases);
    const auto expected = makeExpectedNarrowFrame(cases, fmt, clear);

    SoftwareBackend serial;
    require(serial.resize(kNarrowFillWidth, kNarrowFillHeight, fmt), "resize narrow serial");
    serial.render(scene, assets.masks, assets.sprites, clear);
    requireNarrowFrameExact(serial, expected, clearBytes, "serial narrow fills byte-exact");

    nuski::ThreadPool pool(2);
    SoftwareBackend tiled;
    require(tiled.resize(kNarrowFillWidth, kNarrowFillHeight, fmt), "resize narrow tiled");
    tiled.setThreadPool(&pool);
    tiled.render(scene, assets.masks, assets.sprites, clear);
    requireNarrowFrameExact(tiled, expected, clearBytes, "tiled narrow fills byte-exact");

    SoftwareBackend incremental;
    require(incremental.resize(kNarrowFillWidth, kNarrowFillHeight, fmt), "resize narrow incremental");
    incremental.renderIncremental(scene, assets.masks, assets.sprites, clear);
    requireNarrowFrameExact(incremental, expected, clearBytes, "initial incremental narrow fills byte-exact");

    auto changedCases = cases;
    changedCases.push_back({40, 30, 43, 34, {215, 90, 15, 255}, false});
    const DrawList changedScene = buildNarrowRectScene(changedCases);
    const auto changedExpected = makeExpectedNarrowFrame(changedCases, fmt, clear);
    incremental.renderIncremental(changedScene, assets.masks, assets.sprites, clear);
    const auto dirty = incremental.damagedRects();
    require(dirty.size() == 1 && dirty.front().width == 64 && dirty.front().height == 64,
            "small update damages just the affected tile");
    requireNarrowFrameExact(incremental, changedExpected, clearBytes,
                            "dirty-tile narrow fills byte-exact");
}

void testPlainOpaqueNarrowRectFillsByteExact() {
    verifyNarrowRectFormat(FramebufferFormat::RGBA8);
    verifyNarrowRectFormat(FramebufferFormat::BGRA8);
}

bool rectCoversTile(RectI r, unsigned tx, unsigned ty, unsigned w, unsigned h) noexcept {
    const std::int32_t x0 = static_cast<std::int32_t>(tx * DamageTracker::kTileSize);
    const std::int32_t y0 = static_cast<std::int32_t>(ty * DamageTracker::kTileSize);
    const std::int32_t x1 = std::min<std::int32_t>(x0 + 64, static_cast<std::int32_t>(w));
    const std::int32_t y1 = std::min<std::int32_t>(y0 + 64, static_cast<std::int32_t>(h));
    return r.x <= x0 && r.y <= y0 && r.right() >= x1 && r.bottom() >= y1;
}

bool anyRectCoversTile(std::span<const RectI> rects, unsigned tx, unsigned ty,
                       unsigned w, unsigned h) noexcept {
    for (const RectI& r : rects) {
        if (rectCoversTile(r, tx, ty, w, h)) return true;
    }
    return false;
}

void verifyPlanCoversDirtyTiles(const DamagePlan& plan) {
    require(plan.rects().size() <= DamagePlan::kMaxCoalescedRects, "at most 4 damage rects");
    for (unsigned ty = 0; ty < plan.tilesY; ++ty) {
        for (unsigned tx = 0; tx < plan.tilesX; ++tx) {
            if (plan.dirtyTiles[std::size_t(ty) * plan.tilesX + tx] == 0) continue;
            require(anyRectCoversTile(plan.rects(), tx, ty, plan.width, plan.height),
                    "coalesced RectI covers every dirty tile");
        }
    }
}

void testDamageTrackerOrderAndClip() {
    TestAssets assets;
    DamageTracker tracker;
    const Rgba8 clear{10, 15, 20, 255};

    DrawList listA;
    {
        Painter p(listA);
        p.fillRoundedRect({8, 8, 40, 40}, {}, {200, 40, 40, 255});
        p.fillRoundedRect({16, 16, 40, 40}, {}, {40, 200, 40, 200});
    }
    const auto p0 = tracker.update(listA, assets.masks, assets.sprites, clear, 320, 256);
    require(p0.fullRedraw, "first frame is full redraw");
    require(p0.rects().size() == 1, "first frame has 1 rect");
    require(p0.rects()[0] == RectI{0, 0, 320, 256}, "first frame covers viewport");

    const auto p1 = tracker.update(listA, assets.masks, assets.sprites, clear, 320, 256);
    require(p1.unchanged(), "identical frame is unchanged");
    require(p1.rects().empty(), "unchanged frame has 0 rects");

    DrawList listSwapped;
    {
        Painter p(listSwapped);
        p.fillRoundedRect({16, 16, 40, 40}, {}, {40, 200, 40, 200});
        p.fillRoundedRect({8, 8, 40, 40}, {}, {200, 40, 40, 255});
    }
    const auto p2 = tracker.update(listSwapped, assets.masks, assets.sprites, clear, 320, 256);
    require(!p2.fullRedraw, "order swap is localized");
    require(p2.dirtyTileCount == 1, "order swap dirties 1 tile");
    require(p2.rects()[0] == RectI{0, 0, 64, 64}, "order swap localized to tile 0,0");

    DrawList clipA, clipB;
    {
        Painter p(clipA);
        p.pushClip({4, 4, 56, 56}, CornerRadii::uniform(4));
        p.pushClip({8, 8, 48, 48});
        p.fillRoundedRect({0, 0, 64, 64}, {}, {200, 60, 90, 255});
        p.popClip();
        p.popClip();
    }
    {
        Painter p(clipB);
        p.pushClip({4, 4, 56, 56}, CornerRadii::uniform(16));
        p.pushClip({8, 8, 48, 48});
        p.fillRoundedRect({0, 0, 64, 64}, {}, {200, 60, 90, 255});
        p.popClip();
        p.popClip();
    }
    (void)tracker.update(clipA, assets.masks, assets.sprites, clear, 320, 256);
    const auto pClip = tracker.update(clipB, assets.masks, assets.sprites, clear, 320, 256);
    require(!pClip.fullRedraw, "ancestor clip change is localized");
    require(pClip.dirtyTileCount == 1, "ancestor clip change dirties 1 tile");
}

void testDamageTrackerFullRedrawTriggers() {
    TestAssets assets;
    DamageTracker tracker;
    const Rgba8 clearA{10, 15, 20, 255};
    const Rgba8 clearB{30, 25, 15, 255};

    DrawList list;
    {
        Painter p(list);
        p.drawGlyph({136, 12, 16, 16}, assets.glyph, {255, 255, 255, 255});
        p.drawSprite({200, 12, 16, 16}, assets.sprite);
    }
    (void)tracker.update(list, assets.masks, assets.sprites, clearA, 320, 256, 1);

    const auto pClear = tracker.update(list, assets.masks, assets.sprites, clearB, 320, 256, 1);
    require(pClear.fullRedraw, "clearColor change triggers fullRedraw");

    const auto pResize = tracker.update(list, assets.masks, assets.sprites, clearB, 384, 256, 1);
    require(pResize.fullRedraw, "resize triggers fullRedraw");

    const auto pEpoch = tracker.update(list, assets.masks, assets.sprites, clearB, 384, 256, 2);
    require(pEpoch.fullRedraw, "surfaceEpoch change triggers fullRedraw");

    assets.writePattern(5);
    const auto pWrite = tracker.update(list, assets.masks, assets.sprites, clearB, 384, 256, 2);
    require(!pWrite.fullRedraw, "atlas in-place write stays incremental");
    require(pWrite.dirtyTileCount == 2, "glyph and sprite tiles marked dirty");
    verifyPlanCoversDirtyTiles(pWrite);

    const auto evictedMask = assets.masks.allocate(2046, 2046);
    require(evictedMask.has_value(), "evict glyph atlas page");
    const auto pMaskEpoch = tracker.update(list, assets.masks, assets.sprites, clearB, 384, 256, 2);
    require(pMaskEpoch.fullRedraw, "glyph atlas epoch reset triggers fullRedraw");

    const auto evictedSprite = assets.sprites.allocate(2046, 2046);
    require(evictedSprite.has_value(), "evict sprite atlas page");
    const auto pSpriteEpoch = tracker.update(list, assets.masks, assets.sprites, clearB, 384, 256, 2);
    require(pSpriteEpoch.fullRedraw, "sprite atlas epoch reset triggers fullRedraw");
}

void testDamageTrackerCoalescingAndCommit() {
    TestAssets assets;
    DamageTracker tracker;
    const Rgba8 clear{8, 12, 16, 255};
    DrawList empty;
    (void)tracker.update(empty, assets.masks, assets.sprites, clear, 512, 512);

    DrawList sixDisjoint;
    {
        Painter p(sixDisjoint);
        constexpr std::array<std::pair<float, float>, 6> coords{{
            {8.f, 8.f}, {136.f, 8.f}, {264.f, 8.f}, {8.f, 200.f}, {200.f, 264.f}, {392.f, 392.f},
        }};
        for (const auto& [x, y] : coords) {
            p.fillRoundedRect({x, y, 24, 24}, {}, {200, 100, 50, 255});
        }
    }
    const auto preview = tracker.plan(sixDisjoint, assets.masks, assets.sprites, clear, 512, 512);
    require(!preview.fullRedraw, "6 of 64 tiles is incremental");
    require(preview.dirtyTileCount == 6, "exactly 6 dirty tiles");
    require(preview.rects().size() == 4, "6 disjoint tiles coalesce to 4 rects");
    verifyPlanCoversDirtyTiles(preview);

    // Without commit(), planning empty again must still see unchanged history.
    const auto stillUnchanged = tracker.plan(empty, assets.masks, assets.sprites, clear, 512, 512);
    require(stillUnchanged.unchanged(), "uncommitted plan does not mutate history");

    const auto committed = tracker.update(sixDisjoint, assets.masks, assets.sprites, clear, 512, 512);
    require(committed.dirtyTileCount == 6, "committed plan records 6 dirty tiles");
    tracker.invalidate();
    const auto afterInvalidate = tracker.update(sixDisjoint, assets.masks, assets.sprites, clear, 512, 512);
    require(afterInvalidate.fullRedraw, "invalidate forces next frame fullRedraw");
}

DrawList buildReplayFrame(XorShift64& rng, const TestAssets& assets, unsigned frame,
                          unsigned w, unsigned h) {
    DrawList list;
    Painter p(list);
    p.fillRoundedRect({0, 0, float(w), float(h)}, {}, {18, 24, 34, 255});
    p.fillRoundedRect({12, 12, 96, 32}, CornerRadii::uniform(16), {40, 110, 190, 255});
    p.drawGlyph({140, 16, 16, 16}, assets.glyph, {240, 240, 245, 255}, StemDarkening);
    p.drawSprite({204, 16, 16, 16}, assets.sprite);

    const unsigned widgetCount = (frame % 23 == 0) ? 18u : (1u + rng.range(4));
    for (unsigned i = 0; i < widgetCount; ++i) {
        const float x = float(rng.range(w > 48 ? w - 48 : 1));
        const float y = float(rng.range(h > 48 ? h - 48 : 1));
        const float bw = float(20 + rng.range(48));
        const float bh = float(16 + rng.range(36));
        const Rgba8 fill{static_cast<std::uint8_t>(40 + rng.range(200)),
                         static_cast<std::uint8_t>(40 + rng.range(200)),
                         static_cast<std::uint8_t>(40 + rng.range(200)),
                         static_cast<std::uint8_t>(120 + rng.range(136))};
        if (i % 3 == 0) {
            p.drawRoundedRect({x, y, bw, bh}, CornerRadii::uniform(6.5f), fill, 2.0f,
                              {250, 220, 80, 255});
        } else if (i % 3 == 1) {
            p.fillVerticalGradient({x, y, bw, bh}, CornerRadii::uniform(4.0f), fill,
                                   {30, 80, 160, 200});
        } else {
            p.pushClip({x, y, bw, bh}, CornerRadii::uniform(8.0f));
            p.fillRoundedRect({x - 4, y - 4, bw + 8, bh + 8}, {}, fill);
            p.popClip();
        }
    }
    return list;
}

void maybeResizeReplay(unsigned frame, unsigned& w, unsigned& h,
                       SoftwareBackend& incSw, SoftwareBackend& fullSw) {
    if (frame != 35 && frame != 70) return;
    w = (frame == 35) ? 320u : 384u;
    h = (frame == 35) ? 192u : 256u;
    require(incSw.resize(w, h, FramebufferFormat::BGRA8), "replay resize incSw");
    require(fullSw.resize(w, h, FramebufferFormat::BGRA8), "replay resize fullSw");
}

void testDamageTracker100FrameReplay() {
    SimdScopeGuard guard;
    TestAssets assets;
    DamageTracker tracker;
    nuski::ThreadPool pool(4);
    SoftwareBackend incSw, fullSw;
    incSw.setThreadPool(&pool);
    XorShift64 rng{};

    unsigned w = 384;
    unsigned h = 256;
    Rgba8 clear{12, 18, 28, 255};
    require(incSw.resize(w, h, FramebufferFormat::BGRA8), "resize replay incSw");
    require(fullSw.resize(w, h, FramebufferFormat::BGRA8), "resize replay fullSw");

    DrawList lastList;
    for (unsigned frame = 0; frame < 100; ++frame) {
        maybeResizeReplay(frame, w, h, incSw, fullSw);
        if (frame % 29 == 0) {
            clear = {static_cast<std::uint8_t>(10 + (frame % 40)), 20, 30, 255};
        }
        if (frame % 17 == 5) assets.writePattern(frame);
        if (frame == 0 || frame % 7 != 0) {
            lastList = buildReplayFrame(rng, assets, frame, w, h);
        }
        const auto plan = tracker.update(lastList, assets.masks, assets.sprites, clear, w, h, 1);
        verifyPlanCoversDirtyTiles(plan);
        incSw.renderIncremental(lastList, assets.masks, assets.sprites, clear);
        fullSw.render(lastList, assets.masks, assets.sprites, clear);
        require(incSw.frameDigest() == fullSw.frameDigest(), "100-frame replay digest byte-exact");
        require(std::ranges::equal(incSw.pixels(), fullSw.pixels()),
                "100-frame replay pixels byte-exact");
    }
}

void testSoftwarePresenterLazyDigestAndWorkers() {
    using namespace nuski::window;
    TestAssets assets;
    const Rgba8 clear{14, 20, 30, 255};

    auto window = Window::createHeadless(WindowConfig{.width = 320, .height = 256});
    SoftwarePresenter presenter(window->surfaceHandle());
    require(!presenter.isGpu(), "software presenter is CPU");
    require(presenter.backendName() == "software", "software backend name");

    DrawList frame1;
    {
        Painter p(frame1);
        populateParityShapes(p);
        populateParityOverlays(p, assets);
    }

    const auto r1 = presenter.present(frame1, assets.masks, assets.sprites, clear);
    require(r1.ok, "presenter frame 1 ok");
    require(!r1.usedGpu, "presenter frame 1 used CPU");
    require(r1.frameDigest != 0, "presenter frame 1 lightweight digest non-zero");
    require(!presenter.hasCachedFrameDigest(), "frameDigest is lazy and not computed in present()");
    if (std::thread::hardware_concurrency() > 1u) {
        require(presenter.hasThreadPool(), "large viewport connects worker-band pool automatically");
    }

    SoftwareBackend reference;
    require(reference.resize(320, 256, FramebufferFormat::RGBA8), "resize presenter reference");
    reference.render(frame1, assets.masks, assets.sprites, clear);
    const std::uint64_t expected1 = reference.frameDigest();

    const std::uint64_t lazy1 = presenter.frameDigest();
    require(presenter.hasCachedFrameDigest(), "frameDigest caches computed digest");
    require(lazy1 == expected1, "lazy frameDigest matches SoftwareBackend bit-for-bit");

    const auto r2 = presenter.present(frame1, assets.masks, assets.sprites, clear);
    require(r2.ok, "presenter unchanged frame ok");
    require(r2.frameDigest == r1.frameDigest, "unchanged frame keeps stable token");
    require(presenter.hasCachedFrameDigest(), "unchanged frame preserves cached pixel digest");
    require(presenter.frameDigest() == expected1, "unchanged frame returns cached digest");

    DrawList frame2 = frame1;
    Painter(frame2).fillRoundedRect({200, 180, 48, 48}, CornerRadii::uniform(6), {255, 80, 40, 255});
    const auto r3 = presenter.present(frame2, assets.masks, assets.sprites, clear);
    require(r3.ok, "presenter mutated frame ok");
    require(r3.frameDigest != r1.frameDigest, "mutated frame changes token");
    require(!presenter.hasCachedFrameDigest(), "mutated frame invalidates cached pixel digest");

    reference.render(frame2, assets.masks, assets.sprites, clear);
    require(presenter.frameDigest() == reference.frameDigest(),
            "recomputed lazy frameDigest matches mutated reference");

    nuski::ThreadPool externalPool(2);
    presenter.setThreadPool(&externalPool);
    require(presenter.hasThreadPool(), "external thread pool attached");
    presenter.setEagerFrameDigest(true);
    const auto r4 = presenter.present(frame1, assets.masks, assets.sprites, clear);
    require(r4.ok, "eager digest present ok");
    require(r4.frameDigest == expected1, "eager mode populates exact pixel digest in PresentResult");
    require(presenter.hasCachedFrameDigest(), "eager mode caches digest");

    require(presenter.resize(128, 128, 1.0f), "presenter resize");
    require(!presenter.hasCachedFrameDigest(), "resize invalidates cached digest");
    presenter.setThreadPool(nullptr);
    require(!presenter.hasThreadPool(), "nullptr disables thread pool");
}

void requireEmptyPlan(const DamagePlan& plan, const char* msg) {
    require(plan.width == 0 && plan.height == 0, msg);
    require(plan.tilesX == 0 && plan.tilesY == 0, msg);
    require(plan.dirtyTileCount == 0 && !plan.fullRedraw, msg);
    require(plan.dirtyTiles.empty() && plan.rects().empty(), msg);
}

void testDamageTrackerOverflowAndInvalidDimensions() {
    TestAssets assets;
    DamageTracker tracker;
    const Rgba8 clear{12, 18, 24, 255};
    DrawList list;
    Painter(list).fillRoundedRect({8, 8, 32, 32}, {}, {200, 80, 40, 255});

    const auto validFirst = tracker.update(list, assets.masks, assets.sprites, clear, 256, 256);
    require(validFirst.fullRedraw && validFirst.width == 256, "valid initial frame succeeds");

    constexpr std::array<std::pair<unsigned, unsigned>, 7> badDims{{
        {0u, 128u},
        {128u, 0u},
        {4294967233u, 1u},
        {1u, 4294967233u},
        {4294967233u, 4294967233u},
        {2147483648u, 1u},
        {65536u, 65536u},
    }};
    for (const auto& [w, h] : badDims) {
        const auto plan = tracker.update(list, assets.masks, assets.sprites, clear, w, h);
        requireEmptyPlan(plan, "overflow/invalid dimensions return empty DamagePlan");
    }

    std::vector<std::uint64_t> clipHashes;
    std::vector<std::uint64_t> tileHashes{1, 2, 3};
    DamageTracker::computeTileHashes(list, assets.masks, assets.sprites, clear,
                                     4294967233u, 1u, 0, clipHashes, tileHashes);
    require(tileHashes.empty(), "computeTileHashes rejects overflowing width");

    std::array<RectI, DamageTracker::kMaxCoalescedRects> outRects{};
    const std::array<std::uint8_t, 4> dummyDirty{1, 1, 1, 1};
    require(DamageTracker::coalesceDirtyTiles(dummyDirty, 1, 1, 4294967233u, 1u, outRects) == 0,
            "coalesceDirtyTiles rejects overflowing dimensions");

    const auto afterInvalid = tracker.update(list, assets.masks, assets.sprites, clear, 256, 256);
    require(afterInvalid.unchanged(), "invalid dimensions preserve prior committed history");
}

DrawPrim makeRawRect(float x0, float y0, float x1, float y1, std::uint8_t flags = 0) {
    DrawPrim p{};
    p.kind = std::uint8_t(PrimKind::RoundedRect);
    p.flags = flags;
    p.x0 = x0;
    p.y0 = y0;
    p.x1 = x1;
    p.y1 = y1;
    p.fill_rgba = Rgba8{220, 60, 40, 255}.pack();
    p.aux_rgba = Rgba8{40, 80, 220, 255}.pack();
    return p;
}

void appendNonFinitePrimitives(DrawList& list) {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    list.append(makeRawRect(nan, 0.0f, 64.0f, 64.0f));
    list.append(makeRawRect(0.0f, nan, 64.0f, 64.0f));
    list.append(makeRawRect(0.0f, 0.0f, nan, 64.0f));
    list.append(makeRawRect(0.0f, 0.0f, 64.0f, nan));
    list.append(makeRawRect(-inf, 0.0f, inf, 64.0f, VerticalGradient));
    list.append(makeRawRect(0.0f, -inf, 64.0f, inf, VerticalGradient));
    list.append(makeRawRect(inf, inf, -inf, -inf));
    DrawPrim nanRadius = makeRawRect(16.0f, 16.0f, 48.0f, 48.0f);
    nanRadius.p0 = nan;
    list.append(nanRadius);
}

void testNonFinitePrimitiveCoordinates() {
    TestAssets assets;
    const Rgba8 clear{10, 20, 30, 255};

    DrawList list;
    Painter(list).fillRoundedRect({8, 8, 40, 40}, CornerRadii::uniform(4.0f), {40, 180, 120, 255});
    appendNonFinitePrimitives(list);
    list.pushClip({4, 4, 120, 120}, CornerRadii::uniform(6.0f));
    appendNonFinitePrimitives(list);
    list.popClip();

    DamageTracker tracker;
    const auto p0 = tracker.update(list, assets.masks, assets.sprites, clear, 128, 128);
    require(p0.fullRedraw && p0.dirtyTileCount == 4, "non-finite prims do not crash DamageTracker");
    const auto p1 = tracker.update(list, assets.masks, assets.sprites, clear, 128, 128);
    require(p1.unchanged(), "non-finite prim frame stabilizes cleanly");

    SoftwareBackend fullSw, incSw;
    require(fullSw.resize(128, 128, FramebufferFormat::RGBA8), "resize fullSw for NaN test");
    require(incSw.resize(128, 128, FramebufferFormat::RGBA8), "resize incSw for NaN test");
    fullSw.render(list, assets.masks, assets.sprites, clear);
    incSw.renderIncremental(list, assets.masks, assets.sprites, clear);
    require(fullSw.frameDigest() == incSw.frameDigest(),
            "non-finite prims render identically in full and incremental paths");
    require(std::ranges::equal(fullSw.pixels(), incSw.pixels()),
            "non-finite prim pixels match full and incremental paths");
}

void verifyConcurrentDigestWave(const nuski::window::SoftwarePresenter& presenter,
                                std::uint64_t expectedDigest) {
    constexpr std::size_t kThreads = 8;
    std::atomic<std::size_t> ready{0};
    std::atomic<bool> start{false};
    std::array<std::uint64_t, kThreads> results{};
    std::vector<std::thread> threads;
    threads.reserve(kThreads);
    for (std::size_t t = 0; t < kThreads; ++t) {
        threads.emplace_back([&, t] {
            ready.fetch_add(1, std::memory_order_acq_rel);
            while (!start.load(std::memory_order_acquire)) {
                std::this_thread::yield();
            }
            std::uint64_t last = 0;
            for (int iter = 0; iter < 16; ++iter) {
                const std::uint64_t d = presenter.frameDigest();
                if (iter > 0) require(d == last, "concurrent frameDigest stays stable");
                last = d;
            }
            results[t] = last;
        });
    }
    while (ready.load(std::memory_order_acquire) < kThreads) {
        std::this_thread::yield();
    }
    start.store(true, std::memory_order_release);
    for (auto& th : threads) th.join();
    for (const std::uint64_t d : results) {
        require(d == expectedDigest, "every concurrent thread observes exact frameDigest");
    }
    require(presenter.hasCachedFrameDigest(), "digest is cached after concurrent wave");
}

void testConcurrentSoftwarePresenterFrameDigest() {
    using namespace nuski::window;
    TestAssets assets;
    const Rgba8 clear{16, 22, 32, 255};
    auto window = Window::createHeadless(WindowConfig{.width = 256, .height = 192});
    SoftwarePresenter presenter(window->surfaceHandle());

    DrawList frame1;
    {
        Painter p(frame1);
        p.fillRoundedRect({12, 12, 120, 80}, CornerRadii::uniform(10.0f), {70, 140, 220, 255});
        p.drawGlyph({40, 40, 16, 16}, assets.glyph, {255, 255, 255, 255}, StemDarkening);
    }
    require(presenter.present(frame1, assets.masks, assets.sprites, clear).ok,
            "present frame 1 for concurrent digest test");
    require(!presenter.hasCachedFrameDigest(), "cache cold before concurrent wave 1");

    SoftwareBackend ref;
    require(ref.resize(256, 192, FramebufferFormat::RGBA8), "resize concurrent ref");
    ref.render(frame1, assets.masks, assets.sprites, clear);
    verifyConcurrentDigestWave(presenter, ref.frameDigest());

    DrawList frame2 = frame1;
    Painter(frame2).fillRoundedRect({140, 100, 64, 48}, {}, {240, 90, 50, 255});
    require(presenter.present(frame2, assets.masks, assets.sprites, clear).ok,
            "present frame 2 for concurrent digest test");
    require(!presenter.hasCachedFrameDigest(), "cache invalidated before concurrent wave 2");
    ref.render(frame2, assets.masks, assets.sprites, clear);
    verifyConcurrentDigestWave(presenter, ref.frameDigest());
}

} // namespace

int main() {
    testSimdEnvParsing();
    testSimdLevelSwitching();
    testDirectSpanKernelsBitExact();
    testBackendSimdAndScanlineParity();
    testAlignedBarClipping();
    testPlainOpaqueNarrowRectFillsByteExact();
    testDamageTrackerOrderAndClip();
    testDamageTrackerFullRedrawTriggers();
    testDamageTrackerCoalescingAndCommit();
    testDamageTracker100FrameReplay();
    testSoftwarePresenterLazyDigestAndWorkers();
    testDamageTrackerOverflowAndInvalidDimensions();
    testNonFinitePrimitiveCoordinates();
    testConcurrentSoftwarePresenterFrameDigest();
    return 0;
}
