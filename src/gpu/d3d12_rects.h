// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/gpu/gpu_presenter.h>
#include <nuski/gfx/sdf_common.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <span>
#include <vector>

namespace nuski::gpu::detail {

#ifdef NUSKI_D3D12_PARITY_TEST
// Only the dedicated offscreen test process opts into a software adapter.
inline thread_local bool forceWarpForParity{};
#endif

// Ranges refer to the original stream. Only an opaque, unclipped cover can
// discard preceding primitives. Every other draw remains in painter order.
struct D3dDraw {
    std::size_t first, count;
    bool rects;
};

class D3dDrawPlan {
    static constexpr std::size_t maxBatches = 64;
    std::array<D3dDraw, maxBatches + 1> batches;
    std::size_t used{};

    static bool coversViewport(const gfx::ClipRect& c, unsigned w, unsigned h) {
        return c.x0 <= 0 && c.y0 <= 0 && c.x1 >= float(w) && c.y1 >= float(h) &&
               c.r_tl == 0 && c.r_tr == 0 && c.r_br == 0 && c.r_bl == 0;
    }

    static bool simple(const gfx::DrawPrim& p) {
        return p.kind == unsigned(gfx::PrimKind::RoundedRect) && !p.flags && !p.param_8_8 &&
               p.p0 == 0 && p.p1 == 0 && p.p2 == 0 && p.p3 == 0;
    }

    // Outside this range cancellation in the general shader's center/extent
    // arithmetic can affect coverage beyond the outward-rounded bounds.
    static bool preciseBounds(const gfx::DrawPrim& p) {
        return p.x0 >= -16384 && p.y0 >= -16384 && p.x1 <= 16384 && p.y1 <= 16384 &&
               p.x0 < p.x1 && p.y0 < p.y1;
    }

    static bool eligible(const gfx::DrawPrim& p, std::span<const ClipGpu> clips, unsigned w, unsigned h) {
        if (!simple(p) || !preciseBounds(p)) return false;
        if (!p.clip_id) return true;
        if (p.clip_id >= clips.size()) return false;
        const auto& clip = clips[p.clip_id];
        return !clip.parent && coversViewport(clip.rect, w, h);
    }

    static bool cover(const gfx::DrawPrim& p, unsigned w, unsigned h) {
        return (p.fill_rgba >> 24) == 255 && p.x0 == 0 && p.y0 == 0 &&
               p.x1 == float(w) && p.y1 == float(h);
    }

    static bool batch(std::size_t start, std::size_t end, std::size_t pending, std::size_t size) {
        return end - start >= 8 || (pending == start && end == size);
    }

    void append(std::size_t first, std::size_t end, bool rects) {
        if (end > first) batches[used++] = {first, end - first, rects};
    }

public:
    gfx::Rgba8 clear{};
    std::span<const D3dDraw> draws() const { return {batches.data(), used}; }

    void build(std::span<const gfx::DrawPrim> prims, std::span<const ClipGpu> clips,
               unsigned w, unsigned h, gfx::Rgba8 background, bool optimize = true) {
        used = 0;
        clear = background;
        if (!optimize || prims.size() > UINT32_MAX / 6) return append(0, prims.size(), false);
        std::size_t pending = 0;
        // Small isolated runs can stay in a neighbouring general shader batch.
        // Stop splitting before the last slot, reserved for any remaining tail.
        for (std::size_t i = 0; i < prims.size() && used < maxBatches - 1;) {
            auto start = i;
            while (i < prims.size() && eligible(prims[i], clips, w, h)) {
                if (cover(prims[i], w, h)) {
                    clear = gfx::Rgba8::unpack(prims[i].fill_rgba);
                    used = 0;
                    pending = start = i + 1;
                }
                ++i;
            }
            if (batch(start, i, pending, prims.size())) {
                append(pending, start, false);
                append(start, i, true);
                pending = i;
            }
            ++i; // The loop stopped at a general primitive or the end.
        }
        append(pending, prims.size(), false);
    }
};

// For a dense layer of disjoint fills on an opaque background, expand each
// quad into the empty space before the next one. The cells tile the target
// exactly. A single opaque pass then replaces both the clear and blending.
// Only the scratch copy uses the radius fields for integer cell boundaries.
class D3dCells {
    using Prim = gfx::DrawPrim;
    std::vector<Prim> cells;

    static bool before(const Prim& a, const Prim& b) {
        return a.y0 == b.y0 ? a.x0 < b.x0 : a.y0 < b.y0;
    }

    static bool dense(std::span<const Prim> fills, float area) {
        float covered = 0;
        for (const auto& p : fills) {
            if ((p.fill_rgba >> 24) != 255 || p.x1 - p.x0 < 4 || p.y1 - p.y0 < 4) return false;
            covered += (p.x1 - p.x0) * (p.y1 - p.y0);
        }
        return covered >= area * 0.5f;
    }

