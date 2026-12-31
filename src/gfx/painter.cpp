// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "nuski/gfx/painter.h"
#include "nuski/gfx/sdf_common.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>

namespace nuski::gfx {

namespace {

std::uint16_t fixedPixels(float pixels) {
    if (!(pixels > 0)) return 0;
    return static_cast<std::uint16_t>(std::min(pixels * 256 + 0.5f, 65535.0f));
}

constexpr std::uint32_t kIdentityRotQ14 = 16384u;

std::uint32_t packRotation(float radians) noexcept {
    if (!std::isfinite(radians)) return kIdentityRotQ14;
    const auto qc = static_cast<std::int16_t>(
        std::clamp(std::lround(std::cos(radians) * 16384.0f), -16384L, 16384L));
    const auto qs = static_cast<std::int16_t>(
        std::clamp(std::lround(std::sin(radians) * 16384.0f), -16384L, 16384L));
    return static_cast<std::uint32_t>(static_cast<std::uint16_t>(qc)) |
           (static_cast<std::uint32_t>(static_cast<std::uint16_t>(qs)) << 16u);
}

bool validTileDimensions(float tileWidth, float tileHeight) noexcept {
    return std::isfinite(tileWidth) && std::isfinite(tileHeight) &&
           tileWidth > 0.0f && tileHeight > 0.0f;
}

std::uint16_t fittedSpriteRadius(RectF box, float radius) noexcept {
    if (!std::isfinite(radius) || !(radius > 0.0f)) return 0;
    const float limit = std::min(box.width, box.height) * 0.5f;
    return fixedPixels(std::min(radius, std::max(0.0f, limit)));
}

RectF snapUnrotatedBox(RectF box, std::uint16_t flags) noexcept {
    if ((flags & PixelSnap) == 0 || (flags & Rotated) != 0) return box;
    const float x = std::round(box.x), y = std::round(box.y);
    return {x, y, std::round(box.right()) - x, std::round(box.bottom()) - y};
}

void applySpriteExOptions(DrawPrim& prim, RectF box, const SpriteOptions& options,
                          std::uint32_t rot) noexcept {
    std::uint16_t flags = prim.flags;
    const std::uint16_t radius = fittedSpriteRadius(box, options.cornerRadius);
    if (radius > 0) flags = static_cast<std::uint16_t>(flags | RoundedSprite);
    if (validTileDimensions(options.tileWidth, options.tileHeight)) {
        flags = static_cast<std::uint16_t>(flags | TileRepeat);
        prim.aux0 = options.tileWidth;
        prim.aux1 = options.tileHeight;
    } else {
        flags = static_cast<std::uint16_t>(flags & ~TileRepeat);
    }
    prim.flags = flags;
    prim.param_8_8 = radius;
    if ((flags & Rotated) != 0) prim.reserved = rot;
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

void recordStroke(VectorSink& sink, RectF box, CornerRadii radii, float width, Rgba8 color,
                  float dash = 0, float gap = 0) {
    VectorCommand cmd;
    cmd.kind = VectorCmdKind::StrokePath;
    cmd.rect = box;
    cmd.radii = radii.fitted(box);
    cmd.paint.color = color;
    cmd.stroke.width = width;
    if (gap > 0) {
        // Vector dashes measure the centerline. The two round caps supply
        // one stroke width, including the entire mark for a dotted ring.
        cmd.stroke.cap = LineCap::Round;
        cmd.stroke.join = LineJoin::Round;
        cmd.stroke.dashes = {dash - width, gap + width};
    }
    const float h = width / 2;
    RectF inner{box.x + h, box.y + h, box.width - width, box.height - width};
    if (inner.empty()) return recordFill(sink, box, radii, color);
    detail::roundedPath(cmd.path, inner, {radii.tl - h, radii.tr - h, radii.br - h, radii.bl - h});
    sink.onCommand(cmd);
}

constexpr unsigned maxDashPrims = 65536;

RectF snappedBounds(Vec2 a, Vec2 b, float padding = 0) {
    const float x = std::round(std::min(a.x, b.x) - padding);
    const float y = std::round(std::min(a.y, b.y) - padding);
    return {x, y, std::round(std::max(a.x, b.x) + padding) - x,
            std::round(std::max(a.y, b.y) + padding) - y};
}

RectF dashRectangle(Vec2 from, Vec2 to, Vec2 normal, Vec2 halfBand) {
    // Shift back half a stroke so each edge owns its starting corner
    // and stops at the next edge's band, including at the closing seam.
    const Vec2 offset{normal.y * halfBand.x, -normal.x * halfBand.y};
    const Vec2 extent{normal.x * halfBand.x, normal.y * halfBand.y};
    return snappedBounds(from + offset + extent, to + offset - extent);
}

// Only corner chords and the ends of adjoining edges can share coverage.
// Take their union before blending, including at the closing seam.
struct DashCoverage {
    struct Sample {
        int x, y;
        std::uint8_t alpha;

        bool operator<(const Sample& other) const {
            if (y != other.y) return y < other.y;
            if (x != other.x) return x < other.x;
            return alpha > other.alpha;
        }
    };

    struct Run {
        RectF rect;
        std::uint8_t alpha;
    };

    std::vector<Sample> samples;
    std::vector<Run> rectangles;
    unsigned budget{maxDashPrims};

    bool sample(Vec2 a, Vec2 b, float radius, std::uint8_t alpha, RectF bounds) {
        if (bounds.empty()) return true;
        const auto cost = std::uint64_t(bounds.width) * unsigned(bounds.height);
        if (cost > budget) return false;
        budget -= unsigned(cost);
        for (int y = int(bounds.y); y < int(bounds.bottom()); ++y) {
            for (int x = int(bounds.x); x < int(bounds.right()); ++x) {
                const float d = sdf::sdCapsule(x + 0.5f, y + 0.5f, a.x, a.y, b.x, b.y, radius);
                const auto value = std::uint8_t(sdf::sdfCoverage(d) * alpha + 0.5f);
                if (value) samples.push_back({x, y, value});
            }
        }
        return true;
    }

    bool add(Vec2 a, Vec2 b, float radius, std::uint8_t alpha, RectF span) {
        const float left = std::floor(std::min(a.x, b.x) - radius);
        const float top = std::floor(std::min(a.y, b.y) - radius);
        const float right = std::ceil(std::max(a.x, b.x) + radius);
        const float bottom = std::ceil(std::max(a.y, b.y) + radius);
        const RectF bounds{left, top, right - left, bottom - top};
        const auto middle = bounds.intersected(span);
        if (middle.empty()) return sample(a, b, radius, alpha, bounds);

        // Snap both ends the same way so consecutive dashes never share a pixel.
        const auto dash = snappedBounds(a, b, radius).intersected(span);
        if (!dash.empty()) rectangles.push_back({dash, alpha});
        if (middle.width == bounds.width) {
            return sample(a, b, radius, alpha, {left, top, bounds.width, middle.y - top}) &&
                   sample(a, b, radius, alpha, {left, middle.bottom(), bounds.width, bottom - middle.bottom()});
        }
        return sample(a, b, radius, alpha, {left, top, middle.x - left, bounds.height}) &&
               sample(a, b, radius, alpha, {middle.right(), top, right - middle.right(), bounds.height});
    }

    bool paint(Painter& painter, Rgba8 color) {
        std::sort(samples.begin(), samples.end());
        // Highest alpha sorts first at each pixel. Coalesce equal horizontal runs.
        auto end = std::unique(samples.begin(), samples.end(), [](Sample a, Sample b) {
            return a.x == b.x && a.y == b.y;
        });
        for (auto it = samples.begin(); it != end;) {
            if (rectangles.size() == maxDashPrims) return false;
            const auto start = *it++;
            int right = start.x + 1;
            while (it != end && it->y == start.y && it->x == right && it->alpha == start.alpha) {
                ++right;
                ++it;
            }
            rectangles.push_back({{float(start.x), float(start.y), float(right - start.x), 1}, start.alpha});
        }
        for (const auto& run : rectangles) {
            color.a = run.alpha;
            painter.fillRoundedRect(run.rect, {}, color);
        }
        return true;
    }
};

// Outside this span another segment's cap may reach the same pixel.
RectF straightSpan(Vec2 a, Vec2 b, Vec2 normal, float radius) {
    if (normal.y != 0) {
        const float x = std::ceil(std::min(a.x, b.x) + radius);
        const float y = std::floor(std::min(a.y, b.y) - radius);
        return {x, y, std::floor(std::max(a.x, b.x) - radius) - x, std::ceil(std::max(a.y, b.y) + radius) - y};
    }
    if (normal.x == 0) return {}; // A chord has no straight span.
    const float x = std::floor(std::min(a.x, b.x) - radius);
    const float y = std::ceil(std::min(a.y, b.y) + radius);
    return {x, y, std::ceil(std::max(a.x, b.x) + radius) - x, std::floor(std::max(a.y, b.y) - radius) - y};
}

struct DashPath {
    struct Edge {
        Vec2 start, end, normal;
        double length, first;
        unsigned count;

        Vec2 at(double distance) const {
            if (distance <= 0) return start;
            if (distance >= length) return end;
            return start + (end - start) * float(distance / length);
        }
    };

    Rgba8 color;
    float radius;
    double period, run;
    Vec2 point{};
    double next{}; // Negative when a dash continues across a corner.
    unsigned remaining{maxDashPrims};
    bool overflowed{};
    bool square{}, narrow{};
    Vec2 halfBand{};
    std::vector<Edge> edges{};

    bool paint(Painter& painter) const {
        if (overflowed) return false;
        DashCoverage coverage;
        for (const auto& edge : edges) {
            const auto span = narrow ? RectF{} : straightSpan(edge.start, edge.end, edge.normal, radius);
            for (unsigned i = 0; i < edge.count; ++i) {
                const double pos = edge.first + i * period;
                const auto from = edge.at(pos), to = edge.at(pos + run);
                if (color.a == 255) painter.drawCapsule(from, to, radius, color);
                else if (square) painter.fillRoundedRect(dashRectangle(from, to, edge.normal, halfBand), {}, color);
                else if (!coverage.add(from, to, radius, color.a, span)) return false;
            }
        }
        return coverage.paint(painter, color);
    }

    void lineTo(Vec2 end, Vec2 normal = {}) {
        const auto delta = end - point;
        const double length = std::hypot(double(delta.x), double(delta.y));
        if (overflowed || length == 0) return;
        // Count each edge and chord separately. A continuing dash consumes
        // another piece, and using the last available piece is still valid.
        const double count = std::ceil((length - next) / period);
        if (count > remaining) {
            overflowed = true;
            return;
        }
        if (count > 0) {
            edges.push_back({point, end, normal, length, next, unsigned(count)});
            remaining -= unsigned(count);
            next += (count - 1) * period;
            if (next + run <= length) next += period;
        }
        next -= length;
        point = end;
    }

    void corner(Vec2 center, float r, Vec2 normal) {
        lineTo(center + normal * r, normal);
        if (r == 0) return;
        const Vec2 tangent{-normal.y, normal.x};
        const auto steps = int(std::min(64.f, std::ceil(2 * std::sqrt(r))));
        for (int i = 1; i < steps; ++i) {
            const float angle = std::numbers::pi_v<float> * i / (2 * steps);
            lineTo(center + normal * (r * std::cos(angle)) + tangent * (r * std::sin(angle)));
        }
        lineTo(center + tangent * r);
    }

    void trace(RectF box, CornerRadii radii) {
        // Opposite bands meet at the midpoint when the stroke is wider
        // than half the box. Only the transverse thickness is clipped.
        square = color.a != 255 && std::max({radii.tl, radii.tr, radii.br, radii.bl}) <= 0;
        halfBand = {radius, radius};
        if (square) {
            halfBand = {std::min(radius, box.width / 4), std::min(radius, box.height / 4)};
            run += 2 * radius; // Butt-ended rectangles include the caps.
        }
        const RectF inner{box.x + halfBand.x, box.y + halfBand.y,
                          box.width - 2 * halfBand.x, box.height - 2 * halfBand.y};
        const auto [a, b, c, d] = radii.fitted(inner);
        narrow = std::min(inner.width, inner.height) < 2 * radius + std::max({a, b, c, d});
        point = {inner.x + a, inner.y};
        corner({inner.right() - b, inner.y + b}, b, {0, -1});
        corner({inner.right() - c, inner.bottom() - c}, c, {1, 0});
        corner({inner.x + d, inner.bottom() - d}, d, {0, 1});
        corner({inner.x + a, inner.y + a}, a, {-1, 0});
    }
};

bool validDash(RectF box, float width, float dash, float gap) {
    if (box.empty() || !(width > 0) || !(dash > 0) || !(gap >= 0)) return false;
    return std::isfinite(box.right()) && std::isfinite(box.bottom()) &&
           std::isfinite(width + dash + gap) && std::isfinite(box.width + box.height);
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
    if (clipLog_) clipLog_->push_back(list_.stack_.back());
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
    if (!sink_ && radii.tl == 0 && radii.tr == 0 && radii.br == 0 && radii.bl == 0)
        return list_.appendFill(box, color, semanticId_);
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

void Painter::strokeDashedRect(RectF box, Color color, float strokeWidth, float dashLen, float gapLen) {
    strokeDashedRoundedRect(box, {}, color, strokeWidth, dashLen, gapLen);
}

void Painter::strokeDashedRoundedRect(RectF box, CornerRadii radii, Color ink,
                                      float strokeWidth, float dashLen, float gapLen) {
    const auto color = Rgba8::unpack(ink.rgba8());
    if (!color.a || !validDash(box, strokeWidth, dashLen, gapLen)) return;
    const float dash = std::max(strokeWidth, dashLen);
    if (gapLen == 0 || strokeWidth >= std::min(box.width, box.height)) {
        strokeRoundedRect(box, radii, strokeWidth, color);
        return;
    }
    // A separate painter shares clipping and the semantic ID without sending
    // raster pieces (or a budget fallback) to the caller's vector sink.
    Painter raster(list_);
    raster.setSemanticId(semanticId_);
    if (sink_) recordStroke(*sink_, box, radii, strokeWidth, color, dash, gapLen);

    constexpr float limit = 0x1p23f; // Pixel centers must remain representable.
    if (dash >= 2.0 * (box.width + box.height) || std::min(box.x, box.y) < -limit ||
        std::max(box.right(), box.bottom()) > limit)
        return raster.strokeRoundedRect(box, radii, strokeWidth, color);
    const float h = strokeWidth / 2;
    DashPath path{color, h, double(dash) + gapLen, double(dash) - strokeWidth};
    path.trace(box, {radii.tl - h, radii.tr - h, radii.br - h, radii.bl - h});
    if (!path.paint(raster)) raster.strokeRoundedRect(box, radii, strokeWidth, color);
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

void Painter::drawSpriteEx(RectF box, AtlasRegion region, const SpriteOptions& options) {
    const auto r = region.rect;
    if (box.empty() || r.empty() || options.tint.a == 0) return;
    const std::uint32_t rot = packRotation(options.rotationRadians);
    std::uint16_t flags = options.flags;
    if (rot != kIdentityRotQ14) flags = static_cast<std::uint16_t>(flags | Rotated);
    box = snapUnrotatedBox(box, flags);
    if (box.empty()) return;

    auto prim = makePrim(PrimKind::SpriteRgba, box, options.tint);
    prim.p0 = float(r.x) / SkylineAtlas::maxSize;
    prim.p1 = float(r.y) / SkylineAtlas::maxSize;
    prim.p2 = float(r.x + r.width) / SkylineAtlas::maxSize;
    prim.p3 = float(r.y + r.height) / SkylineAtlas::maxSize;
    prim.atlas_page = region.page;
    prim.flags = flags;
    applySpriteExOptions(prim, box, options, rot);
    if (sink_) recordSprite(*sink_, sprites_, box, region, options.tint);
    list_.append(prim);
}

void Painter::drawShadowRotated(RectF box, CornerRadii radii, Vec2 offset, float sigma,
                                Rgba8 color, float rotationRadians) {
    const auto fixed = fixedPixels(sigma);
    if (box.empty() || color.a == 0) return;
    box.x += offset.x;
    box.y += offset.y;
    auto prim = makePrim(PrimKind::Shadow, expanded(box, 3 * (fixed / 256.0f)), color);
    setRadii(prim, box, radii);
    prim.param_8_8 = fixed;
    prim.aux0 = box.width * 0.5f;
    prim.aux1 = box.height * 0.5f;
    prim.flags = Rotated;
    prim.reserved = packRotation(rotationRadians);
    list_.append(prim);
}

void Painter::fillRoundedRectRotated(RectF box, CornerRadii radii, Rgba8 color,
                                     float rotationRadians) {
    if (box.empty() || color.a == 0) return;
    auto prim = makePrim(PrimKind::RoundedRect, box, color);
    setRadii(prim, box, radii);
    prim.flags = Rotated;
    prim.reserved = packRotation(rotationRadians);
    if (sink_) recordFill(*sink_, box, radii, color);
    list_.append(prim);
}

void Painter::drawRoundedRectRotated(RectF box, CornerRadii radii, Rgba8 fillColor,
                                     float borderWidth, Rgba8 borderColor,
                                     float rotationRadians) {
    if (box.empty()) return;
    const auto fixed = fixedPixels(borderWidth);
    if (fillColor.a == 0 && (fixed == 0 || borderColor.a == 0)) return;
    auto prim = makePrim(PrimKind::RoundedRect, box, fillColor);
    setRadii(prim, box, radii);
    if (fixed != 0) {
        prim.aux_rgba = borderColor.premultiply().pack();
        prim.param_8_8 = fixed;
    }
    prim.flags = Rotated;
    prim.reserved = packRotation(rotationRadians);
    if (sink_) {
        if (fillColor.a) recordFill(*sink_, box, radii, fillColor);
        if (fixed && borderColor.a) recordStroke(*sink_, box, radii, fixed / 256.f, borderColor);
    }
    list_.append(prim);
}

std::optional<MaskImage> Painter::rasterizePathToMask(std::span<const PathContour> path,
                                                     unsigned width, unsigned height, PathStroke stroke) {
    return rasterizePathMask(path, width, height, stroke);
}

} // namespace nuski::gfx
