// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/ui/widget.h>
#include <functional>
#include <unordered_map>

namespace nuski::canvas {
using gfx::FillRule;
using gfx::GradientStop;
using gfx::LineCap;
using gfx::LineJoin;
using gfx::SpreadMode;
using gfx::StrokeStyle;
using gfx::Transform2D;
using gfx::VectorPaint;
using gfx::VectorPathData;

VectorPaint solid(gfx::Rgba8);
VectorPaint linearGradient(gfx::Vec2 start, gfx::Vec2 end, std::vector<GradientStop>,
                           SpreadMode = SpreadMode::Pad);
VectorPaint radialGradient(gfx::Vec2 center, float radius, std::vector<GradientStop>,
                           SpreadMode = SpreadMode::Pad);

class CanvasCache {
    friend class Canvas2D;
    void insert(std::string, gfx::AtlasRegion);
    std::unordered_map<std::string, gfx::AtlasRegion> entries_;
    std::size_t bytes_{};

public:
    void clear() {
        entries_.clear();
        bytes_ = 0;
    }
};

class Canvas2D {
public:
    // Viewport and output use physical pixels. Paths use the transform at paint time.
    Canvas2D(gfx::Painter&, gfx::SkylineAtlas& masks, gfx::SkylineAtlas& sprites, gfx::RectF viewport,
             CanvasCache* cache = nullptr);
    ~Canvas2D();
    Canvas2D(const Canvas2D&) = delete;
    Canvas2D& operator=(const Canvas2D&) = delete;

    void save();
    void restore();
    void setTransform(Transform2D t) { state_.matrix = t; }
    Transform2D transform() const { return state_.matrix; }
    void concat(Transform2D t) { setTransform(transform().concat(t)); }
    void translate(float x, float y) { concat(Transform2D::translate(x, y)); }
    void scale(float x, float y) { concat(Transform2D::scale(x, y)); }
    void rotate(float radians);

    void beginPath() { path_.clear(); }
    void moveTo(float x, float y) { path_.moveTo(x, y); }
    void lineTo(float x, float y) { path_.lineTo(x, y); }
    void quadTo(float a, float b, float x, float y) { path_.quadTo(a, b, x, y); }
    void cubicTo(float a, float b, float c, float d, float x, float y) { path_.cubicTo(a, b, c, d, x, y); }
    void close() { path_.close(); }
    void roundedRect(gfx::RectF box, float radius = 0);
    void ellipse(float cx, float cy, float rx, float ry);
    // Circular arc in radians, positive sweep clockwise in screen space.
    void arcTo(float cx, float cy, float radius, float start, float sweep);
    const VectorPathData& path() const { return path_; }
    void clip(FillRule = FillRule::NonZero);
    void clipRect(gfx::RectF);
    bool fill(const VectorPaint&, FillRule = FillRule::NonZero);
    bool fill(gfx::Rgba8 color, FillRule rule = FillRule::NonZero) { return fill(solid(color), rule); }
    bool stroke(const VectorPaint&, const StrokeStyle& style = {});
    bool stroke(gfx::Rgba8 color, const StrokeStyle& style = {}) { return stroke(solid(color), style); }

private:
    struct State {
        Transform2D matrix;
        std::size_t clips{};
        gfx::VectorSink* sink{};
    };
    gfx::Painter& painter_;
    gfx::SkylineAtlas &masks_, &sprites_;
    gfx::RectF viewport_;
    CanvasCache local_;
    CanvasCache& cache_;
    VectorPathData path_;
    State state_;
    std::vector<State> stack_;
    std::vector<gfx::VectorCommand> clips_;
    void record(gfx::VectorCmdKind);
    bool draw(gfx::VectorCommand&);
    bool tile(const gfx::VectorCommand&, gfx::RectF, const std::string&);
};

class CanvasWidget : public ui::Widget {
public:
    using Draw = std::function<void(Canvas2D&)>;
    explicit CanvasWidget(Draw callback = {}) : draw(std::move(callback)) {}
    Draw draw;
    void paint(gfx::Painter&, ui::UiContext&) override;

private:
    CanvasCache cache_;
};
} // namespace nuski::canvas
