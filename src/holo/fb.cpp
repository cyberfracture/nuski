// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "nuski/holo/fb.h"

#include "holo_simd.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <utility>

namespace nuski::holo {
namespace {

constexpr float kTau = 6.28318530717958647692f;

// 6 built-in instrument palettes.
constexpr std::array<HoloPalette, 6> kPalettes{{
    // MintCRT (default phosphor)
    HoloPalette{
        {11, 23, 25}, {33, 60, 56}, {54, 86, 77}, {164, 248, 177},
        {87, 210, 181}, {235, 161, 255}, {253, 193, 113}, {247, 146, 130},
        {221, 236, 222}, false,
    },
    // AmberCRT
    HoloPalette{
        {27, 17, 7}, {67, 45, 18}, {96, 66, 26}, {255, 190, 80},
        {255, 134, 64}, {255, 117, 164}, {255, 220, 120}, {255, 91, 74},
        {247, 232, 198}, false,
    },
    // ArcticBlue
    HoloPalette{
        {7, 22, 34}, {24, 58, 75}, {38, 88, 105}, {105, 240, 220},
        {99, 180, 255}, {188, 145, 255}, {255, 209, 102}, {255, 99, 118},
        {225, 244, 250}, false,
    },
    // Ultraviolet
    HoloPalette{
        {18, 12, 37}, {49, 36, 82}, {76, 56, 117}, {185, 132, 255},
        {109, 213, 255}, {240, 112, 255}, {255, 196, 107}, {255, 100, 139},
        {233, 226, 252}, false,
    },
    // Win98Teal
    HoloPalette{
        {0, 44, 48}, {16, 82, 86}, {42, 114, 116}, {112, 255, 224},
        {128, 216, 255}, {255, 232, 112}, {255, 196, 88}, {255, 104, 104},
        {236, 248, 246}, false,
    },
    // LabPaper (light mode)
    HoloPalette{
        {246, 244, 238}, {210, 206, 196}, {154, 150, 140}, {12, 92, 148},
        {20, 128, 104}, {136, 46, 146}, {196, 114, 12}, {196, 36, 46},
        {24, 28, 32}, true,
    },
}};

constexpr std::array<const char*, 6> kPaletteNames{{
    "Mint CRT",
    "Amber CRT",
    "Arctic Blue",
    "Ultraviolet",
    "Win98 Teal",
    "Lab Paper",
}};

// 8 scientific 7-stop color ramps.
constexpr std::array<std::array<Rgb8, 7>, 8> kColorRamps{{
    // Thermal
    {{
        {10, 8, 28}, {68, 14, 96}, {148, 32, 98}, {214, 72, 46},
        {248, 146, 20}, {254, 214, 72}, {255, 252, 224},
    }},
    // RadarDbz
    {{
        {16, 48, 72}, {40, 180, 216}, {44, 206, 82}, {238, 224, 42},
        {248, 132, 22}, {224, 32, 40}, {232, 96, 248},
    }},
    // Hypsometric
    {{
        {28, 92, 62}, {64, 142, 74}, {142, 182, 86}, {212, 192, 114},
        {184, 126, 78}, {146, 108, 96}, {242, 244, 248},
    }},
    // Bathymetry
    {{
        {6, 14, 44}, {10, 34, 86}, {16, 68, 132}, {26, 112, 168},
        {54, 162, 196}, {118, 212, 216}, {198, 242, 234},
    }},
    // Viridis
    {{
        {68, 1, 84}, {71, 44, 122}, {59, 82, 139}, {44, 114, 142},
        {33, 145, 140}, {94, 201, 98}, {253, 231, 37},
    }},
    // Plasma
    {{
        {13, 8, 135}, {84, 2, 163}, {139, 10, 165}, {185, 50, 137},
        {219, 92, 104}, {244, 136, 73}, {240, 249, 33},
    }},
    // Ice
    {{
        {8, 22, 48}, {18, 54, 96}, {38, 102, 152}, {78, 154, 198},
        {138, 202, 228}, {204, 236, 248}, {246, 252, 255},
    }},
    // Anomaly
    {{
        {24, 68, 168}, {64, 132, 212}, {148, 196, 236}, {236, 238, 240},
        {244, 180, 138}, {222, 92, 68}, {158, 22, 34},
    }},
}};

// Built-in crisp 5x7 ASCII bitmap micro-font (0x20..0x7E, 95 glyphs, bit 4 = col 0).
constexpr std::array<std::array<std::uint8_t, 7>, 95> kFont5x7{{
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}, // 0x20 ' '
    {0x04, 0x04, 0x04, 0x04, 0x04, 0x00, 0x04}, // 0x21 '!'
    {0x0A, 0x0A, 0x00, 0x00, 0x00, 0x00, 0x00}, // 0x22 '"'
    {0x0A, 0x1F, 0x0A, 0x0A, 0x1F, 0x0A, 0x00}, // 0x23 '#'
    {0x04, 0x0F, 0x14, 0x0E, 0x05, 0x1E, 0x04}, // 0x24 '$'
    {0x18, 0x19, 0x02, 0x04, 0x08, 0x13, 0x03}, // 0x25 '%'
    {0x0C, 0x12, 0x14, 0x08, 0x15, 0x12, 0x0D}, // 0x26 '&'
    {0x04, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00}, // 0x27 '\''
    {0x02, 0x04, 0x08, 0x08, 0x08, 0x04, 0x02}, // 0x28 '('
    {0x08, 0x04, 0x02, 0x02, 0x02, 0x04, 0x08}, // 0x29 ')'
    {0x00, 0x04, 0x15, 0x0E, 0x15, 0x04, 0x00}, // 0x2A '*'
    {0x00, 0x04, 0x04, 0x1F, 0x04, 0x04, 0x00}, // 0x2B '+'
    {0x00, 0x00, 0x00, 0x00, 0x04, 0x04, 0x08}, // 0x2C ','
    {0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00}, // 0x2D '-'
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C}, // 0x2E '.'
    {0x01, 0x01, 0x02, 0x04, 0x08, 0x10, 0x10}, // 0x2F '/'
    {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E}, // 0x30 '0'
    {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E}, // 0x31 '1'
    {0x0E, 0x11, 0x01, 0x06, 0x08, 0x10, 0x1F}, // 0x32 '2'
    {0x0E, 0x11, 0x01, 0x06, 0x01, 0x11, 0x0E}, // 0x33 '3'
    {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02}, // 0x34 '4'
    {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E}, // 0x35 '5'
    {0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E}, // 0x36 '6'
    {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08}, // 0x37 '7'
    {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E}, // 0x38 '8'
    {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C}, // 0x39 '9'
    {0x00, 0x0C, 0x0C, 0x00, 0x0C, 0x0C, 0x00}, // 0x3A ':'
    {0x00, 0x04, 0x04, 0x00, 0x04, 0x04, 0x08}, // 0x3B ';'
    {0x02, 0x04, 0x08, 0x10, 0x08, 0x04, 0x02}, // 0x3C '<'
    {0x00, 0x00, 0x1F, 0x00, 0x1F, 0x00, 0x00}, // 0x3D '='
    {0x08, 0x04, 0x02, 0x01, 0x02, 0x04, 0x08}, // 0x3E '>'
    {0x0E, 0x11, 0x01, 0x02, 0x04, 0x00, 0x04}, // 0x3F '?'
    {0x0E, 0x11, 0x17, 0x15, 0x17, 0x10, 0x0E}, // 0x40 '@'
    {0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}, // 0x41 'A'
    {0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E}, // 0x42 'B'
    {0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E}, // 0x43 'C'
    {0x1C, 0x12, 0x11, 0x11, 0x11, 0x12, 0x1C}, // 0x44 'D'
    {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F}, // 0x45 'E'
    {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10}, // 0x46 'F'
    {0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F}, // 0x47 'G'
    {0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}, // 0x48 'H'
    {0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E}, // 0x49 'I'
    {0x07, 0x02, 0x02, 0x02, 0x12, 0x12, 0x0C}, // 0x4A 'J'
    {0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11}, // 0x4B 'K'
    {0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F}, // 0x4C 'L'
    {0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11}, // 0x4D 'M'
    {0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11}, // 0x4E 'N'
    {0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}, // 0x4F 'O'
    {0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10}, // 0x50 'P'
    {0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D}, // 0x51 'Q'
    {0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11}, // 0x52 'R'
    {0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E}, // 0x53 'S'
    {0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04}, // 0x54 'T'
    {0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}, // 0x55 'U'
    {0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04}, // 0x56 'V'
    {0x11, 0x11, 0x11, 0x15, 0x15, 0x1B, 0x11}, // 0x57 'W'
    {0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11}, // 0x58 'X'
    {0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04}, // 0x59 'Y'
    {0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F}, // 0x5A 'Z'
    {0x0E, 0x08, 0x08, 0x08, 0x08, 0x08, 0x0E}, // 0x5B '['
    {0x10, 0x10, 0x08, 0x04, 0x02, 0x01, 0x01}, // 0x5C '\\'
    {0x0E, 0x02, 0x02, 0x02, 0x02, 0x02, 0x0E}, // 0x5D ']'
    {0x04, 0x0A, 0x11, 0x00, 0x00, 0x00, 0x00}, // 0x5E '^'
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x1F}, // 0x5F '_'
    {0x08, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00}, // 0x60 '`'
    {0x00, 0x00, 0x0E, 0x01, 0x0F, 0x11, 0x0F}, // 0x61 'a'
    {0x10, 0x10, 0x1E, 0x11, 0x11, 0x11, 0x1E}, // 0x62 'b'
    {0x00, 0x00, 0x0E, 0x11, 0x10, 0x11, 0x0E}, // 0x63 'c'
    {0x01, 0x01, 0x0F, 0x11, 0x11, 0x11, 0x0F}, // 0x64 'd'
    {0x00, 0x00, 0x0E, 0x11, 0x1F, 0x10, 0x0E}, // 0x65 'e'
    {0x06, 0x09, 0x08, 0x1C, 0x08, 0x08, 0x08}, // 0x66 'f'
    {0x00, 0x00, 0x0F, 0x11, 0x0F, 0x01, 0x0E}, // 0x67 'g'
    {0x10, 0x10, 0x1E, 0x11, 0x11, 0x11, 0x11}, // 0x68 'h'
    {0x04, 0x00, 0x0C, 0x04, 0x04, 0x04, 0x0E}, // 0x69 'i'
    {0x02, 0x00, 0x06, 0x02, 0x02, 0x12, 0x0C}, // 0x6A 'j'
    {0x10, 0x10, 0x12, 0x14, 0x18, 0x14, 0x12}, // 0x6B 'k'
    {0x0C, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E}, // 0x6C 'l'
    {0x00, 0x00, 0x1A, 0x15, 0x15, 0x11, 0x11}, // 0x6D 'm'
    {0x00, 0x00, 0x1E, 0x11, 0x11, 0x11, 0x11}, // 0x6E 'n'
    {0x00, 0x00, 0x0E, 0x11, 0x11, 0x11, 0x0E}, // 0x6F 'o'
    {0x00, 0x00, 0x1E, 0x11, 0x1E, 0x10, 0x10}, // 0x70 'p'
    {0x00, 0x00, 0x0F, 0x11, 0x0F, 0x01, 0x01}, // 0x71 'q'
    {0x00, 0x00, 0x16, 0x19, 0x10, 0x10, 0x10}, // 0x72 'r'
    {0x00, 0x00, 0x0F, 0x10, 0x0E, 0x01, 0x1E}, // 0x73 's'
    {0x08, 0x08, 0x1E, 0x08, 0x08, 0x09, 0x06}, // 0x74 't'
    {0x00, 0x00, 0x11, 0x11, 0x11, 0x13, 0x0D}, // 0x75 'u'
    {0x00, 0x00, 0x11, 0x11, 0x11, 0x0A, 0x04}, // 0x76 'v'
    {0x00, 0x00, 0x11, 0x11, 0x15, 0x15, 0x0A}, // 0x77 'w'
    {0x00, 0x00, 0x11, 0x0A, 0x04, 0x0A, 0x11}, // 0x78 'x'
    {0x00, 0x00, 0x11, 0x11, 0x0F, 0x01, 0x0E}, // 0x79 'y'
    {0x00, 0x00, 0x1F, 0x02, 0x04, 0x08, 0x1F}, // 0x7A 'z'
    {0x06, 0x08, 0x08, 0x10, 0x08, 0x08, 0x06}, // 0x7B '{'
    {0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04}, // 0x7C '|'
    {0x0C, 0x02, 0x02, 0x01, 0x02, 0x02, 0x0C}, // 0x7D '}'
    {0x00, 0x08, 0x15, 0x02, 0x00, 0x00, 0x00}, // 0x7E '~'
}};

