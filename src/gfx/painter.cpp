// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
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

void recordFill(VectorSink& sink, RectF box, CornerRadii radii, Rgba8 color) {
    VectorCommand cmd;
    cmd.kind = VectorCmdKind::FillRect;
    cmd.rect = box;
    cmd.radii = radii.fitted(box);
    cmd.paint.color = color;
    sink.onCommand(cmd);
}

void recordStroke(VectorSink& sink, RectF box, CornerRadii radii, float width, Rgba8 color) {
    VectorCommand cmd;
    cmd.kind = VectorCmdKind::StrokePath;
    cmd.rect = box;
    cmd.radii = radii.fitted(box);
    cmd.paint.color = color;
    cmd.stroke.width = width;
    const float h = width / 2;
    RectF inner{box.x + h, box.y + h, box.width - width, box.height - width};
    if (inner.empty()) return recordFill(sink, box, radii, color);
    detail::roundedPath(cmd.path, inner, {radii.tl - h, radii.tr - h, radii.br - h, radii.bl - h});
    sink.onCommand(cmd);
}

void recordSprite(VectorSink& sink, const SkylineAtlas* atlas, RectF box, AtlasRegion region, Rgba8 tint) {
    VectorCommand cmd;
    cmd.kind = VectorCmdKind::DrawImageRgba;
    cmd.rect = box;
    cmd.paint.color = tint;
    const auto r = region.rect;
    cmd.imageWidth = r.width;
    cmd.imageHeight = r.height;
    if (atlas && atlas->format() == AtlasFormat::RGBA8 && atlas->valid(region)) {
        cmd.paint.color = {255, 255, 255, 255};
        auto src = atlas->pagePixels(region.page);
        auto stride = atlas->pageSize(region.page);
        cmd.imageRgba.reserve(r.width * r.height * 4);
        for (unsigned y = 0; y < r.height; ++y) {
            for (unsigned x = 0; x < r.width; ++x) {
                auto p = src.data() + 4 * ((r.y + y) * stride + r.x + x);
                auto c = Rgba8{p[0], p[1], p[2], p[3]}.unpremultiply();
                cmd.imageRgba.insert(cmd.imageRgba.end(),
                                     {Rgba8::multiply(c.r, tint.r), Rgba8::multiply(c.g, tint.g),
                                      Rgba8::multiply(c.b, tint.b), Rgba8::multiply(c.a, tint.a)});
            }
        }
    }
    sink.onCommand(cmd);
}

} // namespace

void detail::roundedPath(VectorPathData& path, RectF box, CornerRadii radii) {
    const auto [a, b, c, d] = radii.fitted(box);
    const float x = box.x, y = box.y, r = box.right(), t = box.bottom();
    constexpr float k = 1 - 0.55228475f;
    path.moveTo(x + a, y);
    path.lineTo(r - b, y);
    if (b) path.cubicTo(r - k * b, y, r, y + k * b, r, y + b);
    path.lineTo(r, t - c);
    if (c) path.cubicTo(r, t - k * c, r - k * c, t, r - c, t);
    path.lineTo(x + d, t);
    if (d) path.cubicTo(x + k * d, t, x, t - k * d, x, t - d);
    path.lineTo(x, y + a);
    if (a) path.cubicTo(x, y + k * a, x + k * a, y, x + a, y);
    path.close();
}

void Painter::pushClip(RectF box, CornerRadii radii) {
    list_.pushClip(box, radii);
    clipSinks_.push_back(sink_);
    if (!sink_) return;
    VectorCommand cmd;
    sink_->onCommand(cmd);
    cmd.kind = VectorCmdKind::ClipRect;
    cmd.rect = box;
    cmd.radii = radii.fitted(box);
    sink_->onCommand(cmd);
}

void Painter::popClip() {
    list_.popClip();
    if (clipSinks_.empty()) return;
    const auto pushedSink = clipSinks_.back();
    clipSinks_.pop_back();
    if (!sink_ || pushedSink != sink_) return;
    VectorCommand cmd;
    cmd.kind = VectorCmdKind::Restore;
    sink_->onCommand(cmd);
}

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
    if (sink_) recordFill(*sink_, box, radii, color);
    list_.append(prim);
}

void Painter::strokeRoundedRect(RectF box, CornerRadii radii, float width, Rgba8 color) {
    const auto fixed = fixedPixels(width);
    if (fixed == 0 || box.empty() || color.a == 0) return;
    auto prim = makePrim(PrimKind::RoundedRect, box, {});
    setRadii(prim, box, radii);
    prim.aux_rgba = color.premultiply().pack();
    prim.param_8_8 = fixed;
    if (sink_) recordStroke(*sink_, box, radii, fixed / 256.f, color);
    list_.append(prim);
}

void Painter::drawRoundedRect(RectF box, CornerRadii radii, Rgba8 fillColor,
                              float borderWidth, Rgba8 borderColor) {
    if (box.empty()) return;
    const auto fixed = fixedPixels(borderWidth);
    if (fillColor.a == 0 && (fixed == 0 || borderColor.a == 0)) return;
    auto prim = makePrim(PrimKind::RoundedRect, box, fillColor);
    setRadii(prim, box, radii);
    if (fixed != 0) {
        prim.aux_rgba = borderColor.premultiply().pack();
        prim.param_8_8 = fixed;
    }
    if (sink_) {
        if (fillColor.a) recordFill(*sink_, box, radii, fillColor);
        if (fixed && borderColor.a) recordStroke(*sink_, box, radii, fixed / 256.f, borderColor);
    }
    list_.append(prim);
}

void Painter::fillVerticalGradient(RectF box, CornerRadii radii, Rgba8 topColor, Rgba8 bottomColor) {
    if (box.empty() || (topColor.a == 0 && bottomColor.a == 0)) return;
    auto prim = makePrim(PrimKind::RoundedRect, box, topColor);
    setRadii(prim, box, radii);
    prim.aux_rgba = bottomColor.premultiply().pack();
    prim.flags = VerticalGradient;
    if (sink_) {
        VectorCommand cmd;
        cmd.kind = VectorCmdKind::FillRect;
        cmd.rect = box;
        cmd.radii = radii.fitted(box);
        cmd.paint.kind = PaintKind::LinearGradient;
        cmd.paint.y0 = box.y;
        cmd.paint.y1 = box.bottom();
        cmd.paint.stops = {{0, topColor}, {1, bottomColor}};
        sink_->onCommand(cmd);
    }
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
    if (sink_) {
        VectorCommand cmd;
        cmd.kind = VectorCmdKind::StrokePath;
        cmd.path.moveTo(from.x, from.y);
        cmd.path.lineTo(to.x, to.y);
        cmd.stroke.width = fixed / 128.f;
        cmd.stroke.cap = LineCap::Round;
        cmd.paint.color = color;
        sink_->onCommand(cmd);
    }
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
    if (sink_ && kind == PrimKind::SpriteRgba) recordSprite(*sink_, sprites_, box, region, color);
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
