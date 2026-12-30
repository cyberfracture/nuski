// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/core/theme.h>
#include <nuski/holo/drafting.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <vector>

using namespace nuski;
using namespace nuski::holo;

namespace {

void require(bool ok, const char* msg) {
    if (ok) return;
    std::cerr << "FAIL: " << msg << '\n';
    std::abort();
}

constexpr Color toColor(Rgb8 c) noexcept {
    return {c.r, c.g, c.b, 255u};
}

Rgb8 pixelAt(const HoloFb& fb, unsigned x, unsigned y) {
    const auto px = fb.pixels();
    const std::size_t i = (static_cast<std::size_t>(y) * fb.width() + x) * 4u;
    return {px[i], px[i + 1u], px[i + 2u]};
}

float luma(Rgb8 c) noexcept {
    return (0.2126f * float(c.r) + 0.7152f * float(c.g) + 0.0722f * float(c.b)) / 255.0f;
}

float maxChannelDeltaFrac(Rgb8 a, Rgb8 b) noexcept {
    const int dr = std::abs(int(a.r) - int(b.r));
    const int dg = std::abs(int(a.g) - int(b.g));
    const int db = std::abs(int(a.b) - int(b.b));
    return static_cast<float>(std::max({dr, dg, db})) / 255.0f;
}

void assertAllOpaque(const HoloFb& fb, const char* msg) {
    const auto px = fb.pixels();
    for (std::size_t i = 3u; i < px.size(); i += 4u) {
        require(px[i] == 255u, msg);
    }
}

unsigned countChangedPixels(const HoloFb& fb, Rgb8 bg) {
    unsigned n = 0u;
    for (unsigned y = 0u; y < fb.height(); ++y) {
        for (unsigned x = 0u; x < fb.width(); ++x) {
            if (pixelAt(fb, x, y) != bg) ++n;
        }
    }
    return n;
}

void verifyPaletteInvariants(const DraftingPalette& pal, const char* label) {
    require(relativeLuminance(toColor(pal.paper)) > 0.85, label);
    require(contrast(toColor(pal.ink), toColor(pal.paper)) >= 10.0, label);
    require(contrast(toColor(pal.inkSecondary), toColor(pal.paper)) >= 4.5, label);
    require(contrast(toColor(pal.accent), toColor(pal.paper)) >= 4.5, label);
    require(contrast(toColor(pal.warn), toColor(pal.paper)) >= 4.5, label);
    require(contrast(toColor(pal.alert), toColor(pal.paper)) >= 4.5, label);
    for (const Rgb8 wash : {pal.landWash, pal.waterWash, pal.shadeCool, pal.shadeWarm}) {
        const float d = maxChannelDeltaFrac(wash, pal.paper);
        require(d >= 0.04f && d <= 0.14f, "wash within 4-14% of paper");
    }
    for (const Rgb8 ink : pal.seriesInks) {
        require(contrast(toColor(ink), toColor(pal.paper)) >= 4.5, "seriesInk readable on paper");
    }
    const HoloPalette hp = holoPaletteFromDrafting(pal);
    require(hp.light && hp.bg == pal.paper && hp.text == pal.ink, "holoPaletteFromDrafting");
}

void testPalettes() {
    for (const Theme t : {Theme::Daylight, Theme::Paper, Theme::Sage, Theme::Amber}) {
        verifyPaletteInvariants(draftingPaletteFromTheme(themeTokens(t)), "light theme palette");
    }
    verifyPaletteInvariants(draftingPaletteBlueprint(), "blueprint palette");
    verifyPaletteInvariants(draftingPaletteIndiaInk(), "india ink palette");
    verifyPaletteInvariants(draftingPaletteFromTheme(themeTokens(Theme::Midnight)),
                            "dark theme fallback produces light paper sheet");
}

void testPenHalfWidthAndStrokes() {
    require(std::abs(penHalfWidth(PenNib::Hairline, 1.0f) - 0.38f) < 1e-4f, "hairline width");
    require(std::abs(penHalfWidth(PenNib::Fine, 1.0f) - 0.55f) < 1e-4f, "fine width");
    require(std::abs(penHalfWidth(PenNib::Medium, 1.0f) - 0.82f) < 1e-4f, "medium width");
    require(std::abs(penHalfWidth(PenNib::Heavy, 1.0f) - 1.18f) < 1e-4f, "heavy width");
    require(std::abs(penHalfWidth(PenNib::Fine, 0.2f) - 0.55f * 0.75f) < 1e-4f, "dpi clamp lo");
    require(std::abs(penHalfWidth(PenNib::Fine, 9.0f) - 0.55f * 4.0f) < 1e-4f, "dpi clamp hi");
    require(std::abs(penHalfWidth(PenNib::Fine, std::numeric_limits<float>::quiet_NaN()) - 0.55f) <
                1e-4f,
            "dpi NaN safe");

    const DraftingPalette pal = draftingPaletteIndiaInk();
    std::array<unsigned, 4> inkPixels{};
    for (std::uint8_t n = 0u; n < 4u; ++n) {
        HoloFb fb;
        fb.resizeFillBg(80, 40, pal.paper);
        penLineAA(fb, 10.0f, 20.5f, 70.0f, 20.5f, pal.ink, static_cast<PenNib>(n), 1.0f, 1.0f);
        assertAllOpaque(fb, "penLineAA opaque");
        inkPixels[n] = countChangedPixels(fb, pal.paper);
    }
    require(inkPixels[0] > 0u && inkPixels[0] <= inkPixels[1], "hairline <= fine");
    require(inkPixels[1] < inkPixels[2] && inkPixels[2] < inkPixels[3], "nib width monotonic");
}

void testDashedContinuityAndPrimitives() {
    const DraftingPalette pal = draftingPaletteIndiaInk();
    HoloFb fb;
    fb.resizeFillBg(120, 120, pal.paper);
    // Horizontal 5px (10.5->15.5) then vertical 35px (20.5->55.5) with dashLong (7 on, 3.5 off):
    // dash 1 crosses corner (15.5, 20.5) to y=22.5, gap spans [22.5, 26.0], dash 2 resumes at 26.0.
    const std::array<float, 6> corner{10.5f, 20.5f, 15.5f, 20.5f, 15.5f, 55.5f};
    penPolylineDashedAA(fb, corner, pal.ink, PenNib::Fine, DashPattern::dashLong(), 1.0f, false);
    assertAllOpaque(fb, "penPolylineDashedAA opaque");
    require(luma(pixelAt(fb, 12, 20)) < 0.3f, "dash 1 on before corner");
    require(luma(pixelAt(fb, 15, 21)) < 0.3f, "dash 1 continues past corner");
    require(pixelAt(fb, 15, 24) == pal.paper, "gap immediately after 7px arc-length");
    require(luma(pixelAt(fb, 15, 29)) < 0.3f, "dash 2 resumes cleanly");

    HoloFb primFb;
    primFb.resizeFillBg(100, 100, pal.paper);
    const std::array<float, 6> poly{10.5f, 10.5f, 40.5f, 10.5f, 25.5f, 35.5f};
    penPolylineAA(primFb, poly, pal.ink, PenNib::Medium, 1.0f, true);
    penRingAA(primFb, 70.0f, 30.0f, 15.0f, pal.ink, PenNib::Hairline);
    penDiscAA(primFb, 70.0f, 70.0f, 10.0f, pal.inkSecondary, 0.8f);
    for (const DashPattern pat : {DashPattern::solid(), DashPattern::dashShort(),
                                  DashPattern::dashDot(), DashPattern::dotted()}) {
        penPolylineDashedAA(primFb, poly, pal.inkMuted, PenNib::Hairline, pat, 0.9f, true);
    }
    assertAllOpaque(primFb, "polyline/ring/disc/dash presets opaque");
    require(luma(pixelAt(primFb, 70, 70)) < 0.5f, "penDiscAA filled center");
    require(luma(pixelAt(primFb, 85, 30)) < 0.7f, "penRingAA stroked perimeter");
}

void testDashedRing() {
    const DraftingPalette pal = draftingPaletteIndiaInk();
    HoloFb ringFb;
    ringFb.resizeFillBg(100, 100, pal.paper);
    penRingDashedAA(ringFb, 50.0f, 50.0f, 30.0f, pal.ink, PenNib::Fine, DashPattern::dashLong());
    assertAllOpaque(ringFb, "penRingDashedAA opaque");
    unsigned darkArc = 0u;
    unsigned lightArc = 0u;
    for (int i = 0; i < 120; ++i) {
        const float a = static_cast<float>(i) * (6.2831853f / 120.0f);
        const auto x = static_cast<unsigned>(std::lround(50.0f + 30.0f * std::cos(a)));
        const auto y = static_cast<unsigned>(std::lround(50.0f + 30.0f * std::sin(a)));
        if (luma(pixelAt(ringFb, x, y)) < 0.6f) {
            ++darkArc;
        } else {
            ++lightArc;
        }
    }
    require(darkArc > 25u && lightArc > 15u, "dashed ring has alternating on/off arcs");
}

void testAllMarkerShapes() {
    const DraftingPalette pal = draftingPaletteFromTheme(themeTokens(Theme::Daylight));
    for (std::uint8_t s = 0u; s < 6u; ++s) {
        HoloFb fb;
        fb.resizeFillBg(64, 64, pal.paper);
        // Pre-draw horizontal line through center to verify hollow knockout fills.
        penLineAA(fb, 4.0f, 32.5f, 60.0f, 32.5f, pal.accent, PenNib::Fine, 1.0f);
        penMarker(fb, 32.5f, 32.5f, 8.0f, static_cast<MarkerShape>(s),
                  pal.ink, pal.paper, 1.0f, 1.0f);
        assertAllOpaque(fb, "penMarker opaque");
        const auto shape = static_cast<MarkerShape>(s);
        if (shape == MarkerShape::HollowCircle) {
            require(pixelAt(fb, 32, 32) == pal.paper, "HollowCircle knocks out center with fillRgb");
            require(luma(pixelAt(fb, 40, 32)) < 0.4f, "HollowCircle strokes rim");
        } else if (shape == MarkerShape::SolidDot) {
            require(pixelAt(fb, 32, 32) == pal.ink, "SolidDot fills center with strokeInk");
        } else if (shape == MarkerShape::Crosshair) {
            require(luma(pixelAt(fb, 32, 26)) < 0.4f, "Crosshair vertical arm");
            require(pixelAt(fb, 38, 26) == pal.paper, "Crosshair open diagonal quadrant");
        } else {
            require(pixelAt(fb, 32, 32) == pal.paper, "Hollow poly marker fills center");
            require(countChangedPixels(fb, pal.paper) > 60u, "Poly marker strokes outline");
        }
    }
}

bool pointInTriangle(float px, float py, float ax, float ay, float bx, float by,
                     float cx, float cy) noexcept {
    const auto cross = [](float x0, float y0, float x1, float y1, float x, float y) noexcept {
        return (x1 - x0) * (y - y0) - (y1 - y0) * (x - x0);
    };
    const float c0 = cross(ax, ay, bx, by, px, py);
    const float c1 = cross(bx, by, cx, cy, px, py);
    const float c2 = cross(cx, cy, ax, ay, px, py);
    return (c0 >= 0.0f && c1 >= 0.0f && c2 >= 0.0f) ||
           (c0 <= 0.0f && c1 <= 0.0f && c2 <= 0.0f);
}

void testAllHatchStylesStrictlyInside() {
    const DraftingPalette pal = draftingPaletteIndiaInk();
    const std::array<float, 6> tri{50.0f, 16.0f, 84.0f, 80.0f, 16.0f, 80.0f};
    std::array<unsigned, 5> counts{};
    for (std::uint8_t s = 0u; s < 5u; ++s) {
        HoloFb fb;
        fb.resizeFillBg(100, 100, pal.paper);
        fillHatchPoly(fb, tri, static_cast<HatchStyle>(s), 5.0f, pal.ink, 0.45f, 1.0f);
        assertAllOpaque(fb, "fillHatchPoly opaque");
        unsigned insideHits = 0u;
        for (unsigned y = 0u; y < fb.height(); ++y) {
            for (unsigned x = 0u; x < fb.width(); ++x) {
                const bool changed = pixelAt(fb, x, y) != pal.paper;
                const bool inside = pointInTriangle(float(x) + 0.5f, float(y) + 0.5f,
                                                    tri[0], tri[1], tri[2], tri[3], tri[4], tri[5]);
                require(inside || !changed, "hatch pixel stayed strictly inside polygon");
                if (inside && changed) ++insideHits;
            }
        }
        require(insideHits > 120u, "hatch drew visible lines inside polygon");
        counts[s] = insideHits;
    }
    require(counts[static_cast<std::size_t>(HatchStyle::Cross)] >
                counts[static_cast<std::size_t>(HatchStyle::Diag45)],
            "Cross hatch denser than Diag45");
}

void testHatchRectAndCurve() {
    const DraftingPalette pal = draftingPaletteIndiaInk();
    HoloFb rectFb;
    rectFb.resizeFillBg(80, 80, pal.paper);
    fillHatchRect(rectFb, 20.0f, 20.0f, 40.0f, 40.0f, HatchStyle::Diag45, 6.0f, pal.ink, 0.4f);
    assertAllOpaque(rectFb, "fillHatchRect opaque");
    require(countChangedPixels(rectFb, pal.paper) > 100u, "fillHatchRect drew strokes");
    require(pixelAt(rectFb, 18, 40) == pal.paper && pixelAt(rectFb, 62, 40) == pal.paper,
            "fillHatchRect clipped cleanly");

    HoloFb curveFb;
    curveFb.resizeFillBg(80, 80, pal.paper);
    const std::array<float, 5> xs{10.0f, 25.0f, 40.0f, 55.0f, 70.0f};
    const std::array<float, 5> ys{60.0f, 35.0f, 20.0f, 35.0f, 60.0f};
    fillHatchUnderCurve(curveFb, xs, ys, 65.0f, HatchStyle::Diag135, 5.0f, pal.ink, 0.35f);
    assertAllOpaque(curveFb, "fillHatchUnderCurve opaque");
    require(countChangedPixels(curveFb, pal.paper) > 120u, "fillHatchUnderCurve drew strokes");
    require(pixelAt(curveFb, 40, 10) == pal.paper && pixelAt(curveFb, 40, 72) == pal.paper,
            "fillHatchUnderCurve clipped outside curve/baseline");
}

void testGaussianContourSymmetry() {
    const DraftingPalette pal = draftingPaletteFromTheme(themeTokens(Theme::Daylight));
    constexpr unsigned kN = 33u;
    std::vector<float> grid(kN * kN, 0.0f);
    const float mid = 0.5f * static_cast<float>(kN - 1u);
    for (unsigned r = 0u; r < kN; ++r) {
        for (unsigned c = 0u; c < kN; ++c) {
            const float dx = (static_cast<float>(c) - mid) / 7.5f;
            const float dy = (static_cast<float>(r) - mid) / 7.5f;
            grid[r * kN + c] = std::exp(-(dx * dx + dy * dy));
        }
    }
    const std::array<float, 5> levels{0.15f, 0.30f, 0.45f, 0.60f, 0.75f};
    HoloFb fb;
    fb.resizeFillBg(128, 128, pal.paper);
    drawContours(fb, grid.data(), kN, kN, 8.0f, 8.0f, 112.0f, 112.0f,
                 levels, pal.inkMuted, pal.ink, 2u, 1.0f);
    assertAllOpaque(fb, "drawContours Gaussian opaque");
    require(countChangedPixels(fb, pal.paper) > 400u, "Gaussian contours rendered");
    unsigned mirrorMismatch = 0u;
    for (unsigned y = 0u; y < 128u; ++y) {
        for (unsigned x = 0u; x < 64u; ++x) {
            const float dX = std::abs(luma(pixelAt(fb, x, y)) - luma(pixelAt(fb, 127u - x, y)));
            const float dY = std::abs(luma(pixelAt(fb, x, y)) - luma(pixelAt(fb, x, 127u - y)));
            if (dX > 0.08f || dY > 0.08f) ++mirrorMismatch;
        }
    }
    require(mirrorMismatch == 0u, "Gaussian hill contours 4-way symmetric");
}

bool hasInkPair(const HoloFb& fb, unsigned x0, unsigned y0,
                unsigned x1, unsigned y1, Rgb8 paper) {
    return pixelAt(fb, x0, y0) != paper && pixelAt(fb, x1, y1) != paper;
}

void verifySaddleCase(const std::array<float, 4>& cell, const char* label) {
    const DraftingPalette pal = draftingPaletteIndiaInk();
    const std::array<float, 1> loIso{0.25f};
    const std::array<float, 1> hiIso{0.75f};
    HoloFb fbLo;
    HoloFb fbHi;
    fbLo.resizeFillBg(64, 64, pal.paper);
    fbHi.resizeFillBg(64, 64, pal.paper);
    drawContours(fbLo, cell.data(), 2u, 2u, 4.0f, 4.0f, 56.0f, 56.0f,
                 loIso, pal.ink, pal.ink, 1u, 1.0f);
    drawContours(fbHi, cell.data(), 2u, 2u, 4.0f, 4.0f, 56.0f, 56.0f,
                 hiIso, pal.ink, pal.ink, 1u, 1.0f);
    assertAllOpaque(fbLo, label);
    assertAllOpaque(fbHi, label);
    require(countChangedPixels(fbLo, pal.paper) > 30u, label);
    require(countChangedPixels(fbHi, pal.paper) > 30u, label);
    const bool tlHigh = cell[0] > 0.5f;
    // Exact midpoints of the 4 corner chords for x0=y0=4, w=h=56, iso=0.25/0.75:
    // TL=(11,11), TR=(53,11), BL=(11,53), BR=(53,53).
    const bool trLo = hasInkPair(fbLo, 53, 11, 11, 53, pal.paper);
    const bool tlLo = hasInkPair(fbLo, 11, 11, 53, 53, pal.paper);
    const bool trHi = hasInkPair(fbHi, 53, 11, 11, 53, pal.paper);
    const bool tlHi = hasInkPair(fbHi, 11, 11, 53, 53, pal.paper);
    require(trLo == tlHigh && tlLo != tlHigh, "saddle loIso separates low corners");
    require(tlHi == tlHigh && trHi != tlHigh, "saddle hiIso separates high corners");
}

void testSaddleCasesAndHeatWash() {
    // Row-major 2x2: [TL, TR, BL, BR]
    verifySaddleCase({1.0f, 0.0f, 0.0f, 1.0f}, "marching squares saddle case 5");
    verifySaddleCase({0.0f, 1.0f, 1.0f, 0.0f}, "marching squares saddle case 10");

    const DraftingPalette pal = draftingPaletteFromTheme(themeTokens(Theme::Paper));
    std::array<float, 9> ramp{0.0f, 0.5f, 1.0f, 0.0f, 0.5f, 1.0f, 0.0f, 0.5f, 1.0f};
    HoloFb fb;
    fb.resizeFillBg(80, 40, pal.paper);
    // Request excessive 0.95 alpha: implementation MUST clamp to <= 0.28f.
    drawPaperHeatWash(fb, ramp.data(), 3u, 3u, 10.0f, 5.0f, 60.0f, 30.0f,
                      pal.paper, {0, 0, 0}, 0.95f);
    assertAllOpaque(fb, "drawPaperHeatWash opaque");
    const float loLuma = luma(pixelAt(fb, 11, 20));
    const float hiLuma = luma(pixelAt(fb, 68, 20));
    require(loLuma > hiLuma + 0.12f, "heat wash gradient progresses toward tint");
    require(hiLuma > 0.68f, "heat wash clamped <= 0.28f stays subtle paper tone");
    require(pixelAt(fb, 2, 20) == pal.paper, "heat wash clipped outside rect");
}

void testOffscreenPenSafety() {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    const DraftingPalette pal = draftingPaletteIndiaInk();
    HoloFb emptyFb;
    penLineAA(emptyFb, 0, 0, 10, 10, pal.ink);
    penRingAA(emptyFb, 5, 5, 4, pal.ink);
    penDiscAA(emptyFb, 5, 5, 4, pal.ink);
    fillHatchRect(emptyFb, 0, 0, 10, 10, HatchStyle::Cross, 4.0f, pal.ink);

    HoloFb fb;
    fb.resizeFillBg(48, 48, pal.paper);
    penLineAA(fb, nan, 10, 20, 20, pal.ink);
    penLineAA(fb, -1e6f, -1e6f, -5e5f, -5e5f, pal.ink);
    penLineAA(fb, 1e6f, inf, 20, 20, pal.ink);
    const std::array<float, 6> badPoly{nan, 5.0f, 10.0f, inf, 20.0f, 20.0f};
    penPolylineAA(fb, badPoly, pal.ink);
    penPolylineDashedAA(fb, badPoly, pal.ink, PenNib::Fine, DashPattern::dashDot());
    penRingAA(fb, nan, 10.0f, 10.0f, pal.ink);
    penRingDashedAA(fb, 10.0f, 10.0f, -5.0f, pal.ink, PenNib::Fine, DashPattern::dotted());
    penDiscAA(fb, 10.0f, 10.0f, nan, pal.ink);
    penMarker(fb, nan, 10.0f, 5.0f, MarkerShape::Diamond, pal.ink, pal.paper);
    assertAllOpaque(fb, "offscreen/NaN pen safety keeps opaque paper");
    require(countChangedPixels(fb, pal.paper) == 0u, "invalid/offscreen pen calls left fb clean");
}

void testOffscreenHatchAndContourSafety() {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    const DraftingPalette pal = draftingPaletteIndiaInk();
    HoloFb fb;
    fb.resizeFillBg(48, 48, pal.paper);
    const std::array<float, 6> badPoly{nan, 5.0f, 10.0f, inf, 20.0f, 20.0f};
    fillHatchRect(fb, -500.0f, -500.0f, 100.0f, 100.0f, HatchStyle::Diag45, 5.0f, pal.ink);
    fillHatchPoly(fb, badPoly, HatchStyle::Cross, 5.0f, pal.ink);
    const std::array<float, 3> badXs{nan, 10.0f, inf};
    const std::array<float, 3> badYs{10.0f, nan, 20.0f};
    fillHatchUnderCurve(fb, badXs, badYs, 40.0f, HatchStyle::Vertical, 4.0f, pal.ink);
    const std::array<float, 4> nanGrid{nan, 1.0f, inf, 0.0f};
    const std::array<float, 2> lvls{nan, 0.5f};
    drawContours(fb, nullptr, 2u, 2u, 0, 0, 40, 40, lvls, pal.inkMuted, pal.ink);
    drawContours(fb, nanGrid.data(), 1u, 4u, 0, 0, 40, 40, lvls, pal.inkMuted, pal.ink);
    drawContours(fb, nanGrid.data(), 2u, 2u, 0, 0, 40, 40, lvls, pal.inkMuted, pal.ink);
    drawPaperHeatWash(fb, nanGrid.data(), 2u, 2u, 0, 0, 40, 40, pal.paper, pal.accent);
    assertAllOpaque(fb, "offscreen/NaN hatch+contour safety keeps opaque paper");
    require(countChangedPixels(fb, pal.paper) == 0u, "invalid hatch/contour calls left fb clean");
}

} // namespace

int main() {
    testPalettes();
    testPenHalfWidthAndStrokes();
    testDashedContinuityAndPrimitives();
    testDashedRing();
    testAllMarkerShapes();
    testAllHatchStylesStrictlyInside();
    testHatchRectAndCurve();
    testGaussianContourSymmetry();
    testSaddleCasesAndHeatWash();
    testOffscreenPenSafety();
    testOffscreenHatchAndContourSafety();
    std::cout << "test_holo_drafting: PASS\n";
    return 0;
}