std::uint32_t alphaToU8(float alpha) noexcept {
    if (!std::isfinite(alpha) || alpha <= 0.0f) return 0u;
    return static_cast<std::uint32_t>(std::clamp(alpha, 0.0f, 1.0f) * 256.0f);
}

void blendPxMode(std::uint8_t* px, Rgb8 rgb, std::uint32_t alpha256, bool additive) noexcept {
    if (additive) {
        simd::blendPxLaser(px, rgb, alpha256);
    } else {
        simd::blendPxOver(px, rgb, alpha256);
    }
}

struct Pt2 {
    float x{};
    float y{};
};

struct Pt3 {
    float x{};
    float y{};
    float z{};
};

bool isFinitePt2(Pt2 p) noexcept {
    return std::isfinite(p.x) && std::isfinite(p.y);
}

bool validArcParams(const HoloFb& fb, Pt2 c, float rIn, float rOut,
                    float span, float alpha) noexcept {
    if (fb.empty() || !isFinitePt2(c)) return false;
    return span > 1e-4f && rOut > rIn && alpha > 0.005f;
}

void stampBlipDiamond(HoloFb& fb, int icx, int icy, Rgb8 rgb, Rgb8 core, int radius) noexcept {
    const int iw = static_cast<int>(fb.width());
    const int ih = static_cast<int>(fb.height());
    for (int dy = -radius; dy <= radius; ++dy) {
        const int y = icy + dy;
        if (y < 0 || y >= ih) continue;
        const int span = radius - std::abs(dy);
        for (int dx = -span; dx <= span; ++dx) {
            const int x = icx + dx;
            if (x < 0 || x >= iw) continue;
            const Rgb8 col = (std::abs(dx) + std::abs(dy) <= 1) ? core : rgb;
            fb.setPx(static_cast<unsigned>(x), static_cast<unsigned>(y),
                     col.r, col.g, col.b, 255u);
        }
    }
}

void stampBlipGlints(HoloFb& fb, int icx, int icy, Rgb8 rgb, int radius) noexcept {
    const int iw = static_cast<int>(fb.width());
    const int ih = static_cast<int>(fb.height());
    if (icy < 0 || icy >= ih) return;
    for (const int s : {-1, 1}) {
        const int gx = icx + s * (radius + 1);
        if (gx >= 0 && gx < iw) {
            fb.blendAdd(static_cast<unsigned>(gx), static_cast<unsigned>(icy), rgb, 0.55f);
        }
    }
}

void drawVerticalGrid(HoloFb& fb, int x0, int w, int cols,
                      int cx0, int cx1, int cy0, int cy1,
                      Rgb8 rgb, std::uint32_t alpha256) noexcept {
    for (int c = 1; c < cols; ++c) {
        const int x = x0 + (w * c) / cols;
        if (x < cx0 || x >= cx1) continue;
        for (int y = cy0; y < cy1; ++y) {
            fb.blendOverU8(static_cast<unsigned>(x), static_cast<unsigned>(y), rgb, alpha256);
        }
    }
}

void drawHorizontalGrid(HoloFb& fb, int y0, int h, int rows,
                        int cx0, int cx1, int cy0, int cy1,
                        Rgb8 rgb, std::uint32_t alpha256) noexcept {
    for (int r = 1; r < rows; ++r) {
        const int y = y0 + (h * r) / rows;
        if (y < cy0 || y >= cy1) continue;
        fb.blendSpanOver(static_cast<unsigned>(y), static_cast<unsigned>(cx0),
                         static_cast<unsigned>(cx1), rgb, alpha256);
    }
}

struct LineBox {
    unsigned x0{};
    unsigned x1{};
    unsigned y0{};
    unsigned y1{};
    bool valid{false};
};

unsigned clampFloorU(float v, unsigned limit) noexcept {
    const float f = std::floor(v);
    if (!std::isfinite(f) || f <= 0.0f) return 0u;
    const float lim = static_cast<float>(limit);
    return f >= lim ? limit : static_cast<unsigned>(f);
}

unsigned clampCeilU(float v, unsigned limit) noexcept {
    const float f = std::ceil(v);
    if (!std::isfinite(f) || f <= 0.0f) return 0u;
    const float lim = static_cast<float>(limit);
    return f >= lim ? limit : static_cast<unsigned>(f);
}

LineBox computeLineBounds(Pt2 a, Pt2 b, float pad, unsigned w, unsigned h) noexcept {
    const float fx0 = std::floor(std::min(a.x, b.x) - pad);
    const float fx1 = std::ceil(std::max(a.x, b.x) + pad);
    const float fy0 = std::floor(std::min(a.y, b.y) - pad);
    const float fy1 = std::ceil(std::max(a.y, b.y) + pad);
    if (fx1 <= 0.0f || fy1 <= 0.0f || fx0 >= static_cast<float>(w) ||
        fy0 >= static_cast<float>(h)) {
        return {};
    }
    const unsigned x0 = clampFloorU(fx0, w);
    const unsigned x1 = clampCeilU(fx1, w);
    const unsigned y0 = clampFloorU(fy0, h);
    const unsigned y1 = clampCeilU(fy1, h);
    return {x0, x1, y0, y1, x0 < x1 && y0 < y1};
}

