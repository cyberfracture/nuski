// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/canvas/canvas2d.h>
#include <nuski/ui/ui_context.h>
#include <numbers>

namespace nuski::canvas {
using namespace gfx;
namespace {
constexpr float pi = std::numbers::pi_v<float>;

void arc(VectorPathData& path, Vec2 center, float rx, float ry, float start, float sweep, bool move) {
    if (!std::isfinite(sweep) || !std::isfinite(start)) return;
    sweep = std::clamp(sweep, -2 * pi, 2 * pi);
    int count = std::max(1, int(std::ceil(std::abs(sweep) / (pi / 2))));
    const float step = sweep / count, k = 4.f / 3 * std::tan(step / 4);
    auto point = [&](float t) { return center + Vec2{rx * std::cos(t), ry * std::sin(t)}; };
    auto tangent = [&](float t) { return Vec2{-rx * std::sin(t), ry * std::cos(t)} * k; };
    auto p = point(start);
    if (move || path.empty())
        path.moveTo(p.x, p.y);
    else
        path.lineTo(p.x, p.y);
    for (int i = 0; i < count; ++i) {
        auto a = p + tangent(start);
        start += step;
        p = point(start);
        auto b = p - tangent(start);
        path.cubicTo(a.x, a.y, b.x, b.y, p.x, p.y);
    }
}

RectF extent(const VectorCommand& cmd, RectF view) {
    auto t = cmd.transform;
    float l = view.right(), r = view.x, u = view.bottom(), b = view.y;
    for (auto p : cmd.path.points) {
        p = t.map(p);
        l = std::min(l, p.x);
        r = std::max(r, p.x);
        u = std::min(u, p.y);
        b = std::max(b, p.y);
    }
    float pad = 0;
    if (cmd.kind == VectorCmdKind::StrokePath) {
        const auto stretch = std::hypot(t.a, t.b) + std::hypot(t.c, t.d);
        pad = stretch * cmd.stroke.width * std::max(2.f, cmd.stroke.miterLimit) * 0.5f;
    }
    auto bounds = view.intersected({l - pad, u - pad, r - l + 2 * pad, b - u + 2 * pad});
    if (bounds.empty()) return {};
    l = std::floor(bounds.x);
    u = std::floor(bounds.y);
    return {l, u, std::ceil(bounds.right()) - l, std::ceil(bounds.bottom()) - u};
}

// Exact binary keys include clip geometry, atlas identity and tile origin.
// Solid tint is applied by the mask primitive and can vary between frames.
template <class T> void keyPart(std::string& key, const T& part) {
    static_assert(std::is_trivially_copyable_v<T>);
    key.append(reinterpret_cast<const char*>(&part), sizeof(part));
}
template <class T> void keyPart(std::string& key, const std::vector<T>& parts) {
    static_assert(std::is_trivially_copyable_v<T>);
    keyPart(key, parts.size());
    if (!parts.empty()) {
        key.append(reinterpret_cast<const char*>(parts.data()), parts.size() * sizeof(T));
    }
}

void geometryKey(std::string& key, const VectorCommand& cmd) {
    keyPart(key, cmd.kind);
    keyPart(key, cmd.transform);
    keyPart(key, cmd.fillRule);
    keyPart(key, cmd.path.verbs);
    keyPart(key, cmd.path.points);
    auto& s = cmd.stroke;
    keyPart(key, s.width);
    keyPart(key, s.miterLimit);
    keyPart(key, s.join);
    keyPart(key, s.cap);
    keyPart(key, s.dashes);
    keyPart(key, s.dashOffset);
}

std::string cacheKey(const VectorCommand& cmd, std::span<const VectorCommand> clips) {
    std::string key;
    geometryKey(key, cmd);
    keyPart(key, clips.size());
    for (auto& clip : clips) geometryKey(key, clip);
    auto& p = cmd.paint;
    keyPart(key, p.kind);
    keyPart(key, p.spread);
    keyPart(key, p.x0);
    keyPart(key, p.y0);
    keyPart(key, p.x1);
    keyPart(key, p.y1);
    keyPart(key, p.r0);
    keyPart(key, p.r1);
    keyPart(key, p.stops);
    return key;
}
} // namespace

VectorPaint solid(Rgba8 color) {
    VectorPaint p;
    p.color = color;
    return p;
}
VectorPaint linearGradient(Vec2 a, Vec2 b, std::vector<GradientStop> stops, SpreadMode spread) {
    VectorPaint p;
    p.kind = PaintKind::LinearGradient;
    p.x0 = a.x;
    p.y0 = a.y;
    p.x1 = b.x;
    p.y1 = b.y;
    p.stops = std::move(stops);
    p.spread = spread;
    return p;
}
VectorPaint radialGradient(Vec2 center, float radius, std::vector<GradientStop> stops, SpreadMode spread) {
    auto p = linearGradient(center, center, std::move(stops), spread);
    p.kind = PaintKind::RadialGradient;
    p.r1 = radius;
    return p;
}

Canvas2D::Canvas2D(Painter& painter, SkylineAtlas& masks, SkylineAtlas& sprites, RectF viewport,
                   CanvasCache* cache)
    : painter_(painter), masks_(masks), sprites_(sprites), viewport_(viewport),
      cache_(cache ? *cache : local_) {
    painter_.pushClip(viewport);
}
Canvas2D::~Canvas2D() {
    while (!stack_.empty()) restore();
    painter_.popClip();
}
void Canvas2D::record(VectorCmdKind kind) {
    if (auto sink = painter_.vectorSink()) {
        VectorCommand cmd;
        cmd.kind = kind;
        sink->onCommand(cmd);
    }
}
void Canvas2D::save() {
    auto saved = state_;
    saved.sink = painter_.vectorSink();
    stack_.push_back(saved);
    record(VectorCmdKind::Save);
}
void Canvas2D::restore() {
    if (stack_.empty()) return;
    const auto saved = stack_.back();
    stack_.pop_back();
    state_ = saved;
    clips_.resize(state_.clips);
    if (saved.sink && saved.sink == painter_.vectorSink()) record(VectorCmdKind::Restore);
}
void Canvas2D::rotate(float angle) {
    const auto c = std::cos(angle), s = std::sin(angle);
    concat({c, s, -s, c, 0, 0});
}
void Canvas2D::arcTo(float x, float y, float radius, float start, float sweep) {
    arc(path_, {x, y}, radius, radius, start, sweep, false);
}
void Canvas2D::ellipse(float cx, float cy, float rx, float ry) {
    arc(path_, {cx, cy}, rx, ry, 0, 2 * pi, true);
    close();
}
void Canvas2D::roundedRect(RectF box, float radius) {
    if (!box.empty()) gfx::detail::roundedPath(path_, box, CornerRadii::uniform(radius));
}
void Canvas2D::clip(FillRule rule) {
    auto& cmd = clips_.emplace_back();
    state_.clips = clips_.size();
    cmd.kind = VectorCmdKind::ClipPath;
    cmd.transform = transform();
    cmd.fillRule = rule;
    cmd.path = path_;
    if (auto sink = painter_.vectorSink()) sink->onCommand(cmd);
}
void Canvas2D::clipRect(RectF box) {
    auto old = std::move(path_);
    beginPath();
    roundedRect(box);
    clip();
    path_ = std::move(old);
}
bool Canvas2D::fill(const VectorPaint& paint, FillRule rule) {
    VectorCommand cmd;
    cmd.kind = VectorCmdKind::FillPath;
    cmd.paint = paint;
    cmd.fillRule = rule;
    return draw(cmd);
}
bool Canvas2D::stroke(const VectorPaint& paint, const StrokeStyle& style) {
    if (!(style.width > 0)) return style.width == 0;
    VectorCommand cmd;
    cmd.kind = VectorCmdKind::StrokePath;
    cmd.paint = paint;
    cmd.stroke = style;
    return draw(cmd);
}

bool Canvas2D::draw(VectorCommand& cmd) {
    if (path_.empty()) return true;
    cmd.path = path_;
    cmd.transform = transform();
    std::erase_if(cmd.paint.stops, [](auto s) { return !std::isfinite(s.offset); });
    std::stable_sort(cmd.paint.stops.begin(), cmd.paint.stops.end(),
                     [](auto a, auto b) { return a.offset < b.offset; });
    if (auto sink = painter_.vectorSink()) sink->onCommand(cmd);
    const auto box = extent(cmd, viewport_);
    if (box.empty()) return true;
    if (!(box.width <= 16384 && box.height <= 16384 && box.width * box.height <= 16777216)) return false;
    const auto key = cacheKey(cmd, clips_);
    for (int y = 0; y < box.height; y += 256) {
        for (int x = 0; x < box.width; x += 256) {
            RectF region{box.x + x, box.y + y, std::min(256.f, box.width - x), std::min(256.f, box.height - y)};
            if (!tile(cmd, region, key)) return false;
        }
    }
    return true;
}

void CanvasCache::insert(std::string key, AtlasRegion region) {
    constexpr std::size_t limit = 4194304;
    if (auto it = entries_.find(key); it != entries_.end()) {
        it->second = region;
        return;
    }
    if (key.size() > limit) return;
    if (entries_.size() >= 2048 || bytes_ + key.size() > limit) clear();
    bytes_ += key.size();
    entries_.emplace(std::move(key), region);
}

bool Canvas2D::tile(const VectorCommand& cmd, RectF box, const std::string& base) {
    const bool mask = cmd.paint.kind == PaintKind::Solid;
    auto& atlas = mask ? masks_ : sprites_;
    auto key = base;
    keyPart(key, atlas.identity());
    keyPart(key, box);
    auto it = cache_.entries_.find(key);
    AtlasRegion region{};
    if (it != cache_.entries_.end()) region = it->second;
    if (!atlas.valid(region)) {
        std::vector<std::uint8_t> data;
        if (!gfx::detail::vectorTile(cmd, clips_, box, data)) return false;
        if (std::all_of(data.begin(), data.end(), [](auto c) { return c == 0; })) return true;
        auto allocation = atlas.allocate(unsigned(box.width), unsigned(box.height));
        if (!allocation || !atlas.write(*allocation, data)) return false;
        region = *allocation;
        cache_.insert(std::move(key), region);
    }
    atlas.touchPage(region.page);
    if (mask)
        painter_.drawGlyph(box, region, cmd.paint.color, PrimFlag::PathMask);
    else {
        // The source path was already recorded. Emit the raster fallback once.
        auto raster = painter_;
        raster.setVectorSink(nullptr);
        raster.drawSprite(box, region, {255, 255, 255, 255}, 0);
    }
    return true;
}
void CanvasWidget::paint(Painter& p, ui::UiContext& ctx) {
    if (!draw) return;
    Canvas2D canvas(p, ctx.glyphs.atlas, ctx.sprites.atlas, ctx.physical(bounds), &cache_);
    canvas.scale(ctx.scale, ctx.scale);
    canvas.translate(bounds.x, bounds.y);
    draw(canvas);
}
} // namespace nuski::canvas
