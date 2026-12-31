// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include "nuski/gfx/types.h"

#include <cstddef>
#include <span>
#include <type_traits>
#include <vector>

namespace nuski::gfx {
namespace detail {
struct DrawReplay;
}

enum class PrimKind : std::uint8_t { RoundedRect, Shadow, GlyphMask, SpriteRgba, Capsule };

enum PrimFlag : std::uint16_t {
    VerticalGradient = 1u << 0,
    Bilinear = 1u << 1,
    StemDarkening = 1u << 2,
    PixelSnap = 1u << 3,
    PathMask = 1u << 4,
    Rotated = 1u << 5,
    TileRepeat = 1u << 6,
    RoundedSprite = 1u << 7,
};

struct alignas(16) DrawPrim {
    float x0{}, y0{}, x1{}, y1{};
    // Radii in TL/TR/BR/BL order, capsule endpoints, or atlas UVs relative to maxSize.
    float p0{}, p1{}, p2{}, p3{};
    std::uint32_t fill_rgba{}, aux_rgba{};
    std::uint16_t clip_id{}, flags{};
    std::uint8_t kind{}, atlas_page{};
    std::uint16_t param_8_8{};
    std::uint32_t semantic_id{};
    float aux0{}, aux1{};
    std::uint32_t reserved{};
};

struct alignas(16) ClipRect {
    float x0{}, y0{}, x1{}, y1{};
    float r_tl{}, r_tr{}, r_br{}, r_bl{};

    constexpr bool operator==(const ClipRect&) const = default;
};

static_assert(sizeof(DrawPrim) == 64 && std::is_trivially_copyable_v<DrawPrim>);
static_assert(alignof(DrawPrim) == 16 && offsetof(DrawPrim, reserved) == 60);
static_assert(sizeof(ClipRect) == 32 && std::is_trivially_copyable_v<ClipRect>);
static_assert(alignof(ClipRect) == 16);

class DrawList {
public:
    DrawList();

    void reserve(std::size_t primCount, std::size_t clipCount = 0);
    void clear();
    void pushClip(RectF box, CornerRadii radii = {});
    void popClip();
    void append(DrawPrim prim);

    std::span<const DrawPrim> prims() const { return prims_; }
    // Index zero is unclipped. Each local rounded shape is intersected with its ancestors.
    std::span<const ClipRect> clips() const { return clips_; }
    std::span<const std::uint16_t> clipParents() const { return parents_; }
    RectF clipBounds(std::uint16_t id) const { return bounds_[id]; }
    bool clipHasRoundedAncestor(std::uint16_t id) const {
        return id < hasRoundedAncestor_.size() && hasRoundedAncestor_[id] != 0;
    }

private:
    friend class Painter;
    friend struct detail::DrawReplay;
    void appendFill(RectF, Rgba8, std::uint32_t semanticId);
    void growClipTable(std::size_t minEntries);
    std::uint16_t internClip(ClipRect clip, RectF bounds, std::uint16_t parent);

    static constexpr std::uint16_t emptyClip = 65535;
    std::vector<DrawPrim> prims_;
    std::vector<ClipRect> clips_;
    std::vector<std::uint16_t> parents_;
    std::vector<RectF> bounds_;
    std::vector<std::uint8_t> hasRoundedAncestor_;
    std::vector<std::uint16_t> stack_;
    std::vector<std::uint16_t> clipTable_;
};

} // namespace nuski::gfx