float glowExtent(float core, float invGr, float scale) noexcept {
    const float edge = core + 0.9f;
    if (invGr <= 0.0f || 0.22f * scale < 1.0f) return edge;
    const float u = 1.0f - 1.0f / std::sqrt(0.22f * scale);
    const float radius = std::max(core + u / invGr, edge);
    if (simd::strokeWeightFast(radius, core, invGr) * scale >= 1.0f) {
        return std::max(std::nextafter(core + (u + 4.0f * 1.1920929e-7f) / invGr,
                                       std::numeric_limits<float>::infinity()),
                        edge);
    }
    return std::nextafter(radius, std::numeric_limits<float>::infinity());
}

struct LineBand {
    Pt2 a{};
    Pt2 b{};
    Pt2 dxy{};
    Pt2 n{};
    float invLen2{};
    int reach{};
    float pad{};
    float hw{};
    float invGr{};
    float scale{};
    float cutoff{};

    static LineBand build(Pt2 a, Pt2 b, float len2, float hw, float gr, float alpha) noexcept {
        const Pt2 dxy{b.x - a.x, b.y - a.y};
        const float invLen = 1.0f / std::sqrt(len2);
        const Pt2 n{-dxy.y * invLen, dxy.x * invLen};
        const float invGr = gr > 0.1f ? 1.0f / gr : 0.0f;
        const float scale = std::clamp(alpha, 0.0f, 1.0f) * 256.0f;
        const float cutoff = glowExtent(hw, invGr, scale);
        const float pad = std::ceil(hw + gr + 1.0f);
        const float maxN = std::max(std::abs(n.x), std::abs(n.y));
        const int reach = static_cast<int>(std::ceil(cutoff / std::max(maxN, 0.25f)));
        return {a, b, dxy, n, 1.0f / len2, reach, pad, hw, invGr, scale, cutoff};
    }

    std::uint32_t coverage(float d) const noexcept {
        if (d >= cutoff) return 0u;
        const float w = simd::strokeWeightFast(d, hw, invGr) * scale;
        return std::min(static_cast<std::uint32_t>(w > 0.0f ? w : 0.0f), 256u);
    }

    std::uint32_t weight(Pt2 p, float perpDist) const noexcept {
        if (perpDist >= cutoff + 1e-3f) return 0u;
        const float t = ((p.x - a.x) * dxy.x + (p.y - a.y) * dxy.y) * invLen2;
        if (t >= 0.0f && t <= 1.0f) {
            return coverage(perpDist);
        }
        const float tc = std::clamp(t, 0.0f, 1.0f);
        const float ex = p.x - (a.x + dxy.x * tc);
        const float ey = p.y - (a.y + dxy.y * tc);
        const float d2 = ex * ex + ey * ey;
        return d2 >= cutoff * cutoff ? 0u : coverage(std::sqrt(d2));
    }
};

void drawHairlineX(std::uint8_t* rgba, unsigned w, unsigned h,
                   Pt2 a, Pt2 b, Rgb8 rgb, std::uint32_t aBase, bool additive) noexcept {
    if (a.x > b.x) std::swap(a, b);
    const float slope = (b.y - a.y) / std::max(b.x - a.x, 1e-5f);
    const int xs = std::max(static_cast<int>(std::floor(a.x)), 0);
    const int xe = std::min(static_cast<int>(std::ceil(b.x)), static_cast<int>(w) - 1);
    const int ih = static_cast<int>(h);
    for (int x = xs; x <= xe; ++x) {
        const float y = a.y + (static_cast<float>(x) + 0.5f - a.x) * slope - 0.5f;
        const int yi = static_cast<int>(std::floor(y));
        const auto frac = static_cast<std::uint32_t>((y - static_cast<float>(yi)) * 256.0f);
        if (yi >= 0 && yi < ih) {
            blendPxMode(rgba + (static_cast<std::size_t>(yi) * w + static_cast<std::size_t>(x)) * 4u,
                        rgb, ((256u - frac) * aBase) >> 8u, additive);
        }
        if (yi + 1 >= 0 && yi + 1 < ih) {
            blendPxMode(
                rgba + (static_cast<std::size_t>(yi + 1) * w + static_cast<std::size_t>(x)) * 4u,
                rgb, (frac * aBase) >> 8u, additive);
        }
    }
}

void drawHairlineY(std::uint8_t* rgba, unsigned w, unsigned h,
                   Pt2 a, Pt2 b, Rgb8 rgb, std::uint32_t aBase, bool additive) noexcept {
    if (a.y > b.y) std::swap(a, b);
    const float slope = (b.x - a.x) / std::max(b.y - a.y, 1e-5f);
    const int ys = std::max(static_cast<int>(std::floor(a.y)), 0);
    const int ye = std::min(static_cast<int>(std::ceil(b.y)), static_cast<int>(h) - 1);
    const int iw = static_cast<int>(w);
    for (int y = ys; y <= ye; ++y) {
        const float x = a.x + (static_cast<float>(y) + 0.5f - a.y) * slope - 0.5f;
        const int xi = static_cast<int>(std::floor(x));
        const auto frac = static_cast<std::uint32_t>((x - static_cast<float>(xi)) * 256.0f);
        std::uint8_t* row = rgba + static_cast<std::size_t>(y) * w * 4u;
        if (xi >= 0 && xi < iw) {
            blendPxMode(row + static_cast<std::size_t>(xi) * 4u,
                        rgb, ((256u - frac) * aBase) >> 8u, additive);
        }
        if (xi + 1 >= 0 && xi + 1 < iw) {
            blendPxMode(row + static_cast<std::size_t>(xi + 1) * 4u,
                        rgb, (frac * aBase) >> 8u, additive);
        }
    }
}

void drawLineBandX(std::uint8_t* rgba, unsigned w, unsigned h,
                   const LineBand& band, Rgb8 rgb, bool additive) noexcept {
    Pt2 p0 = band.a;
    Pt2 p1 = band.b;
    if (p0.x > p1.x) std::swap(p0, p1);
    const float slope = (p1.y - p0.y) / std::max(p1.x - p0.x, 1e-5f);
    const int xs = std::max(static_cast<int>(std::floor(p0.x - band.pad)), 0);
    const int xe = std::min(static_cast<int>(std::ceil(p1.x + band.pad)), static_cast<int>(w) - 1);
    const int limH = static_cast<int>(h) - 1;
    for (int x = xs; x <= xe; ++x) {
        const float fx = static_cast<float>(x) + 0.5f;
        const float clampedX = std::clamp(fx, p0.x, p1.x);
        const int yc = static_cast<int>(std::floor(p0.y + (clampedX - p0.x) * slope));
        const int y0 = std::max(yc - band.reach, 0);
        const int y1 = std::min(yc + band.reach, limH);
        float d = (fx - band.a.x) * band.n.x + (static_cast<float>(y0) + 0.5f - band.a.y) * band.n.y;
        for (int y = y0; y <= y1; ++y) {
            const std::uint32_t gain = band.weight({fx, static_cast<float>(y) + 0.5f}, std::abs(d));
            if (gain > 0u) {
                blendPxMode(
                    rgba + (static_cast<std::size_t>(y) * w + static_cast<std::size_t>(x)) * 4u,
                    rgb, gain, additive);
            }
            d += band.n.y;
        }
    }
}

void drawLineBandY(std::uint8_t* rgba, unsigned w, unsigned h,
                   const LineBand& band, Rgb8 rgb, bool additive) noexcept {
    Pt2 p0 = band.a;
    Pt2 p1 = band.b;
    if (p0.y > p1.y) std::swap(p0, p1);
    const float slope = (p1.x - p0.x) / std::max(p1.y - p0.y, 1e-5f);
    const int ys = std::max(static_cast<int>(std::floor(p0.y - band.pad)), 0);
    const int ye = std::min(static_cast<int>(std::ceil(p1.y + band.pad)), static_cast<int>(h) - 1);
    const int limW = static_cast<int>(w) - 1;
    for (int y = ys; y <= ye; ++y) {
        const float fy = static_cast<float>(y) + 0.5f;
        const float clampedY = std::clamp(fy, p0.y, p1.y);
        const int xc = static_cast<int>(std::floor(p0.x + (clampedY - p0.y) * slope));
        const int x0 = std::max(xc - band.reach, 0);
        const int x1 = std::min(xc + band.reach, limW);
        float d = (static_cast<float>(x0) + 0.5f - band.a.x) * band.n.x + (fy - band.a.y) * band.n.y;
        std::uint8_t* row = rgba + static_cast<std::size_t>(y) * w * 4u;
        for (int x = x0; x <= x1; ++x) {
            const std::uint32_t gain = band.weight({static_cast<float>(x) + 0.5f, fy}, std::abs(d));
            if (gain > 0u) {
                blendPxMode(row + static_cast<std::size_t>(x) * 4u, rgb, gain, additive);
            }
            d += band.n.x;
        }
    }
}

