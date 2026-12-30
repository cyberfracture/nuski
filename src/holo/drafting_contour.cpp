// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/holo/drafting.h>

#include "holo_simd.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace nuski::holo {
namespace {

constexpr float kMaxWashAlpha = 0.28f;

struct Pt2 {
    float x{};
    float y{};
};

struct CellVals {
    float v[4]{};
    float x[2]{};
    float y[2]{};
};

// Table-driven marching squares edge lookup (up to 2 segments = 4 edges, -1 sentinel).
// Corners: 0=TL (bit 0), 1=TR (bit 1), 2=BR (bit 2), 3=BL (bit 3).
// Edges:   0=Top (0->1), 1=Right (1->2), 2=Bottom (3->2), 3=Left (0->3).
constexpr std::int8_t kMsEdges[16][5] = {
    {-1, -1, -1, -1, -1}, // 0000
    {3, 0, -1, -1, -1},   // 0001 TL
    {0, 1, -1, -1, -1},   // 0010 TR
    {3, 1, -1, -1, -1},   // 0011 TL+TR
    {1, 2, -1, -1, -1},   // 0100 BR
    {3, 0, 1, 2, -1},     // 0101 TL+BR saddle (disconnected default)
    {0, 2, -1, -1, -1},   // 0110 TR+BR
    {2, 3, -1, -1, -1},   // 0111 TL+TR+BR
    {2, 3, -1, -1, -1},   // 1000 BL
    {0, 2, -1, -1, -1},   // 1001 TL+BL
    {0, 1, 2, 3, -1},     // 1010 TR+BL saddle (disconnected default)
    {1, 2, -1, -1, -1},   // 1011 TL+TR+BL
    {3, 1, -1, -1, -1},   // 1100 BR+BL
    {0, 1, -1, -1, -1},   // 1101 TL+BR+BL
    {3, 0, -1, -1, -1},   // 1110 TR+BR+BL
    {-1, -1, -1, -1, -1}, // 1111
};

bool finitePositiveRect(float x0, float y0, float w, float h) noexcept {
    return std::isfinite(x0) && std::isfinite(y0) &&
           std::isfinite(w) && std::isfinite(h) && w > 0.0f && h > 0.0f;
}

bool validGridRect(const HoloFb& fb, const float* grid, unsigned rows, unsigned cols,
                   float x0, float y0, float w, float h) noexcept {
    return !fb.empty() && grid != nullptr && rows >= 2u && cols >= 2u &&
           finitePositiveRect(x0, y0, w, h);
}

bool cellFinite(const CellVals& c) noexcept {
    return std::isfinite(c.v[0]) && std::isfinite(c.v[1]) &&
           std::isfinite(c.v[2]) && std::isfinite(c.v[3]);
}

float interpT(float va, float vb, float iso) noexcept {
    const float denom = vb - va;
    if (std::abs(denom) <= 1e-12f) return 0.5f;
    return std::clamp((iso - va) / denom, 0.0f, 1.0f);
}

// Canonical low-to-high corner ordering on each edge prevents shared-edge cracks.
Pt2 edgePoint(const CellVals& c, std::int8_t edge, float iso) noexcept {
    if (edge == 0) {
        return {c.x[0] + (c.x[1] - c.x[0]) * interpT(c.v[0], c.v[1], iso), c.y[0]};
    }
    if (edge == 1) {
        return {c.x[1], c.y[0] + (c.y[1] - c.y[0]) * interpT(c.v[1], c.v[2], iso)};
    }
    if (edge == 2) {
        return {c.x[0] + (c.x[1] - c.x[0]) * interpT(c.v[3], c.v[2], iso), c.y[1]};
    }
    return {c.x[0], c.y[0] + (c.y[1] - c.y[0]) * interpT(c.v[0], c.v[3], iso)};
}

// Exact Nielson-Hamann (1991) bilinear asymptotic saddle decider without division.
unsigned resolveSaddleMask(const CellVals& c, float iso, unsigned mask) noexcept {
    if (mask != 5u && mask != 10u) return mask;
    const float d0 = c.v[0] - iso;
    const float d1 = c.v[1] - iso;
    const float d2 = c.v[2] - iso;
    const float d3 = c.v[3] - iso;
    const bool connectsHigh = mask == 5u ? (d0 * d2 >= d1 * d3) : (d1 * d3 >= d0 * d2);
    if (!connectsHigh) return mask;
    return mask == 5u ? 10u : 5u;
}

unsigned computeCellMask(const CellVals& c, float iso) noexcept {
    unsigned mask = 0u;
    if (c.v[0] >= iso) mask |= 1u;
    if (c.v[1] >= iso) mask |= 2u;
    if (c.v[2] >= iso) mask |= 4u;
    if (c.v[3] >= iso) mask |= 8u;
    return resolveSaddleMask(c, iso, mask);
}

void strokeCellLevel(HoloFb& fb, const CellVals& cell, float iso,
                     Rgb8 ink, PenNib nib, float dpiScale) {
    const unsigned mask = computeCellMask(cell, iso);
    const std::int8_t* edges = kMsEdges[mask];
    for (int s = 0; s < 4 && edges[s] >= 0 && edges[s + 1] >= 0; s += 2) {
        const Pt2 p0 = edgePoint(cell, edges[s], iso);
        const Pt2 p1 = edgePoint(cell, edges[s + 1], iso);
        const float dx = p1.x - p0.x;
        const float dy = p1.y - p0.y;
        if (dx * dx + dy * dy >= 1e-6f) {
            penLineAA(fb, p0.x, p0.y, p1.x, p1.y, ink, nib, 1.0f, dpiScale);
        }
    }
}

void contourCell(HoloFb& fb, const CellVals& cell, std::span<const float> levels,
                 Rgb8 minorInk, Rgb8 majorInk, unsigned majorEvery, float dpiScale) {
    if (!cellFinite(cell)) return;
    const float lo = std::min(std::min(cell.v[0], cell.v[1]), std::min(cell.v[2], cell.v[3]));
    const float hi = std::max(std::max(cell.v[0], cell.v[1]), std::max(cell.v[2], cell.v[3]));
    for (std::size_t i = 0u; i < levels.size(); ++i) {
        const float iso = levels[i];
        if (!std::isfinite(iso) || iso < lo || iso > hi) continue;
        const bool isMajor = majorEvery > 0u && (i % majorEvery) == 0u;
        const Rgb8 ink = isMajor ? majorInk : minorInk;
        const PenNib nib = isMajor ? PenNib::Medium : PenNib::Hairline;
        strokeCellLevel(fb, cell, iso, ink, nib, dpiScale);
    }
}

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

bool findGridRange(const float* grid, std::size_t count, float& gMin, float& gMax) noexcept {
    gMin = std::numeric_limits<float>::infinity();
    gMax = -std::numeric_limits<float>::infinity();
    for (std::size_t i = 0u; i < count; ++i) {
        const float v = grid[i];
        if (!std::isfinite(v)) continue;
        gMin = std::min(gMin, v);
        gMax = std::max(gMax, v);
    }
    return std::isfinite(gMin) && std::isfinite(gMax) && (gMax - gMin) > 1e-12f;
}

bool sampleBilinear(const float* grid, unsigned rows, unsigned cols,
                    float u, float v, float& out) noexcept {
    const float gx = std::clamp(u, 0.0f, 1.0f) * static_cast<float>(cols - 1u);
    const float gy = std::clamp(v, 0.0f, 1.0f) * static_cast<float>(rows - 1u);
    const unsigned c0 = std::min(static_cast<unsigned>(gx), cols - 2u);
    const unsigned r0 = std::min(static_cast<unsigned>(gy), rows - 2u);
    const float fx = gx - static_cast<float>(c0);
    const float fy = gy - static_cast<float>(r0);
    const std::size_t i0 = static_cast<std::size_t>(r0) * cols + c0;
    const std::size_t i1 = static_cast<std::size_t>(r0 + 1u) * cols + c0;
    const float v00 = grid[i0];
    const float v10 = grid[i0 + 1u];
    const float v01 = grid[i1];
    const float v11 = grid[i1 + 1u];
    if (!std::isfinite(v00) || !std::isfinite(v10) ||
        !std::isfinite(v01) || !std::isfinite(v11)) {
        return false;
    }
    const float top = v00 + (v10 - v00) * fx;
    const float bot = v01 + (v11 - v01) * fx;
    out = top + (bot - top) * fy;
    return true;
}

struct WashCtx {
    const float* grid{};
    unsigned rows{};
    unsigned cols{};
    float x0{};
    float x1{};
    float invW{};
    float gMin{};
    float invRange{};
    Rgb8 paper{};
    Rgb8 tint{};
    std::uint32_t a256{};
};

void washPixelRow(std::uint8_t* row, unsigned px0, unsigned px1, float v,
                  const WashCtx& ctx) noexcept {
    for (unsigned px = px0; px < px1; ++px) {
        const float fx = static_cast<float>(px) + 0.5f;
        if (fx < ctx.x0 || fx > ctx.x1) continue;
        float val{};
        if (!sampleBilinear(ctx.grid, ctx.rows, ctx.cols, (fx - ctx.x0) * ctx.invW, v, val)) {
            continue;
        }
        const float norm = std::clamp((val - ctx.gMin) * ctx.invRange, 0.0f, 1.0f);
        simd::blendPxOver(row + static_cast<std::size_t>(px) * 4u,
                          lerpRgb(ctx.paper, ctx.tint, norm), ctx.a256);
    }
}

} // namespace

