// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/gfx/draw_list.h>
#include <nuski/gfx/image.h>
#include <nuski/gfx/types.h>

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace nuski::gfx {

using PointF = Vec2;

enum class FillRule : std::uint8_t { NonZero = 0, EvenOdd = 1 };
enum class SpreadMode : std::uint8_t { Pad = 0, Reflect = 1, Repeat = 2 };

struct Transform2D {
    float a{1.0f}, b{0.0f}, c{0.0f}, d{1.0f}, e{0.0f}, f{0.0f};

    constexpr bool isIdentity() const noexcept {
        return a == 1.0f && b == 0.0f && c == 0.0f && d == 1.0f && e == 0.0f && f == 0.0f;
    }

    constexpr PointF map(PointF p) const noexcept {
        return {a * p.x + c * p.y + e, b * p.x + d * p.y + f};
    }

    constexpr Transform2D concat(const Transform2D& o) const noexcept {
        return {a * o.a + c * o.b,       b * o.a + d * o.b,
                a * o.c + c * o.d,       b * o.c + d * o.d,
                a * o.e + c * o.f + e,   b * o.e + d * o.f + f};
    }

    static constexpr Transform2D translate(float tx, float ty) noexcept {
        return {1.0f, 0.0f, 0.0f, 1.0f, tx, ty};
    }

    static constexpr Transform2D scale(float sx, float sy) noexcept {
        return {sx, 0.0f, 0.0f, sy, 0.0f, 0.0f};
    }
};

struct GradientStop {
    float offset{};
    Rgba8 color{};
};

enum class PaintKind : std::uint8_t { Solid = 0, LinearGradient = 1, RadialGradient = 2 };

struct VectorPaint {
    PaintKind kind{PaintKind::Solid};
    Rgba8 color{};
    float x0{}, y0{}, x1{}, y1{};
    float r0{}, r1{};
    SpreadMode spread{SpreadMode::Pad};
    std::vector<GradientStop> stops;
};

struct StrokeStyle {
    float width{1.0f};
    float miterLimit{4.0f};
    LineCap cap{LineCap::Butt};
    LineJoin join{LineJoin::Miter};
    std::vector<float> dashes;
    float dashOffset{};
};

enum class PathVerb : std::uint8_t { Move = 0, Line = 1, Quad = 2, Cubic = 3, Close = 4 };

struct VectorPathData {
    std::vector<PathVerb> verbs;
    std::vector<PointF> points;

    void clear() noexcept {
        verbs.clear();
        points.clear();
    }

    void moveTo(float x, float y) {
        verbs.push_back(PathVerb::Move);
        points.push_back({x, y});
    }

    void lineTo(float x, float y) {
        verbs.push_back(PathVerb::Line);
        points.push_back({x, y});
    }

    void quadTo(float cx, float cy, float x, float y) {
        verbs.push_back(PathVerb::Quad);
        points.push_back({cx, cy});
        points.push_back({x, y});
    }

    void cubicTo(float c1x, float c1y, float c2x, float c2y, float x, float y) {
        verbs.push_back(PathVerb::Cubic);
        points.push_back({c1x, c1y});
        points.push_back({c2x, c2y});
        points.push_back({x, y});
    }

    void close() { verbs.push_back(PathVerb::Close); }
    bool empty() const noexcept { return verbs.empty(); }
};

struct VectorTextGlyph {
    std::uint16_t glyphId{};
    char32_t unicode{};
    float x{}, y{};
    float advance{};
};

enum class VectorCmdKind : std::uint8_t {
    Save,
    Restore,
    ClipRect,
    ClipPath,
    FillRect,
    FillPath,
    StrokePath,
    DrawImageRgba,
    DrawTextRun
};

struct VectorCommand {
    VectorCmdKind kind{VectorCmdKind::Save};
    Transform2D transform{};
    RectF rect{};
    CornerRadii radii{};
    FillRule fillRule{FillRule::NonZero};
    VectorPaint paint{};
    StrokeStyle stroke{};
    VectorPathData path{};
    float opacity{1.0f};
    // Optional image payload (straight RGBA8) for DrawImageRgba.
    std::uint32_t imageWidth{}, imageHeight{};
    std::vector<std::uint8_t> imageRgba;
    // Optional text payload for DrawTextRun.
    std::string fontName;
    float fontSize{14.0f};
    std::string utf8Text;
    std::vector<VectorTextGlyph> glyphs;
};

class VectorSink {
public:
    virtual ~VectorSink() = default;
    virtual void onCommand(const VectorCommand& cmd) = 0;
};

class VectorRecording : public VectorSink {
public:
    float width{}, height{};
    Rgba8 background{};
    std::vector<VectorCommand> commands;

    void clear() noexcept { commands.clear(); }
    void onCommand(const VectorCommand& cmd) override { commands.push_back(cmd); }
};

} // namespace nuski::gfx