void dispatchLineHairline(std::uint8_t* rgba, unsigned w, unsigned h,
                          Pt2 a, Pt2 b, Rgb8 rgb, std::uint32_t aBase, bool additive) noexcept {
    if (std::abs(b.x - a.x) >= std::abs(b.y - a.y)) {
        drawHairlineX(rgba, w, h, a, b, rgb, aBase, additive);
    } else {
        drawHairlineY(rgba, w, h, a, b, rgb, aBase, additive);
    }
}

void dispatchLineBand(std::uint8_t* rgba, unsigned w, unsigned h,
                      const LineBand& band, Rgb8 rgb, bool additive) noexcept {
    if (std::abs(band.dxy.x) >= std::abs(band.dxy.y)) {
        drawLineBandX(rgba, w, h, band, rgb, additive);
    } else {
        drawLineBandY(rgba, w, h, band, rgb, additive);
    }
}

void drawLineSmallBox(std::uint8_t* rgba, unsigned w, const LineBox& box,
                      Pt2 a, Pt2 b, float len2, Rgb8 rgb,
                      float hw, float gr, float alpha, bool additive) noexcept {
    const float invLen2 = 1.0f / len2;
    const float dx = b.x - a.x;
    const float dy = b.y - a.y;
    const float invGr = gr > 0.1f ? 1.0f / gr : 0.0f;
    const float maxD = hw + gr + 1.0f;
    const float maxD2 = maxD * maxD;
    const float scale = std::clamp(alpha, 0.0f, 1.0f) * 256.0f;
    for (unsigned y = box.y0; y < box.y1; ++y) {
        const float py = static_cast<float>(y) + 0.5f;
        std::uint8_t* row = rgba + static_cast<std::size_t>(y) * w * 4u;
        for (unsigned x = box.x0; x < box.x1; ++x) {
            const float px = static_cast<float>(x) + 0.5f;
            const float t = std::clamp(((px - a.x) * dx + (py - a.y) * dy) * invLen2, 0.0f, 1.0f);
            const float ex = px - (a.x + dx * t);
            const float ey = py - (a.y + dy * t);
            const float d2 = ex * ex + ey * ey;
            if (d2 < maxD2) {
                const float wVal = simd::strokeWeightFast(std::sqrt(d2), hw, invGr) * scale;
                blendPxMode(row + static_cast<std::size_t>(x) * 4u,
                            rgb, std::min(static_cast<std::uint32_t>(wVal), 256u), additive);
            }
        }
    }
}

struct LineZParams {
    Pt2 n{};
    int reach{};
    Rgb8 rgb{};
    float hw{};
    float aFront{};
    float aBack{};
    float zBias{};
};

void drawLineAAZX(HoloFb& fb, Pt3 a, Pt3 b, const LineZParams& p) noexcept {
    if (a.x > b.x) std::swap(a, b);
    const float invDx = 1.0f / std::max(b.x - a.x, 1e-5f);
    const float slope = (b.y - a.y) * invDx;
    const float dzDx = (b.z - a.z) * invDx;
    const int xs = std::max(static_cast<int>(std::floor(a.x - 1.0f)), 0);
    const int xe = std::min(static_cast<int>(std::ceil(b.x + 1.0f)),
                            static_cast<int>(fb.width()) - 1);
    const int limH = static_cast<int>(fb.height()) - 1;
    const float maxD = p.hw + 0.645f;
    for (int x = xs; x <= xe; ++x) {
        const float fx = static_cast<float>(x) + 0.5f;
        const float dt = std::clamp(fx - a.x, 0.0f, b.x - a.x);
        const float z = a.z + dt * dzDx + p.zBias;
        const int yc = static_cast<int>(std::floor(a.y + (fx - a.x) * slope));
        const int y0 = std::max(yc - p.reach, 0);
        const int y1 = std::min(yc + p.reach, limH);
        float d = (fx - a.x) * p.n.x + (static_cast<float>(y0) + 0.5f - a.y) * p.n.y;
        for (int y = y0; y <= y1; ++y) {
            const float ad = std::abs(d);
            if (ad < maxD) {
                const float cov = std::min(p.hw + 0.65f - ad, 1.0f);
                const float gain = z >= fb.zAt(static_cast<unsigned>(x), static_cast<unsigned>(y))
                                       ? p.aFront
                                       : p.aBack;
                fb.blendOverU8(static_cast<unsigned>(x), static_cast<unsigned>(y),
                               p.rgb, static_cast<std::uint32_t>(cov * gain));
            }
            d += p.n.y;
        }
    }
}

void drawLineAAZY(HoloFb& fb, Pt3 a, Pt3 b, const LineZParams& p) noexcept {
    if (a.y > b.y) std::swap(a, b);
    const float invDy = 1.0f / std::max(b.y - a.y, 1e-5f);
    const float slope = (b.x - a.x) * invDy;
    const float dzDy = (b.z - a.z) * invDy;
    const int ys = std::max(static_cast<int>(std::floor(a.y - 1.0f)), 0);
    const int ye = std::min(static_cast<int>(std::ceil(b.y + 1.0f)),
                            static_cast<int>(fb.height()) - 1);
    const int limW = static_cast<int>(fb.width()) - 1;
    const float maxD = p.hw + 0.645f;
    for (int y = ys; y <= ye; ++y) {
        const float fy = static_cast<float>(y) + 0.5f;
        const float dt = std::clamp(fy - a.y, 0.0f, b.y - a.y);
        const float z = a.z + dt * dzDy + p.zBias;
        const int xc = static_cast<int>(std::floor(a.x + (fy - a.y) * slope));
        const int x0 = std::max(xc - p.reach, 0);
        const int x1 = std::min(xc + p.reach, limW);
        float d = (static_cast<float>(x0) + 0.5f - a.x) * p.n.x + (fy - a.y) * p.n.y;
        for (int x = x0; x <= x1; ++x) {
            const float ad = std::abs(d);
            if (ad < maxD) {
                const float cov = std::min(p.hw + 0.65f - ad, 1.0f);
                const float gain = z >= fb.zAt(static_cast<unsigned>(x), static_cast<unsigned>(y))
                                       ? p.aFront
                                       : p.aBack;
                fb.blendOverU8(static_cast<unsigned>(x), static_cast<unsigned>(y),
                               p.rgb, static_cast<std::uint32_t>(cov * gain));
            }
            d += p.n.x;
        }
    }
}

void drawRingSpan(std::uint8_t* rgba, unsigned w, unsigned y, unsigned x0, unsigned x1,
                  float cx, float dy2, float radius, Rgb8 rgb, float hw,
                  float invGr, float aScale, bool additive) noexcept {
    if (x0 >= x1) return;
    std::uint8_t* row = rgba + static_cast<std::size_t>(y) * w * 4u;
    for (unsigned x = x0; x < x1; ++x) {
        const float dx = static_cast<float>(x) + 0.5f - cx;
        const float dist = std::abs(std::sqrt(dx * dx + dy2) - radius);
        const float wVal = simd::strokeWeightFast(dist, hw, invGr) * aScale;
        blendPxMode(row + static_cast<std::size_t>(x) * 4u,
                    rgb, static_cast<std::uint32_t>(wVal), additive);
    }
}

void drawRingRow(std::uint8_t* rgba, unsigned w, unsigned y, float cx, float dy2,
                 float rOut2, float rIn2, float radius, Rgb8 rgb, float hw,
                 float invGr, float aScale, bool additive) noexcept {
    if (dy2 >= rOut2) return;
    const float ox = std::sqrt(rOut2 - dy2);
    const unsigned lx0 = clampFloorU(cx - ox, w);
    const unsigned rx1 = clampCeilU(cx + ox, w);
    if (lx0 >= rx1) return;
    if (dy2 < rIn2) {
        const float ix = std::sqrt(rIn2 - dy2);
        const unsigned lx1 = std::clamp(clampCeilU(cx - ix, w), lx0, rx1);
        const unsigned rx0 = std::clamp(clampFloorU(cx + ix, w), lx1, rx1);
        drawRingSpan(rgba, w, y, lx0, lx1, cx, dy2, radius, rgb, hw, invGr, aScale, additive);
        drawRingSpan(rgba, w, y, rx0, rx1, cx, dy2, radius, rgb, hw, invGr, aScale, additive);
    } else {
        drawRingSpan(rgba, w, y, lx0, rx1, cx, dy2, radius, rgb, hw, invGr, aScale, additive);
    }
}

void drawDiscRimSpan(std::uint8_t* rgba, unsigned w, unsigned y, unsigned x0, unsigned x1,
                     float cx, float dy2, float radius, Rgb8 rgb, float aScale) noexcept {
    if (x0 >= x1) return;
    std::uint8_t* row = rgba + static_cast<std::size_t>(y) * w * 4u;
    for (unsigned x = x0; x < x1; ++x) {
        const float dx = static_cast<float>(x) + 0.5f - cx;
        const float cov = std::clamp(radius + 0.5f - std::sqrt(dx * dx + dy2), 0.0f, 1.0f);
        if (cov > 0.0f) {
            simd::blendPxOver(row + static_cast<std::size_t>(x) * 4u,
                              rgb, static_cast<std::uint32_t>(cov * aScale));
        }
    }
}

