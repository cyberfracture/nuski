#include "nuski/gfx/painter.h"

namespace nuski::gfx {

namespace {

std::uint16_t fixedPixels(float pixels) {
    if (!(pixels > 0)) return 0;
    return static_cast<std::uint16_t>(std::min(pixels * 256 + 0.5f, 65535.0f));
}

RectF expanded(RectF box, float padding) {
    return {box.x - padding, box.y - padding, box.width + 2 * padding, box.height + 2 * padding};
}

void setRadii(DrawPrim& prim, RectF box, CornerRadii radii) {
    const auto fitted = radii.fitted(box);
    prim.p0 = fitted.tl;
    prim.p1 = fitted.tr;
    prim.p2 = fitted.br;
    prim.p3 = fitted.bl;
}

} // namespace

DrawPrim Painter::makePrim(PrimKind kind, RectF box, Rgba8 color) const {
    DrawPrim prim{};
    prim.kind = static_cast<std::uint8_t>(kind);
    prim.x0 = box.x;
    prim.y0 = box.y;
    prim.x1 = box.right();
    prim.y1 = box.bottom();
    prim.fill_rgba = color.premultiply().pack();
    prim.semantic_id = semanticId_;
    return prim;
}

void Painter::fillRoundedRect(RectF box, CornerRadii radii, Rgba8 color) {
    if (box.empty() || color.a == 0) return;
    auto prim = makePrim(PrimKind::RoundedRect, box, color);
    setRadii(prim, box, radii);
    list_.append(prim);
}

void Painter::strokeRoundedRect(RectF box, CornerRadii radii, float width, Rgba8 color) {
    const auto fixed = fixedPixels(width);
    if (fixed == 0 || box.empty() || color.a == 0) return;
    auto prim = makePrim(PrimKind::RoundedRect, box, {});
    setRadii(prim, box, radii);
    prim.aux_rgba = color.premultiply().pack();
    prim.param_8_8 = fixed;
    list_.append(prim);
}

void Painter::drawShadow(RectF box, CornerRadii radii, Vec2 offset, float sigma, Rgba8 color) {
    const auto fixed = fixedPixels(sigma);
    if (box.empty() || color.a == 0) return;
    box.x += offset.x;
    box.y += offset.y;
    auto prim = makePrim(PrimKind::Shadow, expanded(box, 3 * (fixed / 256.0f)), color);
    setRadii(prim, box, radii);
    prim.param_8_8 = fixed;
    prim.aux0 = box.width * 0.5f;
    prim.aux1 = box.height * 0.5f;
    list_.append(prim);
}

void Painter::drawCapsule(Vec2 from, Vec2 to, float radius, Rgba8 color) {
    const auto fixed = fixedPixels(radius);
    if (fixed == 0 || color.a == 0) return;
    const RectF segment{std::min(from.x, to.x), std::min(from.y, to.y),
                        std::abs(from.x - to.x), std::abs(from.y - to.y)};
    auto prim = makePrim(PrimKind::Capsule, expanded(segment, fixed / 256.0f), color);
    prim.param_8_8 = fixed;
    prim.p0 = from.x;
    prim.p1 = from.y;
    prim.p2 = to.x;
    prim.p3 = to.y;
    list_.append(prim);
}

void Painter::drawImage(PrimKind kind, RectF box, AtlasRegion region, Rgba8 color, std::uint16_t flags) {
    const auto r = region.rect;
    if (box.empty() || r.empty() || color.a == 0) return;
    if (flags & PixelSnap) {
        const float x = std::round(box.x), y = std::round(box.y);
        box = {x, y, std::round(box.right()) - x, std::round(box.bottom()) - y};
    }
    auto prim = makePrim(kind, box, color);
    // UVs use the maximum page extent so stored primitives survive atlas growth.
    prim.p0 = float(r.x) / SkylineAtlas::maxSize;
    prim.p1 = float(r.y) / SkylineAtlas::maxSize;
    prim.p2 = float(r.x + r.width) / SkylineAtlas::maxSize;
    prim.p3 = float(r.y + r.height) / SkylineAtlas::maxSize;
    prim.atlas_page = region.page;
    prim.flags = flags;
    list_.append(prim);
}

void Painter::drawGlyph(RectF box, AtlasRegion region, Rgba8 color, std::uint16_t flags) {
    drawImage(PrimKind::GlyphMask, box, region, color, flags);
}

void Painter::drawSprite(RectF box, AtlasRegion region, Rgba8 tint, std::uint16_t flags) {
    drawImage(PrimKind::SpriteRgba, box, region, tint, flags);
}

std::optional<MaskImage> Painter::rasterizePathToMask(std::span<const PathContour> path,
                                                     unsigned width, unsigned height, PathStroke stroke) {
    return rasterizePathMask(path, width, height, stroke);
}

} // namespace nuski::gfx
