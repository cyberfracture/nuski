#pragma once

#include "nuski/gfx/atlas.h"
#include "nuski/gfx/draw_list.h"
#include "nuski/gfx/image.h"

namespace nuski::gfx {

class Painter {
public:
    explicit Painter(DrawList& list) : list_(list) {}

    void pushClip(RectF box, CornerRadii radii = {}) { list_.pushClip(box, radii); }
    void popClip() { list_.popClip(); }
    void setSemanticId(std::uint32_t id) { semanticId_ = id; }

    void fillRoundedRect(RectF box, CornerRadii radii, Rgba8 color);
    void strokeRoundedRect(RectF box, CornerRadii radii, float width, Rgba8 color);
    void drawShadow(RectF box, CornerRadii radii, Vec2 offset, float sigma, Rgba8 color);
    void drawCapsule(Vec2 from, Vec2 to, float radius, Rgba8 color);
    void drawGlyph(RectF box, AtlasRegion region, Rgba8 color, std::uint16_t flags = Bilinear);
    void drawSprite(RectF box, AtlasRegion region, Rgba8 tint = {255, 255, 255, 255},
                    std::uint16_t flags = Bilinear);

    static std::optional<MaskImage> rasterizePathToMask(std::span<const PathContour> path,
                                                       unsigned width, unsigned height, PathStroke stroke = {});

private:
    DrawPrim makePrim(PrimKind kind, RectF box, Rgba8 color) const;
    void drawImage(PrimKind kind, RectF box, AtlasRegion region, Rgba8 color, std::uint16_t flags);
    DrawList& list_;
    std::uint32_t semanticId_{};
};

} // namespace nuski::gfx