void drawDiscRow(HoloFb& fb, std::uint8_t* rgba, unsigned w, unsigned y, float cx, float dy2,
                 float rOut2, float rIn2, float radius, Rgb8 rgb,
                 float aScale, std::uint32_t aFull) noexcept {
    if (dy2 >= rOut2) return;
    const float ox = std::sqrt(rOut2 - dy2);
    const unsigned lx0 = clampFloorU(cx - ox, w);
    const unsigned rx1 = clampCeilU(cx + ox, w);
    if (lx0 >= rx1) return;
    if (dy2 < rIn2) {
        const float ix = std::sqrt(rIn2 - dy2);
        const unsigned ix0 = std::clamp(clampCeilU(cx - ix, w), lx0, rx1);
        const unsigned ix1 = std::clamp(clampFloorU(cx + ix, w), ix0, rx1);
        drawDiscRimSpan(rgba, w, y, lx0, ix0, cx, dy2, radius, rgb, aScale);
        fb.blendSpanOver(y, ix0, ix1, rgb, aFull);
        drawDiscRimSpan(rgba, w, y, ix1, rx1, cx, dy2, radius, rgb, aScale);
    } else {
        drawDiscRimSpan(rgba, w, y, lx0, rx1, cx, dy2, radius, rgb, aScale);
    }
}

float wrapTau(float rad) noexcept {
    float r = std::fmod(rad, kTau);
    return r < 0.0f ? r + kTau : r;
}

float arcCoverage(float dist, float rIn, float rOut, float rel, float span, float pad) noexcept {
    const float aaR = std::min(std::clamp(dist - rIn + 0.5f, 0.0f, 1.0f),
                               std::clamp(rOut - dist + 0.5f, 0.0f, 1.0f));
    if (span > kTau - 0.02f) return aaR;
    const float aaA = std::min(std::clamp((rel - pad) * dist + 0.5f, 0.0f, 1.0f),
                               std::clamp((span - pad - rel) * dist + 0.5f, 0.0f, 1.0f));
    return aaR * aaA;
}

float arcShade(float dx, float dy, float rIn, float rOut,
               float a0, float span, float pad) noexcept {
    const float dist = std::hypot(dx, dy);
    if (dist < rIn - 1.2f || dist > rOut + 1.2f) return 0.0f;
    const float rel = wrapTau(std::atan2(dy, dx) - a0);
    const float cov = arcCoverage(dist, rIn, rOut, rel, span, pad);
    if (cov <= 0.01f) return 0.0f;
    const float t = std::clamp((dist - rIn) / (rOut - rIn), 0.0f, 1.0f);
    const float rim = t > 0.90f ? 1.0f : (0.64f + 0.32f * t);
    return cov * rim;
}

float edgeX(Pt2 a, Pt2 b, float y) noexcept {
    const float dy = b.y - a.y;
    if (std::abs(dy) < 1e-4f) return a.x;
    return a.x + (b.x - a.x) * std::clamp((y - a.y) / dy, 0.0f, 1.0f);
}

void sortTriVerts(std::array<Pt2, 3>& v) noexcept {
    if (v[0].y > v[1].y) std::swap(v[0], v[1]);
    if (v[1].y > v[2].y) std::swap(v[1], v[2]);
    if (v[0].y > v[1].y) std::swap(v[0], v[1]);
}

void fillTriRows(HoloFb& fb, Pt2 a, Pt2 b, Pt2 c, Rgb8 rgb,
                 std::uint32_t alpha256, unsigned yStep) noexcept {
    if (alpha256 == 0u || fb.empty()) return;
    std::array<Pt2, 3> v{a, b, c};
    sortTriVerts(v);
    if (v[2].y - v[0].y < 0.25f) return;
    const int y0 = std::max(static_cast<int>(std::ceil(v[0].y)), 0);
    const int y1 = std::min(static_cast<int>(std::floor(v[2].y)), static_cast<int>(fb.height()) - 1);
    if (y0 > y1) return;
    unsigned yStart = static_cast<unsigned>(y0);
    if (yStep == 2u && (yStart & 1u) != 0u) ++yStart;
    const auto yEnd = static_cast<unsigned>(y1);
    const std::uint32_t al = std::min(alpha256, 256u);
    for (unsigned y = yStart; y <= yEnd; y += yStep) {
        const float yf = static_cast<float>(y) + 0.5f;
        const float xLong = edgeX(v[0], v[2], yf);
        const float xShort = yf < v[1].y ? edgeX(v[0], v[1], yf) : edgeX(v[1], v[2], yf);
        const float loF = std::min(xLong, xShort);
        const float hiF = std::max(xLong, xShort);
        const int x0 = std::max(static_cast<int>(std::ceil(loF)), 0);
        const int x1 = std::clamp(static_cast<int>(std::floor(hiF)) + 1, 0,
                                  static_cast<int>(fb.width()));
        if (x0 < x1) {
            fb.blendSpanOver(y, static_cast<unsigned>(x0), static_cast<unsigned>(x1), rgb, al);
        }
    }
}

void fillCurveSegment(HoloFb& fb, Pt2 p0, Pt2 p1, float baseY,
                      Rgb8 rgb, float topAlpha, float bottomAlpha) noexcept {
    if (p0.x > p1.x) std::swap(p0, p1);
    const float spanX = p1.x - p0.x;
    if (spanX < 1e-4f) return;
    const float maxY = static_cast<float>(fb.height() - 1u);
    const float base = std::clamp(baseY, 0.0f, maxY);
    const int x0 = std::max(static_cast<int>(std::ceil(p0.x)), 0);
    const int x1 = std::min(static_cast<int>(std::ceil(p1.x)), static_cast<int>(fb.width()));
    const float invSpan = 1.0f / spanX;
    for (int x = x0; x < x1; ++x) {
        const float t = std::clamp((static_cast<float>(x) + 0.5f - p0.x) * invSpan, 0.0f, 1.0f);
        const float cy = std::clamp(p0.y + (p1.y - p0.y) * t, 0.0f, maxY);
        const auto lo = static_cast<unsigned>(std::ceil(std::min(cy, base)));
        const auto hi = std::min(static_cast<unsigned>(std::floor(std::max(cy, base))),
                                 fb.height() - 1u);
        const float invH = 1.0f / std::max(std::abs(base - cy), 1.0f);
        for (unsigned y = lo; y <= hi; ++y) {
            const float f = std::clamp(std::abs(static_cast<float>(y) - cy) * invH, 0.0f, 1.0f);
            const float alpha = topAlpha + (bottomAlpha - topAlpha) * f;
            fb.blendOver(static_cast<unsigned>(x), y, rgb, alpha);
        }
    }
}

const std::array<std::uint8_t, 7>& glyphRows(char ch) noexcept {
    const auto code = static_cast<unsigned char>(ch);
    if (code >= 0x20u && code <= 0x7Eu) {
        return kFont5x7[code - 0x20u];
    }
    return kFont5x7['?' - 0x20u];
}

void stampGlyph(HoloFb& fb, int originX, int originY, char ch,
                Rgb8 rgb, std::uint32_t alpha256, int scale) noexcept {
    const auto& rows = glyphRows(ch);
    const int iw = static_cast<int>(fb.width());
    const int ih = static_cast<int>(fb.height());
    for (int r = 0; r < 7; ++r) {
        const std::uint8_t bits = rows[static_cast<std::size_t>(r)];
        if (bits == 0u) continue;
        const int py0 = originY + r * scale;
        const int py1 = std::min(py0 + scale, ih);
        if (py1 <= 0 || py0 >= ih) continue;
        for (int c = 0; c < 5; ++c) {
            if ((bits & (1u << (4 - c))) == 0u) continue;
            const int px0 = std::max(originX + c * scale, 0);
            const int px1 = std::min(originX + (c + 1) * scale, iw);
            if (px0 >= px1) continue;
            for (int py = std::max(py0, 0); py < py1; ++py) {
                fb.blendSpanOver(static_cast<unsigned>(py), static_cast<unsigned>(px0),
                                 static_cast<unsigned>(px1), rgb, alpha256);
            }
        }
    }
}

} // namespace

HoloPalette holoPalette(PalettePreset preset) noexcept {
    const auto idx = static_cast<std::size_t>(preset);
    return idx < kPalettes.size() ? kPalettes[idx] : kPalettes[0];
}

const char* palettePresetName(PalettePreset preset) noexcept {
    const auto idx = static_cast<std::size_t>(preset);
    return idx < kPaletteNames.size() ? kPaletteNames[idx] : kPaletteNames[0];
}

