// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace nuski::holo {

struct Rgb8 {
    std::uint8_t r{}, g{}, b{};
    constexpr bool operator==(const Rgb8&) const = default;
};

enum class PalettePreset : std::uint8_t {
    MintCRT = 0,
    AmberCRT = 1,
    ArcticBlue = 2,
    Ultraviolet = 3,
    Win98Teal = 4,
    LabPaper = 5
};

struct HoloPalette {
    Rgb8 bg{};
    Rgb8 grid{};
    Rgb8 dim{};
    Rgb8 primary{};
    Rgb8 secondary{};
    Rgb8 accent{};
    Rgb8 warn{};
    Rgb8 alert{};
    Rgb8 text{};
    bool light{false};
};

HoloPalette holoPalette(PalettePreset preset) noexcept;
const char* palettePresetName(PalettePreset preset) noexcept;

enum class ColorRamp : std::uint8_t {
    Thermal = 0,
    RadarDbz = 1,
    Hypsometric = 2,
    Bathymetry = 3,
    Viridis = 4,
    Plasma = 5,
    Ice = 6,
    Anomaly = 7
};

Rgb8 sampleRamp(ColorRamp ramp, float t) noexcept;
Rgb8 lerpRgb(Rgb8 a, Rgb8 b, float t) noexcept;
Rgb8 scaleRgb(Rgb8 c, float factor) noexcept;
float bayer4(unsigned x, unsigned y) noexcept;
std::uint64_t fnv1a64(std::span<const std::uint64_t> parts) noexcept;

// High-throughput RGBA8888 software/SIMD pixel framebuffer with optional half-res Z-buffer.
class HoloFb {
public:
    static constexpr unsigned kMaxWidth = 1440;
    static constexpr unsigned kMaxHeight = 900;

    HoloFb() = default;

    void resizeNoClear(unsigned w, unsigned h);
    void resizeClear(unsigned w, unsigned h);
    void resizeFillBg(unsigned w, unsigned h, Rgb8 bg);
    void fillBg(Rgb8 bg);

    unsigned width() const noexcept { return width_; }
    unsigned height() const noexcept { return height_; }
    bool empty() const noexcept { return width_ == 0 || height_ == 0; }
    std::size_t strideBytes() const noexcept { return static_cast<std::size_t>(width_) * 4u; }

    std::span<const std::uint8_t> pixels() const noexcept { return rgba_; }
    std::span<std::uint8_t> pixelsMut() noexcept { return rgba_; }

    // Depth buffer (half-resolution by default to stay L2-resident; optional full-resolution).
    void clearZBuf(bool halfRes = true);
    bool hasZBuf() const noexcept { return zUsed_; }
    bool zHalfRes() const noexcept { return zHalfRes_; }
    float zAt(unsigned x, unsigned y) const noexcept;
    bool zUpdate(unsigned x, unsigned y, float z) noexcept;

    // Pixel and span writes.
    void setPx(unsigned x, unsigned y, std::uint8_t r, std::uint8_t g, std::uint8_t b,
               std::uint8_t a = 255) noexcept;
    void blendOverU8(unsigned x, unsigned y, Rgb8 rgb, std::uint32_t alpha256) noexcept;
    void blendOver(unsigned x, unsigned y, Rgb8 rgb, float alpha) noexcept;
    void blendAdd(unsigned x, unsigned y, Rgb8 rgb, float energy) noexcept;
    void blendLaser(unsigned x, unsigned y, Rgb8 rgb, std::uint32_t alpha256) noexcept;
    void blendSpanOver(unsigned y, unsigned x0, unsigned x1, Rgb8 rgb,
                       std::uint32_t alpha256) noexcept;
    void blendSpanAdd(unsigned y, unsigned x0, unsigned x1, Rgb8 rgb,
                      std::uint32_t alpha256) noexcept;

    void fillRect(int x0, int y0, int w, int h, Rgb8 rgb, float alpha = 1.0f);
    void strokeRect(int x0, int y0, int w, int h, Rgb8 rgb, float alpha = 1.0f);
    void setBlock(unsigned x0, unsigned y0, unsigned size, Rgb8 rgb) noexcept;
    void blendBlock(unsigned x0, unsigned y0, unsigned size, Rgb8 rgb, float alpha) noexcept;
    void applyMicroScanlines(Rgb8 bg, std::uint16_t mul256 = 216) noexcept;

    // Analytical SDF & anti-aliased vector primitives.
    void lineAA(float x0, float y0, float x1, float y1, Rgb8 rgb,
                float halfWidth = 0.6f, float glowRadius = 0.0f,
                float alpha = 1.0f, bool additive = false);
    void lineAAZ(float x0, float y0, float z0, float x1, float y1, float z1,
                 Rgb8 rgb, float halfWidth = 0.6f, float alpha = 1.0f,
                 float zBias = 0.02f, float backAlpha = 0.16f);
    void polylineAA(std::span<const float> xyPairs, Rgb8 rgb,
                    float halfWidth = 0.6f, float glowRadius = 0.0f,
                    float alpha = 1.0f, bool additive = false, bool closed = false);
    void dotGlow(float cx, float cy, Rgb8 rgb, float coreR, float glowR,
                 float alpha = 1.0f, bool additive = true);
    void ringAA(float cx, float cy, float radius, Rgb8 rgb,
                float halfWidth = 0.7f, float glowRadius = 1.5f,
                float alpha = 0.9f, bool additive = true);
    void discAA(float cx, float cy, float radius, Rgb8 rgb, float alpha = 1.0f);
    void arcBand(float cx, float cy, float rIn, float rOut, float a0Rad, float a1Rad,
                 Rgb8 rgb, float alpha = 0.85f);

    // Polygon, glass scanline, and curve area fills.
    void fillTriangle(float x0, float y0, float x1, float y1, float x2, float y2,
                      Rgb8 rgb, float alpha = 1.0f);
    void fillScanTri(float x0, float y0, float x1, float y1, float x2, float y2,
                     Rgb8 rgb, std::uint32_t alpha256);
    void fillScanQuad(float x0, float y0, float x1, float y1,
                      float x2, float y2, float x3, float y3,
                      Rgb8 rgb, std::uint32_t alpha256);
    void fillAreaUnderCurve(std::span<const float> xs, std::span<const float> ys,
                            float baselineY, Rgb8 rgb, float topAlpha = 0.35f,
                            float bottomAlpha = 0.04f);

    // Tactical, scientific, and micro-HUD helpers.
    void pixelBlip(float cx, float cy, Rgb8 rgb, Rgb8 core, int radius = 2);
    void drawTargetReticle(float cx, float cy, Rgb8 rgb, Rgb8 accent,
                           float gap = 12.0f, bool locked = false);
    void drawHudTicks(Rgb8 edge);
    void drawGridLines(int x0, int y0, int w, int h, int cols, int rows,
                       Rgb8 gridRgb, float alpha = 0.45f);

    // Crisp built-in 5x7 HUD micro-font (pixel-exact, zero external font dependency).
    void drawMicroText(int x, int y, std::string_view text, Rgb8 rgb,
                       float alpha = 1.0f, int scale = 1);
    static int measureMicroText(std::string_view text, int scale = 1) noexcept;

private:
    unsigned width_{0};
    unsigned height_{0};
    std::vector<std::uint8_t> rgba_;
    std::vector<float> zbuf_;
    unsigned zWidth_{0};
    unsigned zHeight_{0};
    bool zUsed_{false};
    bool zHalfRes_{true};
};

} // namespace nuski::holo
