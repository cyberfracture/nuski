// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "nuski/holo/backdrop_cache.h"
#include "nuski/holo/fb.h"
#include "nuski/holo/postfx.h"
#include "../src/holo/holo_simd.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <string_view>
#include <vector>

using namespace nuski::holo;

namespace {

void require(bool ok, const char* msg) {
    if (ok) return;
    std::cerr << "FAIL: " << msg << '\n';
    std::abort();
}

struct SimdGuard {
    ~SimdGuard() { simd::resetSimdLevel(); }
};

Rgb8 pixelAt(const HoloFb& fb, unsigned x, unsigned y) {
    const auto px = fb.pixels();
    const std::size_t i = (static_cast<std::size_t>(y) * fb.width() + x) * 4u;
    return {px[i], px[i + 1u], px[i + 2u]};
}

float luma(Rgb8 c) {
    return 0.2126f * float(c.r) + 0.7152f * float(c.g) + 0.0722f * float(c.b);
}

std::vector<std::uint8_t> makePattern(std::size_t pixels, std::size_t seed) {
    std::vector<std::uint8_t> buf(pixels * 4u);
    for (std::size_t i = 0; i < buf.size(); ++i) {
        buf[i] = static_cast<std::uint8_t>((i * 173u + seed * 37u + 29u) & 255u);
    }
    return buf;
}

void assertMaxChannelDiff(const std::vector<std::uint8_t>& a,
                          const std::vector<std::uint8_t>& b,
                          int maxDiff, const char* msg) {
    require(a.size() == b.size(), msg);
    for (std::size_t i = 0; i < a.size(); ++i) {
        const int diff = std::abs(int(a[i]) - int(b[i]));
        require(diff <= maxDiff, msg);
    }
}

void testPalettesAndUtilities() {
    for (std::uint8_t i = 0; i < 6; ++i) {
        const auto preset = static_cast<PalettePreset>(i);
        const HoloPalette pal = holoPalette(preset);
        const std::string_view name = palettePresetName(preset);
        require(!name.empty(), "palette preset name non-empty");
        require(pal.light == (preset == PalettePreset::LabPaper), "light flag matches LabPaper");
        const float contrast = std::abs(luma(pal.text) - luma(pal.bg));
        require(contrast > 140.0f, "palette text contrast");
        const float priContrast = std::abs(luma(pal.primary) - luma(pal.bg));
        require(priContrast > 90.0f, "palette primary contrast");
    }
    require(holoPalette(static_cast<PalettePreset>(99)).bg == holoPalette(PalettePreset::MintCRT).bg,
            "invalid palette falls back to MintCRT");

    const Rgb8 mid = lerpRgb({10, 20, 30}, {110, 220, 230}, 0.5f);
    require(mid == Rgb8{60, 120, 130}, "lerpRgb midpoint");
    require(lerpRgb({10, 20, 30}, {110, 220, 230}, -5.0f) == Rgb8{10, 20, 30}, "lerpRgb clamp lo");
    require(lerpRgb({10, 20, 30}, {110, 220, 230}, 9.0f) == Rgb8{110, 220, 230}, "lerpRgb clamp hi");
    require(scaleRgb({100, 150, 200}, 2.0f) == Rgb8{200, 255, 255}, "scaleRgb clamp");
    require(scaleRgb({100, 150, 200}, -1.0f) == Rgb8{0, 0, 0}, "scaleRgb negative");

    for (unsigned y = 0; y < 4; ++y) {
        for (unsigned x = 0; x < 4; ++x) {
            const float b = bayer4(x, y);
            require(b > 0.0f && b < 1.0f, "bayer4 normalized range");
            require(b == bayer4(x + 4u, y + 8u), "bayer4 periodic");
        }
    }
    const std::array<std::uint64_t, 3> p1{1ull, 2ull, 3ull};
    const std::array<std::uint64_t, 3> p2{1ull, 2ull, 4ull};
    require(fnv1a64(p1) != 0ull && fnv1a64(p1) != fnv1a64(p2), "fnv1a64 distinct");
}

void testScientificColorRamps() {
    for (std::uint8_t i = 0; i < 8; ++i) {
        const auto ramp = static_cast<ColorRamp>(i);
        const Rgb8 c0 = sampleRamp(ramp, 0.0f);
        const Rgb8 c5 = sampleRamp(ramp, 0.5f);
        const Rgb8 c1 = sampleRamp(ramp, 1.0f);
        require(c0 != c1, "ramp endpoints differ");
        require(c0 != c5 || c5 != c1, "ramp midpoint distinct");
        require(sampleRamp(ramp, -1.0f) == c0, "ramp clamp low");
        require(sampleRamp(ramp, 2.0f) == c1, "ramp clamp high");
        require(sampleRamp(ramp, std::numeric_limits<float>::quiet_NaN()) == c0, "ramp NaN safe");
    }
}

void testSimdFillAndBlendParity() {
    SimdGuard guard;
    const auto& sc = simd::opsFor(simd::SimdLevel::Scalar);
    const auto& av = simd::opsFor(simd::SimdLevel::Avx2);
    const Rgb8 tint{37, 254, 119};

    for (std::size_t len : {0u, 1u, 3u, 4u, 7u, 8u, 9u, 15u, 16u, 31u, 69u}) {
        std::vector<std::uint8_t> a(len * 4u, 0xCCu);
        std::vector<std::uint8_t> b(len * 4u, 0xCCu);
        sc.fillRgba(a.data(), len, tint, 211u);
        av.fillRgba(b.data(), len, tint, 211u);
        require(a == b, "fillRgba scalar/AVX2 parity");

        for (std::uint32_t alpha : {0u, 1u, 64u, 128u, 225u, 255u, 256u, 300u}) {
            auto overA = makePattern(len, alpha + len);
            auto overB = overA;
            sc.blendSpanOver(overA.data(), len, tint, alpha);
            av.blendSpanOver(overB.data(), len, tint, alpha);
            require(overA == overB, "blendSpanOver scalar/AVX2 parity");
        }
    }
}

void testSimdAddOverdriveParity() {
    const auto& sc = simd::opsFor(simd::SimdLevel::Scalar);
    const auto& av = simd::opsFor(simd::SimdLevel::Avx2);
    const Rgb8 hot{240, 120, 40};

    for (std::size_t len : {1u, 7u, 8u, 15u, 23u, 69u}) {
        for (std::uint32_t energy : {0u, 32u, 180u, 256u, 512u, 1024u, 2048u}) {
            auto addA = makePattern(len, energy);
            auto addB = addA;
            sc.blendSpanAdd(addA.data(), len, hot, energy);
            av.blendSpanAdd(addB.data(), len, hot, energy);
            require(addA == addB, "blendSpanAdd scalar/AVX2 parity");
        }
    }

    // Verify white-hot overdrive formula explicitly: (peak - 255) * 107 >> 8.
    std::array<std::uint8_t, 4> px{200, 10, 10, 255};
    sc.blendSpanAdd(px.data(), 1u, {200, 0, 0}, 256u);
    // r = 400, peak = 400, overflow = ((400 - 255) * 107) >> 8 = (145 * 107) >> 8 = 60.
    require(px[0] == 255u && px[1] == 70u && px[2] == 70u && px[3] == 255u,
            "white-hot overdrive exact channel math");
}

void testSimdScanlineAfterglowHaloParity() {
    const auto& sc = simd::opsFor(simd::SimdLevel::Scalar);
    const auto& av = simd::opsFor(simd::SimdLevel::Avx2);
    const Rgb8 bg{11, 23, 25};
    const std::uint32_t bgPacked = simd::packRgba(bg, 255u);

    for (std::size_t len : {1u, 7u, 8u, 17u, 69u}) {
        auto scanA = makePattern(len, 5u);
        for (std::size_t i = 0; i < len; i += 3u) {
            simd::storePxU32(scanA.data() + i * 4u, bgPacked);
        }
        auto scanB = scanA;
        sc.applyScanlinesRow(scanA.data(), len, bgPacked, 212u);
        av.applyScanlinesRow(scanB.data(), len, bgPacked, 212u);
        require(scanA == scanB, "applyScanlinesRow scalar/AVX2 parity");

        auto curA = makePattern(len, 11u);
        auto prvA = makePattern(len, 23u);
        auto curB = curA;
        auto prvB = prvA;
        sc.afterglowRow(curA.data(), prvA.data(), len, bg, 196u);
        av.afterglowRow(curB.data(), prvB.data(), len, bg, 196u);
        require(curA == curB && prvA == prvB, "afterglowRow scalar/AVX2 parity");
    }

    for (bool additive : {false, true}) {
        for (float dy2 : {0.25f, 1.0f, 16.0f}) {
            const simd::HaloParams hp{31.5f, dy2, 0.0f, 1.0f / 24.0f, 220.0f, {164, 248, 177}, additive};
            auto haloA = makePattern(69u, additive ? 7u : 13u);
            auto haloB = haloA;
            sc.dotHaloRow(haloA.data(), 69u, 0u, hp);
            av.dotHaloRow(haloB.data(), 69u, 0u, hp);
            assertMaxChannelDiff(haloA, haloB, 1, "dotHaloRow scalar/AVX2 parity");
        }
    }
}

void testSimdLevelSwitching() {
    SimdGuard guard;
    require(simd::simdLevelSupported(simd::SimdLevel::Scalar), "scalar always supported");
    require(simd::setSimdLevel(simd::SimdLevel::Scalar), "switch to scalar");
    require(simd::activeSimdLevel() == simd::SimdLevel::Scalar, "active is scalar");
    if (simd::simdLevelSupported(simd::SimdLevel::Avx2)) {
        require(simd::setSimdLevel(simd::SimdLevel::Avx2), "switch to avx2");
        require(simd::activeSimdLevel() == simd::SimdLevel::Avx2, "active is avx2");
    }
    simd::resetSimdLevel();
    require(simd::simdLevelSupported(simd::activeSimdLevel()), "reset level supported");
}

void testZBufferAndLineAAZ() {
    HoloFb fb;
    fb.resizeFillBg(80, 60, {10, 10, 10});

    // Half-res Z-buffer occlusion check.
    fb.clearZBuf(true);
    require(fb.hasZBuf() && fb.zHalfRes(), "half-res zbuf active");
    require(fb.zUpdate(20, 30, 0.5f), "first zUpdate writes");
    require(!fb.zUpdate(21, 31, 0.2f), "farther zUpdate rejected in same 2x2 cell");
    require(fb.zAt(20, 30) == 0.5f, "zAt matches half-res value");

    // Full-res Z-buffer occlusion check.
    fb.clearZBuf(false);
    require(fb.hasZBuf() && !fb.zHalfRes(), "full-res zbuf active");
    for (unsigned y = 0; y < 60; ++y) {
        for (unsigned x = 40; x < 80; ++x) {
            fb.zUpdate(x, y, 1.0f);
        }
    }
    fb.lineAAZ(10.0f, 30.0f, 0.5f, 70.0f, 30.0f, 0.5f, {200, 240, 200}, 0.6f, 1.0f, 0.02f, 0.15f);
    const Rgb8 frontPx = pixelAt(fb, 20, 30);
    const Rgb8 backPx = pixelAt(fb, 60, 30);
    require(frontPx.g > 180u, "unoccluded segment draws full alpha");
    require(backPx.g > 20u && backPx.g < 80u, "occluded segment dims to backAlpha");

    // Y-major depth line.
    fb.lineAAZ(25.0f, 5.0f, 0.5f, 25.0f, 55.0f, 0.5f, {240, 180, 100}, 0.6f, 1.0f, 0.02f, 0.15f);
    require(pixelAt(fb, 25, 15).r > 180u, "y-major lineAAZ visible");
}

void testVectorAndShapePrimitives() {
    HoloFb fb;
    const HoloPalette pal = holoPalette(PalettePreset::MintCRT);
    fb.resizeFillBg(160, 120, pal.bg);

    // Hairline and banded glow lines.
    fb.lineAA(10.0f, 10.0f, 140.0f, 20.0f, pal.primary, 0.5f, 0.0f, 1.0f, false);
    fb.lineAA(20.0f, 15.0f, 30.0f, 105.0f, pal.secondary, 0.8f, 2.5f, 0.9f, true);
    fb.lineAA(50.0f, 50.0f, 50.0f, 50.0f, pal.warn, 1.0f, 2.0f, 1.0f, true);
    require(pixelAt(fb, 75, 15) != pal.bg, "hairline rendered");
    require(pixelAt(fb, 25, 60) != pal.bg, "glow line rendered");

    // Polyline (closed).
    const std::array<float, 6> tri{100.0f, 20.0f, 140.0f, 20.0f, 120.0f, 50.0f};
    fb.polylineAA(tri, pal.accent, 0.6f, 0.0f, 1.0f, false, true);
    require(pixelAt(fb, 120, 20) != pal.bg, "polyline rendered");

    // Ring (hollow center untouched).
    fb.fillBg(pal.bg);
    fb.ringAA(80.0f, 60.0f, 24.0f, pal.primary, 0.8f, 1.5f, 1.0f, false);
    require(pixelAt(fb, 80, 60) == pal.bg, "ring center stays hollow");
    require(pixelAt(fb, 104, 60) != pal.bg, "ring perimeter rendered");

    // Disc & arcBand.
    fb.fillBg(pal.bg);
    fb.discAA(40.0f, 60.0f, 14.0f, pal.secondary, 1.0f);
    require(pixelAt(fb, 40, 60) == pal.secondary, "disc center filled");
    fb.arcBand(110.0f, 60.0f, 14.0f, 24.0f, 0.0f, 1.57f, pal.warn, 0.9f);
    require(pixelAt(fb, 124, 74) != pal.bg, "arcBand quadrant lit");
    require(pixelAt(fb, 96, 46) == pal.bg, "arcBand outside sector untouched");
}

void testOffscreenPrimitivesSafe() {
    HoloFb fb;
    const HoloPalette pal = holoPalette(PalettePreset::MintCRT);
    fb.resizeFillBg(64, 48, pal.bg);

    // Regression: negative/positive off-screen centers must never underflow unsigned bounds.
    fb.ringAA(-500.0f, 24.0f, 18.0f, pal.primary, 1.0f, 2.0f, 1.0f, true);
    fb.ringAA(5000.0f, -400.0f, 18.0f, pal.primary, 1.0f, 2.0f, 1.0f, false);
    fb.discAA(-300.0f, -200.0f, 12.0f, pal.secondary, 1.0f);
    fb.discAA(4000.0f, 3000.0f, 12.0f, pal.secondary, 1.0f);
    fb.dotGlow(-250.0f, 24.0f, pal.warn, 2.0f, 12.0f, 1.0f, true);
    fb.dotGlow(4000.0f, -250.0f, pal.warn, 2.0f, 12.0f, 1.0f, false);
    fb.arcBand(-200.0f, -150.0f, 8.0f, 16.0f, 0.0f, 3.14f, pal.accent, 1.0f);
    fb.arcBand(3000.0f, 2500.0f, 8.0f, 16.0f, 0.0f, 3.14f, pal.accent, 1.0f);
    fb.lineAA(-400.0f, -300.0f, -100.0f, -50.0f, pal.primary, 1.0f, 3.0f, 1.0f, true);
    fb.lineAA(900.0f, 800.0f, 1200.0f, 1100.0f, pal.primary, 1.0f, 3.0f, 1.0f, false);

    // Every pixel must remain untouched background.
    for (unsigned y = 0; y < fb.height(); ++y) {
        for (unsigned x = 0; x < fb.width(); ++x) {
            require(pixelAt(fb, x, y) == pal.bg, "off-screen primitives leave fb untouched");
        }
    }
}

void testScanFillsAndHudAndMicroText() {
    HoloFb fb;
    const HoloPalette pal = holoPalette(PalettePreset::MintCRT);
    fb.resizeFillBg(160, 120, pal.bg);

    // Even-row scanline triangle leaves odd rows untouched.
    fb.fillScanTri(20.0f, 20.0f, 80.0f, 20.0f, 50.0f, 80.0f, pal.primary, 200u);
    require(pixelAt(fb, 50, 40) != pal.bg, "fillScanTri paints even rows");
    require(pixelAt(fb, 50, 41) == pal.bg, "fillScanTri skips odd rows");

    fb.fillScanQuad(90.0f, 20.0f, 140.0f, 20.0f, 140.0f, 60.0f, 90.0f, 60.0f, pal.secondary, 180u);
    require(pixelAt(fb, 110, 40) != pal.bg, "fillScanQuad paints even rows");

    // Solid triangle and curve fill.
    fb.fillBg(pal.bg);
    fb.fillTriangle(10.0f, 10.0f, 40.0f, 10.0f, 25.0f, 40.0f, pal.warn, 1.0f);
    require(pixelAt(fb, 25, 20) == pal.warn, "fillTriangle solid");
    const std::array<float, 3> xs{50.0f, 100.0f, 150.0f};
    const std::array<float, 3> ys{80.0f, 40.0f, 70.0f};
    fb.fillAreaUnderCurve(xs, ys, 110.0f, pal.primary, 0.5f, 0.08f);
    require(pixelAt(fb, 100, 60) != pal.bg, "fillAreaUnderCurve lit");

    // Blip, reticle, HUD ticks, grid lines, strokeRect, fillRect negative clip.
    fb.fillRect(-10, -10, 20, 20, pal.dim, 1.0f);
    fb.strokeRect(5, 5, 30, 20, pal.accent, 1.0f);
    fb.drawGridLines(0, 0, 160, 120, 4, 3, pal.grid, 0.5f);
    fb.pixelBlip(80.0f, 60.0f, pal.primary, pal.text, 2);
    require(pixelAt(fb, 80, 60) == pal.text, "pixelBlip bright core");
    fb.drawTargetReticle(80.0f, 60.0f, pal.primary, pal.accent, 12.0f, true);
    fb.drawHudTicks(pal.dim);

    // 5x7 micro-font measurement and rendering.
    require(HoloFb::measureMicroText("", 1) == 0, "measure empty");
    require(HoloFb::measureMicroText("A", 1) == 5, "measure single glyph");
    require(HoloFb::measureMicroText("AB", 1) == 11, "measure 2 glyphs");
    require(HoloFb::measureMicroText("AB", 2) == 22, "measure scaled");
    fb.fillBg(pal.bg);
    fb.drawMicroText(8, 12, "Az09+-%:/?", pal.text, 1.0f, 1);
    fb.drawMicroText(-3, -2, "CLIP", pal.primary, 1.0f, 2);
    bool anyLit = false;
    for (unsigned y = 12; y < 19; ++y) {
        for (unsigned x = 8; x < 68; ++x) {
            if (pixelAt(fb, x, y) == pal.text) anyLit = true;
        }
    }
    require(anyLit, "drawMicroText renders glyphs");
}

void testBackdropCacheTwoHit() {
    BackdropCache dragCache(BackdropCache::kDefaultMaxBytes, true);
    HoloFb fb;
    fb.resizeNoClear(16, 16);

    for (std::uint64_t sig = 1; sig <= 5; ++sig) {
        const bool hit = dragCache.getOrRender({sig, 16, 16}, fb, [&](HoloFb& f) {
            f.fillBg({static_cast<std::uint8_t>(sig * 20u), 10, 10});
        });
        require(!hit, "unique drag keys miss");
        require(dragCache.totalBytes() == 0u, "drag misses not admitted");
    }

    int renders = 0;
    const BackdropKey staticKey{42ull, 16, 16};
    for (int i = 0; i < 3; ++i) {
        const bool hit = dragCache.getOrRender(staticKey, fb, [&](HoloFb& f) {
            ++renders;
            f.fillBg({77, 88, 99});
        });
        require(hit == (i == 2), "2-hit admission hits on 3rd call");
    }
    require(renders == 2 && dragCache.entryCount() == 1u, "admitted after 2 hits");
    require(pixelAt(fb, 0, 0) == Rgb8{77, 88, 99}, "hit restores pixels");
}

void testBackdropCacheEvictionAndSegs() {
    HoloFb fb;
    fb.resizeNoClear(16, 16);
    BackdropCache lruCache(3072u, false);
    for (std::uint64_t sig = 1; sig <= 5; ++sig) {
        lruCache.getOrRender({sig, 16, 16}, fb, [&](HoloFb& f) {
            f.fillBg({static_cast<std::uint8_t>(sig), 0, 0});
        });
        require(lruCache.totalBytes() <= 3072u, "byte cap never exceeded");
    }
    require(lruCache.entryCount() == 3u && lruCache.totalBytes() == 3072u, "exact 3 entries kept");
    require(lruCache.getOrRender({5ull, 16, 16}, fb, [](HoloFb&) { require(false, "MRU hit"); }),
            "newest entry cached");
    bool evictedRendered = false;
    lruCache.getOrRender({1ull, 16, 16}, fb, [&](HoloFb& f) {
        evictedRendered = true;
        f.fillBg({1, 0, 0});
    });
    require(evictedRendered, "oldest LRU entry evicted");

    BackdropCache segCache(4096u, true);
    const BackdropKey segKey{99ull, 16, 16};
    int segRenders = 0;
    for (int i = 0; i < 3; ++i) {
        const auto* segs = segCache.getOrRenderWithSegs(
            segKey, fb, [&](HoloFb& f, std::vector<std::array<float, 4>>& out) {
                ++segRenders;
                f.fillBg({12, 34, 56});
                out.push_back({1.0f, 2.0f, 3.0f, 4.0f});
            });
        require(segs != nullptr && segs->size() == 1u && (*segs)[0][3] == 4.0f,
                "auxSegs returned on miss and hit");
    }
    require(segRenders == 2, "auxSegs cached after 2 hits");
    segCache.clear();
    require(segCache.totalBytes() == 0u && segCache.entryCount() == 0u, "cache clear resets");
}

void testBackdropCacheMultiPaneAndOversize() {
    // 9-pane static wall with 2-hit admission admits all 9 panes on frame 2.
    BackdropCache wallCache(BackdropCache::kDefaultMaxBytes, true);
    HoloFb fb;
    fb.resizeNoClear(16, 16);
    for (int frame = 0; frame < 3; ++frame) {
        for (std::uint64_t pane = 1; pane <= 9; ++pane) {
            const bool hit = wallCache.getOrRender({pane, 16, 16}, fb, [&](HoloFb& f) {
                f.fillBg({static_cast<std::uint8_t>(pane * 20u), 30, 40});
            });
            require(hit == (frame == 2), "9-pane wall admits on frame 2 and hits on frame 3");
        }
    }
    require(wallCache.entryCount() == 9u, "all 9 panes cached");

    // Oversized entry (> maxBytes) does not evict existing cached entries.
    BackdropCache tinyCap(1024u, false);
    tinyCap.getOrRender({1ull, 16, 16}, fb, [](HoloFb& f) { f.fillBg({10, 20, 30}); });
    require(tinyCap.entryCount() == 1u, "small entry stored");
    HoloFb big;
    big.resizeNoClear(32, 32); // 4096 bytes > 1024 cap
    tinyCap.getOrRender({2ull, 32, 32}, big, [](HoloFb& f) { f.fillBg({50, 60, 70}); });
    require(tinyCap.entryCount() == 1u && tinyCap.totalBytes() == 1024u,
            "oversize miss leaves existing entry intact");
}

void testFbDotGlowSimdParityAndResizeClamp() {
    SimdGuard guard;
    HoloFb clamped;
    clamped.resizeClear(3000, 2000);
    require(clamped.width() == HoloFb::kMaxWidth && clamped.height() == HoloFb::kMaxHeight,
            "resize clamps to kMaxWidth x kMaxHeight");

    HoloFb a;
    HoloFb b;
    a.resizeFillBg(96, 80, {11, 23, 25});
    b.resizeFillBg(96, 80, {11, 23, 25});

    simd::setSimdLevel(simd::SimdLevel::Scalar);
    a.dotGlow(47.5f, 39.5f, {164, 248, 177}, 0.0f, 22.0f, 0.9f, true);
    a.dotGlow(20.25f, 18.75f, {253, 193, 113}, 2.0f, 14.0f, 0.7f, false);

    if (simd::simdLevelSupported(simd::SimdLevel::Avx2)) {
        simd::setSimdLevel(simd::SimdLevel::Avx2);
    }
    b.dotGlow(47.5f, 39.5f, {164, 248, 177}, 0.0f, 22.0f, 0.9f, true);
    b.dotGlow(20.25f, 18.75f, {253, 193, 113}, 2.0f, 14.0f, 0.7f, false);

    std::vector<std::uint8_t> pa(a.pixels().begin(), a.pixels().end());
    std::vector<std::uint8_t> pb(b.pixels().begin(), b.pixels().end());
    assertMaxChannelDiff(pa, pb, 1, "dotGlow full-frame scalar vs AVX2 parity");
}

void testPostFxAfterglowAndLoupe() {
    const HoloPalette pal = holoPalette(PalettePreset::MintCRT);
    std::vector<std::uint8_t> prev;
    std::vector<std::uint8_t> frame{220, 240, 200, 255, 11, 23, 25, 255};
    applyAfterglow(frame, prev, pal.bg, 180u);
    require(prev == frame, "first afterglow seeds prev");

    std::vector<std::uint8_t> dark{11, 23, 25, 255, 11, 23, 25, 255};
    applyAfterglow(dark, prev, pal.bg, 180u);
    require(dark[0] > pal.bg.r && dark[0] < 220u, "afterglow red decays toward bg");
    require(dark[1] > pal.bg.g && dark[1] < 240u, "afterglow green decays toward bg");
    require(dark[4] == pal.bg.r && dark[5] == pal.bg.g, "bg pixels stay at bg");

    // Loupe bounds safety across center, corners, out-of-bounds, NaN, and tiny FB.
    HoloFb fb;
    fb.resizeFillBg(120, 100, pal.bg);
    fb.fillRect(55, 45, 10, 10, pal.primary, 1.0f);
    applyLoupe(fb, 60.0f, 50.0f, pal.primary, pal.text, 2.5f);
    applyLoupe(fb, 0.0f, 0.0f, pal.primary, pal.text, 2.5f);
    applyLoupe(fb, 119.0f, 99.0f, pal.primary, pal.text, 2.5f);
    applyLoupe(fb, -5.0f, 10.0f, pal.primary, pal.text, 2.5f);
    applyLoupe(fb, 200.0f, 200.0f, pal.primary, pal.text, 2.5f);
    applyLoupe(fb, std::numeric_limits<float>::quiet_NaN(), 10.0f, pal.primary, pal.text, 2.5f);

    HoloFb tiny;
    tiny.resizeFillBg(8, 8, pal.bg);
    applyLoupe(tiny, 4.0f, 4.0f, pal.primary, pal.text, 2.5f);

    // Full PostFX pipeline.
    std::vector<std::uint8_t> agBuf;
    PostFxConfig cfg{};
    cfg.afterglow = true;
    cfg.scanlines = true;
    cfg.loupe = true;
    cfg.loupeX = 60.0f;
    cfg.loupeY = 50.0f;
    applyPostFx(fb, agBuf, cfg, pal);
    require(agBuf.size() == fb.pixels().size(), "applyPostFx populates afterglow buffer");
    cfg.afterglow = false;
    applyPostFx(fb, agBuf, cfg, pal);
    require(agBuf.empty(), "disabling afterglow clears persistence buffer");
}

} // namespace

int main() {
    testPalettesAndUtilities();
    testScientificColorRamps();
    testSimdFillAndBlendParity();
    testSimdAddOverdriveParity();
    testSimdScanlineAfterglowHaloParity();
    testSimdLevelSwitching();
    testZBufferAndLineAAZ();
    testVectorAndShapePrimitives();
    testOffscreenPrimitivesSafe();
    testScanFillsAndHudAndMicroText();
    testBackdropCacheTwoHit();
    testBackdropCacheEvictionAndSegs();
    testBackdropCacheMultiPaneAndOversize();
    testFbDotGlowSimdParityAndResizeClamp();
    testPostFxAfterglowAndLoupe();
    std::cout << "test_holo_fb: ALL PASS (AVX2="
              << (simd::simdLevelSupported(simd::SimdLevel::Avx2) ? "on" : "off") << ")\n";
    return 0;
}