Rgb8 lerpRgb(Rgb8 a, Rgb8 b, float t) noexcept {
    const float f = std::isfinite(t) ? std::clamp(t, 0.0f, 1.0f) : 0.0f;
    const auto mix = [f](std::uint8_t u, std::uint8_t v) noexcept -> std::uint8_t {
        const float val = static_cast<float>(u) + (static_cast<float>(v) - static_cast<float>(u)) * f;
        return static_cast<std::uint8_t>(std::clamp(std::lround(val), 0l, 255l));
    };
    return {mix(a.r, b.r), mix(a.g, b.g), mix(a.b, b.b)};
}

Rgb8 scaleRgb(Rgb8 c, float factor) noexcept {
    if (!std::isfinite(factor) || factor <= 0.0f) return {0, 0, 0};
    const auto mul = [factor](std::uint8_t u) noexcept -> std::uint8_t {
        const float val = std::clamp(static_cast<float>(u) * factor, 0.0f, 255.0f);
        return static_cast<std::uint8_t>(std::lround(val));
    };
    return {mul(c.r), mul(c.g), mul(c.b)};
}

Rgb8 sampleRamp(ColorRamp ramp, float t) noexcept {
    const auto idx = static_cast<std::size_t>(ramp);
    const auto& stops = idx < kColorRamps.size() ? kColorRamps[idx] : kColorRamps[0];
    const float u = std::isfinite(t) ? std::clamp(t, 0.0f, 1.0f) : 0.0f;
    const float scaled = u * static_cast<float>(stops.size() - 1u);
    const auto seg = std::min(static_cast<std::size_t>(scaled), stops.size() - 2u);
    const float frac = scaled - static_cast<float>(seg);
    return lerpRgb(stops[seg], stops[seg + 1u], frac);
}

float bayer4(unsigned x, unsigned y) noexcept {
    static constexpr std::array<std::uint8_t, 16> kMatrix{{
        0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5,
    }};
    return (static_cast<float>(kMatrix[((y & 3u) << 2u) | (x & 3u)]) + 0.5f) * (1.0f / 16.0f);
}

std::uint64_t fnv1a64(std::span<const std::uint64_t> parts) noexcept {
    std::uint64_t hash = 0xcbf29ce484222325ull;
    for (const std::uint64_t part : parts) {
        hash = (hash ^ part) * 0x00000100000001b3ull;
    }
    return hash == 0ull ? 1ull : hash;
}

void HoloFb::resizeNoClear(unsigned w, unsigned h) {
    width_ = std::min(w, kMaxWidth);
    height_ = std::min(h, kMaxHeight);
    zUsed_ = false;
    const std::size_t bytes = static_cast<std::size_t>(width_) * height_ * 4u;
    if (rgba_.size() != bytes) {
        rgba_.resize(bytes, 255u);
    }
}

void HoloFb::resizeClear(unsigned w, unsigned h) {
    width_ = std::min(w, kMaxWidth);
    height_ = std::min(h, kMaxHeight);
    zUsed_ = false;
    const std::size_t bytes = static_cast<std::size_t>(width_) * height_ * 4u;
    rgba_.assign(bytes, 0u);
}

void HoloFb::resizeFillBg(unsigned w, unsigned h, Rgb8 bg) {
    resizeNoClear(w, h);
    fillBg(bg);
}

void HoloFb::fillBg(Rgb8 bg) {
    if (empty()) return;
    simd::activeOps().fillRgba(rgba_.data(), static_cast<std::size_t>(width_) * height_, bg, 255u);
}

void HoloFb::clearZBuf(bool halfRes) {
    zUsed_ = true;
    zHalfRes_ = halfRes;
    zWidth_ = halfRes ? (width_ + 1u) / 2u : width_;
    zHeight_ = halfRes ? (height_ + 1u) / 2u : height_;
    const std::size_t count = static_cast<std::size_t>(zWidth_) * zHeight_;
    zbuf_.assign(count, -std::numeric_limits<float>::infinity());
}

float HoloFb::zAt(unsigned x, unsigned y) const noexcept {
    if (!zUsed_ || x >= width_ || y >= height_) {
        return -std::numeric_limits<float>::infinity();
    }
    const unsigned zx = zHalfRes_ ? (x >> 1u) : x;
    const unsigned zy = zHalfRes_ ? (y >> 1u) : y;
    if (zx >= zWidth_ || zy >= zHeight_) {
        return -std::numeric_limits<float>::infinity();
    }
    return zbuf_[static_cast<std::size_t>(zy) * zWidth_ + zx];
}

bool HoloFb::zUpdate(unsigned x, unsigned y, float z) noexcept {
    if (!zUsed_ || x >= width_ || y >= height_) return false;
    const unsigned zx = zHalfRes_ ? (x >> 1u) : x;
    const unsigned zy = zHalfRes_ ? (y >> 1u) : y;
    if (zx >= zWidth_ || zy >= zHeight_) return false;
    float& slot = zbuf_[static_cast<std::size_t>(zy) * zWidth_ + zx];
    if (z > slot) {
        slot = z;
        return true;
    }
    return false;
}

void HoloFb::setPx(unsigned x, unsigned y, std::uint8_t r, std::uint8_t g,
                   std::uint8_t b, std::uint8_t a) noexcept {
    if (x >= width_ || y >= height_) return;
    const std::size_t i = (static_cast<std::size_t>(y) * width_ + x) * 4u;
    rgba_[i + 0u] = r;
    rgba_[i + 1u] = g;
    rgba_[i + 2u] = b;
    rgba_[i + 3u] = a;
}

void HoloFb::blendOverU8(unsigned x, unsigned y, Rgb8 rgb, std::uint32_t alpha256) noexcept {
    if (x >= width_ || y >= height_ || alpha256 == 0u) return;
    simd::blendPxOver(rgba_.data() + (static_cast<std::size_t>(y) * width_ + x) * 4u, rgb, alpha256);
}

void HoloFb::blendOver(unsigned x, unsigned y, Rgb8 rgb, float alpha) noexcept {
    const std::uint32_t a = alphaToU8(alpha);
    if (a > 0u) blendOverU8(x, y, rgb, a);
}

void HoloFb::blendAdd(unsigned x, unsigned y, Rgb8 rgb, float energy) noexcept {
    if (x >= width_ || y >= height_ || !std::isfinite(energy) || energy <= 0.002f) return;
    const auto a = static_cast<std::uint32_t>(std::clamp(energy, 0.0f, 4.0f) * 256.0f);
    simd::blendPxAdd(rgba_.data() + (static_cast<std::size_t>(y) * width_ + x) * 4u, rgb, a);
}

void HoloFb::blendLaser(unsigned x, unsigned y, Rgb8 rgb, std::uint32_t alpha256) noexcept {
    if (x >= width_ || y >= height_ || alpha256 == 0u) return;
    simd::blendPxLaser(rgba_.data() + (static_cast<std::size_t>(y) * width_ + x) * 4u,
                       rgb, alpha256);
}

void HoloFb::blendSpanOver(unsigned y, unsigned x0, unsigned x1, Rgb8 rgb,
                           std::uint32_t alpha256) noexcept {
    if (y >= height_ || alpha256 == 0u) return;
    const unsigned lo = std::min(x0, width_);
    const unsigned hi = std::min(x1, width_);
    if (lo >= hi) return;
    std::uint8_t* ptr = rgba_.data() + (static_cast<std::size_t>(y) * width_ + lo) * 4u;
    simd::activeOps().blendSpanOver(ptr, static_cast<std::size_t>(hi - lo), rgb, alpha256);
}

void HoloFb::blendSpanAdd(unsigned y, unsigned x0, unsigned x1, Rgb8 rgb,
                          std::uint32_t alpha256) noexcept {
    if (y >= height_ || alpha256 == 0u) return;
    const unsigned lo = std::min(x0, width_);
    const unsigned hi = std::min(x1, width_);
    if (lo >= hi) return;
    std::uint8_t* ptr = rgba_.data() + (static_cast<std::size_t>(y) * width_ + lo) * 4u;
    simd::activeOps().blendSpanAdd(ptr, static_cast<std::size_t>(hi - lo), rgb, alpha256);
}

void HoloFb::fillRect(int x0, int y0, int w, int h, Rgb8 rgb, float alpha) {
    const std::uint32_t a = alphaToU8(alpha);
    if (empty() || w <= 0 || h <= 0 || a == 0u) return;
    const std::int64_t rx0 = std::max<std::int64_t>(x0, 0);
    const std::int64_t ry0 = std::max<std::int64_t>(y0, 0);
    const std::int64_t rx1 = std::min<std::int64_t>(std::int64_t(x0) + w, width_);
    const std::int64_t ry1 = std::min<std::int64_t>(std::int64_t(y0) + h, height_);
    if (rx0 >= rx1 || ry0 >= ry1) return;
    const auto ux0 = static_cast<unsigned>(rx0);
    const auto ux1 = static_cast<unsigned>(rx1);
    for (auto y = static_cast<unsigned>(ry0); y < static_cast<unsigned>(ry1); ++y) {
        blendSpanOver(y, ux0, ux1, rgb, a);
    }
}