void drawContours(HoloFb& fb, const float* grid, unsigned rows, unsigned cols,
                  float x0, float y0, float w, float h,
                  std::span<const float> levels, Rgb8 minorInk, Rgb8 majorInk,
                  unsigned majorEvery, float dpiScale) {
    if (!validGridRect(fb, grid, rows, cols, x0, y0, w, h) || levels.empty()) return;
    const float dx = w / static_cast<float>(cols - 1u);
    const float dy = h / static_cast<float>(rows - 1u);
    for (unsigned r = 0u; r + 1u < rows; ++r) {
        const float ry0 = y0 + static_cast<float>(r) * dy;
        const float ry1 = y0 + static_cast<float>(r + 1u) * dy;
        const std::size_t row0 = static_cast<std::size_t>(r) * cols;
        const std::size_t row1 = static_cast<std::size_t>(r + 1u) * cols;
        for (unsigned c = 0u; c + 1u < cols; ++c) {
            const CellVals cell{
                {grid[row0 + c], grid[row0 + c + 1u], grid[row1 + c + 1u], grid[row1 + c]},
                {x0 + static_cast<float>(c) * dx, x0 + static_cast<float>(c + 1u) * dx},
                {ry0, ry1},
            };
            contourCell(fb, cell, levels, minorInk, majorInk, majorEvery, dpiScale);
        }
    }
}

