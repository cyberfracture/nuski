// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include "nuski/core/theme.h"
#include "nuski/gfx/atlas.h"
#include "nuski/gfx/draw_list.h"
#include "nuski/gfx/image.h"

#include "nuski/gfx/vector_sink.h"

#include <concepts>
#include <vector>

namespace nuski::gfx {

namespace detail {
void roundedPath(VectorPathData&, RectF, CornerRadii);
bool vectorTile(const VectorCommand&, std::span<const VectorCommand> clips, RectF tile,
                std::vector<std::uint8_t>& pixels);
} // namespace detail

struct SpriteOptions {
    Rgba8 tint{255, 255, 255, 255};
    std::uint16_t flags{Bilinear};
    float rotationRadians{0.0f};
    float cornerRadius{0.0f};
    float tileWidth{0.0f};
    float tileHeight{0.0f};
};

class Painter {
public:
    explicit Painter(DrawList& list) : list_(list) {}

    void setVectorSink(VectorSink* sink) noexcept { sink_ = sink; }
    VectorSink* vectorSink() const noexcept { return sink_; }
    // Non-owning. Supply the source atlas to embed straight RGBA in sprite recordings.
    void setSpriteAtlas(const SkylineAtlas* atlas) noexcept { sprites_ = atlas; }
    void pushClip(RectF box, CornerRadii radii = {}) ;
    void popClip();
    void setSemanticId(std::uint32_t id) { semanticId_ = id; }
    std::uint32_t semanticId() const noexcept { return semanticId_; }

    void fillRoundedRect(RectF box, CornerRadii radii, Rgba8 color);
    void strokeRoundedRect(RectF box, CornerRadii radii, float width, Rgba8 color);
    // Inside the box, clockwise. Dash length includes round caps. For a
    // dotted focus ring use strokeWidth == dashLen == gapLen == 1.
    void strokeDashedRect(RectF box, Color color, float strokeWidth, float dashLen, float gapLen);
    template <std::same_as<Rgba8> C>
    void strokeDashedRect(RectF box, C color, float strokeWidth, float dashLen, float gapLen) {
        strokeDashedRoundedRect(box, {}, color, strokeWidth, dashLen, gapLen);
    }
    void strokeDashedRoundedRect(RectF box, CornerRadii radii, Color color,
                                 float strokeWidth, float dashLen, float gapLen);
    template <std::same_as<Rgba8> C>
    void strokeDashedRoundedRect(RectF box, CornerRadii radii, C color,
                                 float strokeWidth, float dashLen, float gapLen) {
        strokeDashedRoundedRect(box, radii, Color::fromRgba8(color.pack()), strokeWidth, dashLen, gapLen);
    }
    void drawRoundedRect(RectF box, CornerRadii radii, Rgba8 fillColor,
                         float borderWidth, Rgba8 borderColor);
    void fillVerticalGradient(RectF box, CornerRadii radii, Rgba8 topColor, Rgba8 bottomColor);
    void drawShadow(RectF box, CornerRadii radii, Vec2 offset, float sigma, Rgba8 color);
    void drawCapsule(Vec2 from, Vec2 to, float radius, Rgba8 color);
    void drawGlyph(RectF box, AtlasRegion region, Rgba8 color, std::uint16_t flags = Bilinear);
    void drawSprite(RectF box, AtlasRegion region, Rgba8 tint = {255, 255, 255, 255},
                    std::uint16_t flags = Bilinear);
    void drawSpriteEx(RectF box, AtlasRegion region, const SpriteOptions& options = {});
    void drawShadowRotated(RectF box, CornerRadii radii, Vec2 offset, float sigma, Rgba8 color,
                           float rotationRadians);
    void fillRoundedRectRotated(RectF box, CornerRadii radii, Rgba8 color, float rotationRadians);
    void drawRoundedRectRotated(RectF box, CornerRadii radii, Rgba8 fillColor,
                                float borderWidth, Rgba8 borderColor, float rotationRadians);

    static std::optional<MaskImage> rasterizePathToMask(std::span<const PathContour> path,
                                                       unsigned width, unsigned height, PathStroke stroke = {});

private:
    friend struct detail::DrawReplay;
    std::vector<std::uint16_t>* clipLog_{};
    DrawPrim makePrim(PrimKind kind, RectF box, Rgba8 color) const;
    void drawImage(PrimKind kind, RectF box, AtlasRegion region, Rgba8 color, std::uint16_t flags);
    VectorSink* sink_{};
    const SkylineAtlas* sprites_{};
    DrawList& list_;
    std::uint32_t semanticId_{};
    std::vector<VectorSink*> clipSinks_;
};

} // namespace nuski::gfx