void HoloFb::strokeRect(int x0, int y0, int w, int h, Rgb8 rgb, float alpha) {
    if (w <= 0 || h <= 0) return;
    fillRect(x0, y0, w, 1, rgb, alpha);
    if (h > 1) fillRect(x0, y0 + h - 1, w, 1, rgb, alpha);
    if (h > 2) {
        fillRect(x0, y0 + 1, 1, h - 2, rgb, alpha);
        if (w > 1) fillRect(x0 + w - 1, y0 + 1, 1, h - 2, rgb, alpha);
    }
}

void HoloFb::setBlock(unsigned x0, unsigned y0, unsigned size, Rgb8 rgb) noexcept {
    if (empty() || size == 0u || x0 >= width_ || y0 >= height_) return;
    const unsigned x1 = std::min(x0 + size, width_);
    const unsigned y1 = std::min(y0 + size, height_);
    const std::size_t count = static_cast<std::size_t>(x1 - x0);
    for (unsigned y = y0; y < y1; ++y) {
        std::uint8_t* ptr = rgba_.data() + (static_cast<std::size_t>(y) * width_ + x0) * 4u;
        simd::activeOps().fillRgba(ptr, count, rgb, 255u);
    }
}

void HoloFb::blendBlock(unsigned x0, unsigned y0, unsigned size, Rgb8 rgb, float alpha) noexcept {
    const std::uint32_t a = alphaToU8(alpha);
    if (empty() || size == 0u || a == 0u || x0 >= width_ || y0 >= height_) return;
    const unsigned x1 = std::min(x0 + size, width_);
    const unsigned y1 = std::min(y0 + size, height_);
    for (unsigned y = y0; y < y1; ++y) {
        blendSpanOver(y, x0, x1, rgb, a);
    }
}

void HoloFb::applyMicroScanlines(Rgb8 bg, std::uint16_t mul256) noexcept {
    if (empty()) return;
    const std::uint32_t bgPacked = simd::packRgba(bg, 255u);
    const std::size_t stride = strideBytes();
    const auto& ops = simd::activeOps();
    for (unsigned y = 1u; y < height_; y += 2u) {
        ops.applyScanlinesRow(rgba_.data() + static_cast<std::size_t>(y) * stride,
                              width_, bgPacked, mul256);
    }
}

void HoloFb::lineAA(float x0, float y0, float x1, float y1, Rgb8 rgb,
                    float halfWidth, float glowRadius, float alpha, bool additive) {
    const Pt2 a{x0, y0};
    const Pt2 b{x1, y1};
    const std::uint32_t aBase = alphaToU8(alpha);
    if (empty() || aBase == 0u || !isFinitePt2(a) || !isFinitePt2(b)) return;
    const LineBox box = computeLineBounds(a, b, halfWidth + glowRadius + 1.5f, width_, height_);
    if (!box.valid) return;
    const float dx = b.x - a.x;
    const float dy = b.y - a.y;
    const float len2 = dx * dx + dy * dy;
    if (len2 < 1e-4f) {
        dotGlow(a.x, a.y, rgb, halfWidth + 0.4f, glowRadius, alpha, additive);
        return;
    }
    if (glowRadius <= 0.1f && halfWidth <= 0.65f) {
        dispatchLineHairline(rgba_.data(), width_, height_, a, b, rgb, aBase, additive);
        return;
    }
    const std::size_t area = static_cast<std::size_t>(box.x1 - box.x0) * (box.y1 - box.y0);
    if (area <= 24u) {
        drawLineSmallBox(rgba_.data(), width_, box, a, b, len2, rgb,
                         halfWidth, glowRadius, alpha, additive);
        return;
    }
    const LineBand band = LineBand::build(a, b, len2, halfWidth, glowRadius, alpha);
    dispatchLineBand(rgba_.data(), width_, height_, band, rgb, additive);
}

void HoloFb::lineAAZ(float x0, float y0, float z0, float x1, float y1, float z1,
                     Rgb8 rgb, float halfWidth, float alpha, float zBias, float backAlpha) {
    if (empty() || !std::isfinite(x0) || !std::isfinite(y0) ||
        !std::isfinite(x1) || !std::isfinite(y1)) {
        return;
    }
    const float dx = x1 - x0;
    const float dy = y1 - y0;
    const float len2 = dx * dx + dy * dy;
    if (len2 < 1e-4f) return;
    const float invLen = 1.0f / std::sqrt(len2);
    const LineZParams params{
        {-dy * invLen, dx * invLen},
        static_cast<int>(std::max(std::ceil(halfWidth + 0.65f), 1.0f)),
        rgb,
        halfWidth,
        std::clamp(alpha, 0.0f, 1.0f) * 256.0f,
        std::clamp(backAlpha, 0.0f, 1.0f) * 256.0f,
        zBias,
    };
    const Pt3 a{x0, y0, z0};
    const Pt3 b{x1, y1, z1};
    if (std::abs(dx) >= std::abs(dy)) {
        drawLineAAZX(*this, a, b, params);
    } else {
        drawLineAAZY(*this, a, b, params);
    }
}

void HoloFb::polylineAA(std::span<const float> xyPairs, Rgb8 rgb, float halfWidth,
                        float glowRadius, float alpha, bool additive, bool closed) {
    const std::size_t count = xyPairs.size() / 2u;
    if (count < 2u || empty()) return;
    for (std::size_t i = 0; i + 1u < count; ++i) {
        lineAA(xyPairs[i * 2u], xyPairs[i * 2u + 1u],
               xyPairs[(i + 1u) * 2u], xyPairs[(i + 1u) * 2u + 1u],
               rgb, halfWidth, glowRadius, alpha, additive);
    }
    if (closed && count >= 3u) {
        lineAA(xyPairs[(count - 1u) * 2u], xyPairs[(count - 1u) * 2u + 1u],
               xyPairs[0], xyPairs[1], rgb, halfWidth, glowRadius, alpha, additive);
    }
}

void HoloFb::dotGlow(float cx, float cy, Rgb8 rgb, float coreR, float glowR,
                     float alpha, bool additive) {
    if (empty() || !std::isfinite(cx) || !std::isfinite(cy)) return;
    const float scale = std::clamp(alpha, 0.0f, 1.0f) * 256.0f;
    if (scale < 1.0f) return;
    const float invGr = glowR > 0.1f ? 1.0f / glowR : 0.0f;
    const float rEff = glowExtent(coreR, invGr, scale);
    if (rEff <= 0.0f) return;
    const float rEff2 = rEff * rEff;
    const unsigned y0 = clampFloorU(cy - rEff, height_);
    const unsigned y1 = clampCeilU(cy + rEff, height_);
    const auto& ops = simd::activeOps();
    const std::size_t stride = strideBytes();
    for (unsigned y = y0; y < y1; ++y) {
        const float dy = static_cast<float>(y) + 0.5f - cy;
        const float dy2 = dy * dy;
        if (dy2 >= rEff2) continue;
        const float hx = std::sqrt(rEff2 - dy2);
        const unsigned lx = clampFloorU(cx - hx, width_);
        const unsigned rx = clampCeilU(cx + hx, width_);
        if (lx >= rx) continue;
        const simd::HaloParams hp{cx, dy2, coreR, invGr, scale, rgb, additive};
        ops.dotHaloRow(rgba_.data() + static_cast<std::size_t>(y) * stride +
                           static_cast<std::size_t>(lx) * 4u,
                       static_cast<std::size_t>(rx - lx), lx, hp);
    }
}

void HoloFb::ringAA(float cx, float cy, float radius, Rgb8 rgb, float halfWidth,
                    float glowRadius, float alpha, bool additive) {
    if (empty() || !isFinitePt2({cx, cy}) || radius <= 0.5f) return;
    const float aScale = std::clamp(alpha, 0.0f, 1.0f) * 256.0f;
    if (aScale < 1.0f) return;
    const float pad = halfWidth + glowRadius + 1.0f;
    const float rOut = radius + pad;
    const float rIn = std::max(radius - pad, 0.0f);
    const unsigned y0 = clampFloorU(cy - rOut, height_);
    const unsigned y1 = clampCeilU(cy + rOut, height_);
    const float rOut2 = rOut * rOut;
    const float rIn2 = rIn * rIn;
    const float invGr = glowRadius > 0.1f ? 1.0f / glowRadius : 0.0f;
    for (unsigned y = y0; y < y1; ++y) {
        const float dy = static_cast<float>(y) + 0.5f - cy;
        drawRingRow(rgba_.data(), width_, y, cx, dy * dy, rOut2, rIn2,
                    radius, rgb, halfWidth, invGr, aScale, additive);
    }
}