    static bool partitionRow(std::span<Prim> row, float w, float h, float top, float bottom,
                             std::uint32_t background) {
        float left = 0;
        for (std::size_t i = 0; i < row.size(); ++i) {
            auto& p = row[i];
            float right = i + 1 == row.size() ? w : std::floor(row[i + 1].x0);
            // Reject any overlap, including fractional edges sharing a pixel.
            if (left >= right || std::max(p.x0, 0.f) < left || std::min(p.x1, w) > right ||
                std::min(p.y1, h) > bottom) return false;
            p.p0 = left; p.p1 = top; p.p2 = right; p.p3 = bottom;
            p.aux_rgba = background;
            left = right;
        }
        return true;
    }

    bool partition(float w, float h, std::uint32_t background) {
        float top = 0;
        for (std::size_t i = 0, end; i < cells.size(); i = end) {
            end = i + 1;
            while (end < cells.size() && cells[end].y0 == cells[i].y0) ++end;
            float bottom = end == cells.size() ? h : std::floor(cells[end].y0);
            if (top >= bottom || bottom > h) return false;
            if (!partitionRow(std::span(cells).subspan(i, end - i), w, h, top, bottom, background))
                return false;
            top = bottom;
        }
        return true;
    }

public:
    std::span<const Prim> build(const D3dDrawPlan& plan, std::span<const Prim> prims,
                                unsigned w, unsigned h) {
        const auto draws = plan.draws();
        if (draws.size() != 1 || !draws.front().rects || plan.clear.a != 255) return {};
        const auto fills = prims.subspan(draws.front().first, draws.front().count);
        if (!dense(fills, float(w) * float(h))) return {};
        // A scrolled grid may wrap once. Rotate it into scan order in linear
        // time. The partition checks reject any remaining disorder or overlap.
        const auto first = std::min_element(fills.begin(), fills.end(), before);
        cells.reserve(fills.size());
        cells.assign(first, fills.end());
        cells.insert(cells.end(), fills.begin(), first);
        if (!partition(float(w), float(h), plan.clear.pack())) return {};
        return cells;
    }
};

// A vertical run has at most two partially covered rows. The shader indexes
// these 16-byte records by pixel x and fills the entire target in one pass.
// An empty column starts beyond every supported target and ends at row zero.
struct D3dColumn {
    std::uint32_t rows{0xffff}, top{}, body{}, bottom{};
};
static_assert(sizeof(D3dColumn) == 16);

class D3dColumns {
    using Prim = gfx::DrawPrim;
    using Color = gfx::Rgba8;
    std::vector<D3dColumn> table;

    static bool eligible(std::span<const Prim> fills, unsigned w, unsigned h) {
        // Wide cells are cheaper as ordinary quads. Do not build a
        // viewport-wide table for a handful of small or sparse marks.
        if (fills.size() < 8 || fills.size() * 8 < w) return false;
        float end = 0, area = 0;
        for (const auto& p : fills) {
            if (p.x0 < end || p.x1 > float(w) || p.y0 < 0 || p.y1 > float(h)) return false;
            if (p.y1 - p.y0 < 2 || (p.fill_rgba >> 24) != 255) return false;
            end = std::ceil(p.x1); // Fractional edges must not share a pixel.
            area += (p.x1 - p.x0) * (p.y1 - p.y0);
        }
        return area >= float(w) * float(h) * .25f;
    }

    static float distance(unsigned sample, float lo, float hi) {
        const float half = (hi - lo) * .5f;
        return std::abs(float(sample) + .5f - lo - half) - half;
    }

    static std::uint32_t shade(Color ink, Color paper, float x, float y) {
        if (std::max(x, y) <= -.5f) return ink.pack();
        // Same zero-radius signed distance and two byte roundings as psCell.
        const float u = std::max(x, 0.f), v = std::max(y, 0.f);
        const float d = std::min(std::max(x, y), 0.f) + std::sqrt(u * u + v * v);
        ink.a = std::uint8_t(gfx::sdf::sdfCoverage(d) * 255.f + .5f);
        paper.a = std::uint8_t(255 - ink.a);
        return ink.premultiply().pack() + paper.premultiply().pack();
    }

    void set(const Prim& p, Color paper) {
        const auto start = unsigned(p.y0), last = unsigned(std::ceil(p.y1)) - 1;
        const float top = distance(start, p.y0, p.y1), bottom = distance(last, p.y0, p.y1);
        const Color ink = Color::unpack(p.fill_rgba);
        const auto end = unsigned(std::ceil(p.x1));
        for (auto x = unsigned(p.x0); x < end; ++x) {
            const float dx = distance(x, p.x0, p.x1);
            table[x] = {start | (last << 16), shade(ink, paper, dx, top),
                        shade(ink, paper, dx, -1), shade(ink, paper, dx, bottom)};
        }
    }

public:
    std::span<const D3dColumn> build(const D3dDrawPlan& plan, std::span<const Prim> prims,
                                   unsigned w, unsigned h) {
        const auto draws = plan.draws();
        if (draws.size() != 1 || !draws.front().rects || plan.clear.a != 255) return {};
        const auto fills = prims.subspan(draws.front().first, draws.front().count);
        if (!eligible(fills, w, h)) return {};
        table.assign(w, {});
        for (const auto& p : fills) set(p, plan.clear);
        return table;
    }
};
} // namespace nuski::gpu::detail
