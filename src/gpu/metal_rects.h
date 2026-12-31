// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/gpu/gpu_presenter.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <span>
#include <vector>

namespace nuski::gpu::detail {

// The two ushort2 coordinates and one uint match SolidRect in ui_sdf.metal.
// Bounds have already been intersected with the clip and the physical viewport.
struct SolidRect {
    std::uint16_t x0, y0, x1, y1;
    std::uint32_t color;
};
static_assert(sizeof(SolidRect) == 12 && offsetof(SolidRect, color) == 8);

struct MetalDraw {
    std::size_t first, count;
    bool solid;
};

class MetalDrawPlan {
    static constexpr std::size_t maxRuns = 64;

    static bool integer(float value) {
        // Keep the SDF path for very large coordinates whose edge arithmetic loses precision.
        return std::abs(value) <= 65536.f && std::trunc(value) == value;
    }
    template<class T> static bool aligned(const T& r) {
        return integer(r.x0) && integer(r.y0) && integer(r.x1) && integer(r.y1);
    }
    static bool opaque(const gfx::DrawPrim& p) {
        if (p.kind != unsigned(gfx::PrimKind::RoundedRect) || p.flags || p.param_8_8) return false;
        return (p.fill_rgba >> 24) == 255 && p.p0 == 0 && p.p1 == 0 && p.p2 == 0 && p.p3 == 0;
    }
    static bool rectangular(const ClipGpu& clip) {
        const auto& c = clip.rect;
        return !clip.parent && c.r_tl == 0 && c.r_tr == 0 && c.r_br == 0 && c.r_bl == 0 && aligned(c);
    }
    struct Box { float x0, y0, x1, y1; };
    static bool intersect(Box& p, std::uint16_t id, std::span<const ClipGpu> clips) {
        if (!id) return true;
        if (id >= clips.size() || !rectangular(clips[id])) return false;
        const auto& c = clips[id].rect;
        p.x0 = std::max(p.x0, c.x0);
        p.y0 = std::max(p.y0, c.y0);
        p.x1 = std::min(p.x1, c.x1);
        p.y1 = std::min(p.y1, c.y1);
        return true;
    }
    bool pack(const gfx::DrawPrim& prim, std::span<const ClipGpu> clips, SolidRect& r) const {
        if (!opaque(prim) || !aligned(prim)) return false;
        Box p{prim.x0, prim.y0, prim.x1, prim.y1};
        if (!intersect(p, prim.clip_id, clips)) return false;
        auto x0 = std::max(0.f, p.x0), y0 = std::max(0.f, p.y0);
        auto x1 = std::min(float(width), p.x1), y1 = std::min(float(height), p.y1);
        if (x0 >= x1 || y0 >= y1) return false;
        r = {std::uint16_t(x0), std::uint16_t(y0), std::uint16_t(x1), std::uint16_t(y1), prim.fill_rgba};
        return true;
    }
    void reset(gfx::Rgba8 background) {
        clear = background;
        draws.clear();
        solids.clear();
        needsSdf = false;
        pending = 0;
        runArea = 0;
    }
    void sdf(std::size_t end) {
        if (pending == end) return;
        draws.push_back({pending, end - pending, false});
        needsSdf = true;
    }
    void flush(std::size_t end, bool last) {
        const auto count = solids.size() - runStart;
        if (!count) return;
        // Keep small interleaved decorations in the surrounding SDF batch.
        if (count < 16 && runArea < 32768 && !(last && end - count == pending)) {
            solids.resize(runStart);
        } else {
            sdf(end - count);
            draws.push_back({runStart, count, true});
            pending = end;
        }
        runStart = solids.size();
        runArea = 0;
    }
    void append(SolidRect r, std::size_t index) {
        if (r.x1 - r.x0 == int(width) && r.y1 - r.y0 == int(height)) {
            // An opaque full cover erases all earlier pixels, including mixed content.
            reset(gfx::Rgba8::unpack(r.color));
            runStart = 0;
            pending = index + 1;
            return;
        }
        solids.push_back(r);
        runArea += std::uint64_t(r.x1 - r.x0) * (r.y1 - r.y0);
    }
    unsigned width{}, height{};
    std::size_t pending{}, runStart{};
    std::uint64_t runArea{};

public:
    gfx::Rgba8 clear{};
    bool needsSdf{};
    std::vector<MetalDraw> draws;
    std::vector<SolidRect> solids;

    void build(std::span<const gfx::DrawPrim> prims, std::span<const ClipGpu> clips,
               unsigned w, unsigned h, gfx::Rgba8 background, bool optimize = true) {
        reset(background);
        width = w;
        height = h;
        runStart = 0;
        if (!optimize || w > 65535 || h > 65535) return sdf(prims.size());
        for (std::size_t i = 0; i < prims.size() && draws.size() < maxRuns; ++i) {
            SolidRect r{};
            if (pack(prims[i], clips, r)) append(r, i);
            else flush(i, false);
        }
        flush(prims.size(), true);
        sdf(prims.size());
    }
};
} // namespace nuski::gpu::detail