void HoloFb::discAA(float cx, float cy, float radius, Rgb8 rgb, float alpha) {
    if (empty() || !isFinitePt2({cx, cy}) || radius <= 0.0f) return;
    const float aScale = std::clamp(alpha, 0.0f, 1.0f) * 256.0f;
    if (aScale < 1.0f) return;
    const float rOut = radius + 0.9f;
    const float rIn = std::max(radius - 0.9f, 0.0f);
    const float rOut2 = rOut * rOut;
    const float rIn2 = rIn * rIn;
    const unsigned y0 = clampFloorU(cy - rOut, height_);
    const unsigned y1 = clampCeilU(cy + rOut, height_);
    const auto aFull = static_cast<std::uint32_t>(aScale);
    for (unsigned y = y0; y < y1; ++y) {
        const float dy = static_cast<float>(y) + 0.5f - cy;
        drawDiscRow(*this, rgba_.data(), width_, y, cx, dy * dy,
                    rOut2, rIn2, radius, rgb, aScale, aFull);
    }
}

void HoloFb::arcBand(float cx, float cy, float rIn, float rOut,
                     float a0Rad, float a1Rad, Rgb8 rgb, float alpha) {
    const float span = std::clamp(a1Rad - a0Rad, 0.0f, kTau);
    if (!validArcParams(*this, {cx, cy}, rIn, rOut, span, alpha)) return;
    const float pad = span > kTau - 0.02f ? 0.0f : std::min(1.4f / rOut, span * 0.16f);
    const unsigned x0 = clampFloorU(cx - rOut - 2.0f, width_);
    const unsigned x1 = clampCeilU(cx + rOut + 2.0f, width_);
    const unsigned y0 = clampFloorU(cy - rOut - 2.0f, height_);
    const unsigned y1 = clampCeilU(cy + rOut + 2.0f, height_);
    for (unsigned py = y0; py < y1; ++py) {
        const float dy = static_cast<float>(py) + 0.5f - cy;
        for (unsigned px = x0; px < x1; ++px) {
            const float dx = static_cast<float>(px) + 0.5f - cx;
            const float cov = arcShade(dx, dy, rIn, rOut, a0Rad, span, pad);
            if (cov > 0.005f) {
                blendOver(px, py, rgb, cov * alpha);
            }
        }
    }
}

void HoloFb::fillTriangle(float x0, float y0, float x1, float y1, float x2, float y2,
                          Rgb8 rgb, float alpha) {
    fillTriRows(*this, {x0, y0}, {x1, y1}, {x2, y2}, rgb, alphaToU8(alpha), 1u);
}

void HoloFb::fillScanTri(float x0, float y0, float x1, float y1, float x2, float y2,
                         Rgb8 rgb, std::uint32_t alpha256) {
    fillTriRows(*this, {x0, y0}, {x1, y1}, {x2, y2}, rgb, alpha256, 2u);
}

void HoloFb::fillScanQuad(float x0, float y0, float x1, float y1,
                          float x2, float y2, float x3, float y3,
                          Rgb8 rgb, std::uint32_t alpha256) {
    fillScanTri(x0, y0, x1, y1, x2, y2, rgb, alpha256);
    fillScanTri(x0, y0, x2, y2, x3, y3, rgb, alpha256);
}

void HoloFb::fillAreaUnderCurve(std::span<const float> xs, std::span<const float> ys,
                                float baselineY, Rgb8 rgb, float topAlpha, float bottomAlpha) {
    const std::size_t n = std::min(xs.size(), ys.size());
    if (empty() || n < 2u || !std::isfinite(baselineY)) return;
    for (std::size_t i = 0; i + 1u < n; ++i) {
        fillCurveSegment(*this, {xs[i], ys[i]}, {xs[i + 1u], ys[i + 1u]},
                         baselineY, rgb, topAlpha, bottomAlpha);
    }
}

void HoloFb::pixelBlip(float cx, float cy, Rgb8 rgb, Rgb8 core, int radius) {
    if (empty() || radius < 0 || !isFinitePt2({cx, cy})) return;
    const int icx = static_cast<int>(std::lround(cx));
    const int icy = static_cast<int>(std::lround(cy));
    stampBlipDiamond(*this, icx, icy, rgb, core, radius);
    stampBlipGlints(*this, icx, icy, rgb, radius);
}

void HoloFb::drawTargetReticle(float cx, float cy, Rgb8 rgb, Rgb8 accent,
                               float gap, bool locked) {
    if (empty() || !std::isfinite(cx) || !std::isfinite(cy)) return;
    const float arm = std::clamp(gap * 0.48f, 5.0f, 14.0f);
    const float ext = gap + arm + 5.0f;
    const float inner = std::max(gap * 0.42f, 4.0f);
    const float hairAlpha = locked ? 0.92f : 0.68f;
    constexpr std::array<Pt2, 4> kDirs{{{-1.0f, 0.0f}, {1.0f, 0.0f}, {0.0f, -1.0f}, {0.0f, 1.0f}}};
    for (const Pt2 d : kDirs) {
        lineAA(cx + d.x * inner, cy + d.y * inner, cx + d.x * ext, cy + d.y * ext,
               rgb, 0.55f, 0.8f, hairAlpha, true);
    }
    const Rgb8 bcol = locked ? accent : rgb;
    for (const float sx : {-1.0f, 1.0f}) {
        for (const float sy : {-1.0f, 1.0f}) {
            const float bx = cx + sx * gap;
            const float by = cy + sy * gap;
            lineAA(bx, by, bx - sx * arm, by, bcol, 0.65f, 0.9f, 0.96f, true);
            lineAA(bx, by, bx, by - sy * arm, bcol, 0.65f, 0.9f, 0.96f, true);
        }
    }
    if (locked) {
        const std::array<float, 8> diamond{
            cx, cy - 3.5f, cx + 3.5f, cy, cx, cy + 3.5f, cx - 3.5f, cy};
        polylineAA(diamond, accent, 0.5f, 0.0f, 0.85f, true, true);
    }
}

void HoloFb::drawHudTicks(Rgb8 edge) {
    if (width_ < 16u || height_ < 16u) return;
    const unsigned len = std::min(8u, std::min(width_, height_) / 4u);
    const std::array<std::array<int, 4>, 4> corners{{
        {2, 2, 1, 1},
        {static_cast<int>(width_) - 3, 2, -1, 1},
        {2, static_cast<int>(height_) - 3, 1, -1},
        {static_cast<int>(width_) - 3, static_cast<int>(height_) - 3, -1, -1},
    }};
    for (const auto& c : corners) {
        for (unsigned k = 0; k < len; ++k) {
            const auto ik = static_cast<int>(k);
            blendOver(static_cast<unsigned>(c[0] + c[2] * ik), static_cast<unsigned>(c[1]), edge, 0.55f);
            blendOver(static_cast<unsigned>(c[0]), static_cast<unsigned>(c[1] + c[3] * ik), edge, 0.55f);
        }
    }
    const unsigned step = std::clamp(width_ / 16u, 24u, 72u);
    for (unsigned x = step; x + step / 2u < width_; x += step) {
        for (unsigned y = 0u; y < 3u; ++y) {
            blendOver(x, y, edge, 0.30f);
        }
    }
}

void HoloFb::drawGridLines(int x0, int y0, int w, int h, int cols, int rows,
                           Rgb8 gridRgb, float alpha) {
    const std::uint32_t a = alphaToU8(alpha);
    if (empty() || w <= 0 || h <= 0 || a == 0u) return;
    const int cx0 = std::max(x0, 0);
    const int cy0 = std::max(y0, 0);
    const int cx1 = std::min(x0 + w, static_cast<int>(width_));
    const int cy1 = std::min(y0 + h, static_cast<int>(height_));
    if (cx0 >= cx1 || cy0 >= cy1) return;
    drawVerticalGrid(*this, x0, w, cols, cx0, cx1, cy0, cy1, gridRgb, a);
    drawHorizontalGrid(*this, y0, h, rows, cx0, cx1, cy0, cy1, gridRgb, a);
}

void HoloFb::drawMicroText(int x, int y, std::string_view text, Rgb8 rgb,
                           float alpha, int scale) {
    const std::uint32_t a = alphaToU8(alpha);
    if (empty() || text.empty() || a == 0u) return;
    const int s = std::max(scale, 1);
    int curX = x;
    int curY = y;
    for (const char ch : text) {
        if (ch == '\n') {
            curX = x;
            curY += 8 * s;
            continue;
        }
        stampGlyph(*this, curX, curY, ch, rgb, a, s);
        curX += 6 * s;
    }
}

int HoloFb::measureMicroText(std::string_view text, int scale) noexcept {
    if (text.empty()) return 0;
    const int s = std::max(scale, 1);
    int maxChars = 0;
    int curChars = 0;
    for (const char ch : text) {
        if (ch == '\n') {
            maxChars = std::max(maxChars, curChars);
            curChars = 0;
        } else {
            ++curChars;
        }
    }
    maxChars = std::max(maxChars, curChars);
    return maxChars > 0 ? (maxChars * 6 - 1) * s : 0;
}

} // namespace nuski::holo