void drawPaperHeatWash(HoloFb& fb, const float* grid, unsigned rows, unsigned cols,
                       float x0, float y0, float w, float h,
                       Rgb8 paper, Rgb8 tint, float maxAlpha) {
    if (!validGridRect(fb, grid, rows, cols, x0, y0, w, h) ||
        !std::isfinite(maxAlpha) || maxAlpha <= 0.0f) {
        return;
    }
    const auto a256 =
        static_cast<std::uint32_t>(std::lround(std::clamp(maxAlpha, 0.0f, kMaxWashAlpha) * 256.0f));
    float gMin{};
    float gMax{};
    if (a256 == 0u || !findGridRange(grid, static_cast<std::size_t>(rows) * cols, gMin, gMax)) {
        return;
    }
    const WashCtx ctx{grid, rows, cols, x0, x0 + w, 1.0f / w, gMin,
                      1.0f / (gMax - gMin), paper, tint, a256};
    const unsigned px0 = clampFloorU(x0, fb.width());
    const unsigned px1 = clampCeilU(x0 + w, fb.width());
    const unsigned py0 = clampFloorU(y0, fb.height());
    const unsigned py1 = clampCeilU(y0 + h, fb.height());
    const float invH = 1.0f / h;
    std::uint8_t* rgba = fb.pixelsMut().data();
    const std::size_t stride = fb.strideBytes();
    for (unsigned py = py0; py < py1; ++py) {
        const float fy = static_cast<float>(py) + 0.5f;
        if (fy < y0 || fy > y0 + h) continue;
        washPixelRow(rgba + static_cast<std::size_t>(py) * stride, px0, px1, (fy - y0) * invH, ctx);
    }
}

} // namespace nuski::holo
