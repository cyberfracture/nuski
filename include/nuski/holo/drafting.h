// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/core/theme.h>
#include <nuski/holo/fb.h>

#include <array>
#include <cstdint>
#include <span>

namespace nuski::holo {

// Technical drafting palette derived from Nuski light themes for pen-on-paper sheets.
struct DraftingPalette {
    Rgb8 paper{};          // Primary drawing sheet background (e.g. #FFFFFF / #FFFCF5)
    Rgb8 canvas{};         // Outer wall / workspace surface
    Rgb8 ink{};            // Primary drafting ink (>= 10:1 contrast on paper)
    Rgb8 inkSecondary{};   // Secondary linework & labels
    Rgb8 inkMuted{};       // Minor ticks, graticules, rear depth lines
    Rgb8 rule{};           // Hairline grid / axis rules
    Rgb8 landWash{};       // Subtle warm landmass wash (~4% delta from paper)
    Rgb8 waterWash{};      // Subtle cool ocean wash (~5% delta from paper)
    Rgb8 shadeCool{};      // Swiss oblique shadow wash (<= 14% delta)
    Rgb8 shadeWarm{};      // Swiss sunlit slope wash
    Rgb8 accent{};         // Primary semantic accent ink
    Rgb8 warn{};           // Caution / advisory ink
    Rgb8 alert{};          // Critical / peak alert ink
    std::array<Rgb8, 6> seriesInks{};
};

DraftingPalette draftingPaletteFromTheme(const ThemeTokens& tokens) noexcept;
DraftingPalette draftingPaletteBlueprint() noexcept;
DraftingPalette draftingPaletteIndiaInk() noexcept;
HoloPalette holoPaletteFromDrafting(const DraftingPalette& pal) noexcept;

enum class PenNib : std::uint8_t {
    Hairline = 0, // ~0.38 px half-width: graticules, grids, construction lines
    Fine = 1,     // ~0.55 px half-width: borders, intermediate contours, hatching
    Medium = 2,   // ~0.82 px half-width: coastlines, index contours, primary curves
    Heavy = 3     // ~1.18 px half-width: active transects, focal silhouettes
};

float penHalfWidth(PenNib nib, float dpiScale = 1.0f) noexcept;

struct DashPattern {
    std::array<float, 4> segs{};
    std::uint8_t count{0};
    float phase{0.0f};

    static constexpr DashPattern solid() noexcept { return {}; }
    static constexpr DashPattern dashShort() noexcept { return {{3.5f, 2.5f, 0.0f, 0.0f}, 2, 0.0f}; }
    static constexpr DashPattern dashLong() noexcept { return {{7.0f, 3.5f, 0.0f, 0.0f}, 2, 0.0f}; }
    static constexpr DashPattern dashDot() noexcept { return {{6.0f, 2.5f, 1.5f, 2.5f}, 4, 0.0f}; }
    static constexpr DashPattern dotted() noexcept { return {{1.3f, 2.4f, 0.0f, 0.0f}, 2, 0.0f}; }
};

enum class MarkerShape : std::uint8_t {
    HollowCircle = 0,
    SolidDot = 1,
    Diamond = 2,
    Crosshair = 3,
    Square = 4,
    Triangle = 5
};

enum class HatchStyle : std::uint8_t {
    Diag45 = 0,
    Diag135 = 1,
    Cross = 2,
    Horizontal = 3,
    Vertical = 4
};

// Pigment ink strokes (opaque alpha-preserving over-blending, never additive glow).
void penLineAA(HoloFb& fb, float x0, float y0, float x1, float y1, Rgb8 ink,
               PenNib nib = PenNib::Fine, float alpha = 1.0f, float dpiScale = 1.0f);

void penPolylineAA(HoloFb& fb, std::span<const float> xyPairs, Rgb8 ink,
                   PenNib nib = PenNib::Fine, float alpha = 1.0f,
                   bool closed = false, float dpiScale = 1.0f);

void penPolylineDashedAA(HoloFb& fb, std::span<const float> xyPairs, Rgb8 ink,
                         PenNib nib, const DashPattern& pattern,
                         float alpha = 1.0f, bool closed = false, float dpiScale = 1.0f);

void penRingAA(HoloFb& fb, float cx, float cy, float radius, Rgb8 ink,
               PenNib nib = PenNib::Fine, float alpha = 1.0f, float dpiScale = 1.0f);

void penRingDashedAA(HoloFb& fb, float cx, float cy, float radius, Rgb8 ink,
                     PenNib nib, const DashPattern& pattern,
                     float alpha = 1.0f, float dpiScale = 1.0f);

void penDiscAA(HoloFb& fb, float cx, float cy, float radius, Rgb8 fill, float alpha = 1.0f);

void penMarker(HoloFb& fb, float cx, float cy, float radius, MarkerShape shape,
               Rgb8 strokeInk, Rgb8 fillRgb, float alpha = 1.0f, float dpiScale = 1.0f);

// AET-clipped anti-aliased architectural pen hatching.
void fillHatchRect(HoloFb& fb, float x0, float y0, float w, float h,
                   HatchStyle style, float spacingPx, Rgb8 ink,
                   float alpha = 0.25f, float dpiScale = 1.0f);

void fillHatchPoly(HoloFb& fb, std::span<const float> xyPairs,
                   HatchStyle style, float spacingPx, Rgb8 ink,
                   float alpha = 0.25f, float dpiScale = 1.0f);

void fillHatchUnderCurve(HoloFb& fb, std::span<const float> xs, std::span<const float> ys,
                         float baselineY, HatchStyle style, float spacingPx, Rgb8 ink,
                         float alpha = 0.20f, float dpiScale = 1.0f);

// Table-driven marching-squares iso-contours (with Nielson-Hamann saddle decider).
void drawContours(HoloFb& fb, const float* grid, unsigned rows, unsigned cols,
                  float x0, float y0, float w, float h,
                  std::span<const float> levels, Rgb8 minorInk, Rgb8 majorInk,
                  unsigned majorEvery = 5u, float dpiScale = 1.0f);

// Subtle watercolor/ink tonal wash under contours (clamped low opacity, never neon).
void drawPaperHeatWash(HoloFb& fb, const float* grid, unsigned rows, unsigned cols,
                       float x0, float y0, float w, float h,
                       Rgb8 paper, Rgb8 tint, float maxAlpha = 0.22f);

} // namespace nuski::holo
