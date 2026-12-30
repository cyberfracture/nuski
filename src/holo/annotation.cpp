// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "nuski/holo/annotation.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numbers>
#include <numeric>
#include <string>
#include <vector>

namespace nuski::holo {

namespace {

constexpr std::size_t kMaxArenaBytes = std::numeric_limits<std::uint32_t>::max();
constexpr std::size_t kMaxOccupiedBoxes = 64u;
constexpr float kPillPadX = 3.5f;
constexpr float kPillPadY = 1.5f;

struct CoordMap {
    gfx::RectF bounds{};
    float sx{1.0f};
    float sy{1.0f};
    float uiScale{1.0f};

    gfx::Vec2 toLogical(float fx, float fy) const noexcept {
        return {bounds.x + fx * sx, bounds.y + fy * sy};
    }

    gfx::Vec2 toPhysical(gfx::Vec2 logical) const noexcept {
        return {logical.x * uiScale, logical.y * uiScale};
    }

    gfx::Vec2 fbToPhysical(float fx, float fy) const noexcept {
        return toPhysical(toLogical(fx, fy));
    }
};

struct ScopedClip {
    gfx::Painter& painter;
    explicit ScopedClip(gfx::Painter& p, gfx::RectF physClip) : painter(p) {
        painter.pushClip(physClip);
    }
    ~ScopedClip() { painter.popClip(); }
    ScopedClip(const ScopedClip&) = delete;
    ScopedClip& operator=(const ScopedClip&) = delete;
};

struct OccupiedBoxes {
    std::array<gfx::RectF, kMaxOccupiedBoxes> boxes{};
    std::size_t count{0};

    bool collides(gfx::RectF cand) const noexcept {
        constexpr float kPad = 1.5f;
        for (std::size_t i = 0; i < count; ++i) {
            const gfx::RectF& b = boxes[i];
            if (cand.x < b.right() + kPad && cand.right() + kPad > b.x &&
                cand.y < b.bottom() + kPad && cand.bottom() + kPad > b.y) {
                return true;
            }
        }
        return false;
    }

    void add(gfx::RectF box) noexcept {
        if (count < kMaxOccupiedBoxes) {
            boxes[count++] = box;
        }
    }
};

struct ImhofSlot {
    float dx;
    float dy;
    float bx;
    float by;
};

// Classic Imhof 8-position cartographic preference: NE, SE, NW, SW, N, S, E, W.
constexpr std::array<ImhofSlot, 8> kImhofSlots{{
    { 0.75f, -0.75f,  0.0f, -1.0f},
    { 0.75f,  0.75f,  0.0f,  0.0f},
    {-0.75f, -0.75f, -1.0f, -1.0f},
    {-0.75f,  0.75f, -1.0f,  0.0f},
    { 0.0f,  -1.0f,  -0.5f, -1.0f},
    { 0.0f,   1.0f,  -0.5f,  0.0f},
    { 1.0f,   0.0f,   0.0f, -0.5f},
    {-1.0f,   0.0f,  -1.0f, -0.5f},
}};

struct PlacementResult {
    gfx::RectF outerBox{};
    std::size_t slotIndex{0};
    bool placed{false};
};

struct LabelMetrics {
    float drawW{};
    float lineH{};
    bool ellipsis{};
};

bool finiteVec(float x, float y) noexcept {
    return std::isfinite(x) && std::isfinite(y);
}

bool finiteRect(gfx::RectF b) noexcept {
    return finiteVec(b.x, b.y) && finiteVec(b.width, b.height);
}

bool validViewport(gfx::RectF b, unsigned fbW, unsigned fbH) noexcept {
    return fbW > 0u && fbH > 0u && finiteRect(b) && b.width > 1.0f && b.height > 1.0f;
}

void drawSolidSegment(gfx::Painter& p, gfx::Vec2 a, gfx::Vec2 b,
                      float width, Color color, float uiScale) {
    if (color.a == 0u || !(width > 0.0f)) return;
    const float rad = std::max(0.25f, width * 0.5f * uiScale);
    p.drawCapsule(a, b, rad, ui::UiContext::rgba(color));
}

void drawDashedSegment(gfx::Painter& p, gfx::Vec2 a, gfx::Vec2 b,
                       float width, Color color, float uiScale) {
    if (color.a == 0u || !(width > 0.0f)) return;
    const float dx = b.x - a.x;
    const float dy = b.y - a.y;
    const float len = std::hypot(dx, dy);
    const float rad = std::max(0.25f, width * 0.5f * uiScale);
    const gfx::Rgba8 rgba = ui::UiContext::rgba(color);
    if (!(len > 1e-3f)) {
        p.drawCapsule(a, a, rad, rgba);
        return;
    }
    const float dash = 3.5f * uiScale;
    const float gap = 3.0f * uiScale + 2.0f * rad;
    const float step = std::max(dash + gap, len / 512.0f);
    const float ux = dx / len;
    const float uy = dy / len;
    for (float t = 0.0f; t < len; t += step) {
        const float tEnd = std::min(len, t + dash);
        p.drawCapsule({a.x + ux * t, a.y + uy * t},
                      {a.x + ux * tEnd, a.y + uy * tEnd}, rad, rgba);
    }
}

void renderRules(gfx::Painter& p, const AnnotationList& list, const CoordMap& map) {
    for (const auto& rule : list.rules) {
        if (!finiteVec(rule.x0, rule.y0) || !finiteVec(rule.x1, rule.y1)) continue;
        drawSolidSegment(p, map.fbToPhysical(rule.x0, rule.y0),
                         map.fbToPhysical(rule.x1, rule.y1),
                         rule.width, rule.color, map.uiScale);
    }
}

void renderLeaders(gfx::Painter& p, const AnnotationList& list, const CoordMap& map) {
    for (const auto& leader : list.leaders) {
        if (!finiteVec(leader.x0, leader.y0) || !finiteVec(leader.x1, leader.y1)) continue;
        const gfx::Vec2 a = map.fbToPhysical(leader.x0, leader.y0);
        const gfx::Vec2 b = map.fbToPhysical(leader.x1, leader.y1);
        if (leader.dashed) {
            drawDashedSegment(p, a, b, leader.width, leader.color, map.uiScale);
        } else {
            drawSolidSegment(p, a, b, leader.width, leader.color, map.uiScale);
        }
    }
}

void drawSolidDotMarker(gfx::Painter& p, gfx::RectF box, float r, float strokeW,
                        Color stroke, Color fill) {
    const gfx::CornerRadii radii = gfx::CornerRadii::uniform(r);
    if (fill.a > 0u && stroke.a > 0u && !(stroke == fill)) {
        p.drawRoundedRect(box, radii, ui::UiContext::rgba(fill),
                          strokeW * 0.75f, ui::UiContext::rgba(stroke));
        return;
    }
    const Color col = fill.a > 0u ? fill : stroke;
    if (col.a > 0u) {
        p.fillRoundedRect(box, radii, ui::UiContext::rgba(col));
    }
}

void drawDiamondMarker(gfx::Painter& p, gfx::Vec2 center, float r, float strokeW,
                       Color stroke, Color fill) {
    if (fill.a > 0u) {
        const float half = r * 0.70710678f;
        const gfx::RectF sq{center.x - half, center.y - half, half * 2.0f, half * 2.0f};
        p.fillRoundedRectRotated(sq, {}, ui::UiContext::rgba(fill),
                                 std::numbers::pi_v<float> * 0.25f);
    }
    if (stroke.a == 0u) return;
    const float capR = std::max(0.25f, strokeW * 0.5f);
    const gfx::Rgba8 ink = ui::UiContext::rgba(stroke);
    const gfx::Vec2 top{center.x, center.y - r};
    const gfx::Vec2 right{center.x + r, center.y};
    const gfx::Vec2 bottom{center.x, center.y + r};
    const gfx::Vec2 left{center.x - r, center.y};
    p.drawCapsule(top, right, capR, ink);
    p.drawCapsule(right, bottom, capR, ink);
    p.drawCapsule(bottom, left, capR, ink);
    p.drawCapsule(left, top, capR, ink);
}

void drawCrosshairMarker(gfx::Painter& p, gfx::Vec2 center, float r, float strokeW,
                         Color stroke, Color fill) {
    const Color col = stroke.a > 0u ? stroke : fill;
    if (col.a == 0u) return;
    const float capR = std::max(0.25f, strokeW * 0.5f);
    const gfx::Rgba8 ink = ui::UiContext::rgba(col);
    p.drawCapsule({center.x - r, center.y}, {center.x + r, center.y}, capR, ink);
    p.drawCapsule({center.x, center.y - r}, {center.x, center.y + r}, capR, ink);
}

void renderMarker(gfx::Painter& p, const AnnotationList::MarkerCmd& cmd, const CoordMap& map) {
    if (!finiteVec(cmd.cx, cmd.cy) || !(cmd.radius > 0.0f)) return;
    const gfx::Vec2 center = map.fbToPhysical(cmd.cx, cmd.cy);
    const float r = std::max(1.0f, cmd.radius * map.uiScale);
    const float strokeW = std::max(0.85f, map.uiScale);
    const gfx::RectF box{center.x - r, center.y - r, 2.0f * r, 2.0f * r};
    switch (cmd.shape) {
    case AnnotationMarker::HollowCircle:
        p.drawRoundedRect(box, gfx::CornerRadii::uniform(r), ui::UiContext::rgba(cmd.fill),
                          strokeW, ui::UiContext::rgba(cmd.stroke));
        break;
    case AnnotationMarker::SolidDot:
        drawSolidDotMarker(p, box, r, strokeW, cmd.stroke, cmd.fill);
        break;
    case AnnotationMarker::Diamond:
        drawDiamondMarker(p, center, r, strokeW, cmd.stroke, cmd.fill);
        break;
    case AnnotationMarker::Crosshair:
        drawCrosshairMarker(p, center, r, strokeW, cmd.stroke, cmd.fill);
        break;
    case AnnotationMarker::Square:
        p.drawRoundedRect(box, {}, ui::UiContext::rgba(cmd.fill),
                          strokeW, ui::UiContext::rgba(cmd.stroke));
        break;
    }
}

void renderMarkers(gfx::Painter& p, const AnnotationList& list, const CoordMap& map) {
    for (const auto& marker : list.markers) {
        renderMarker(p, marker, map);
    }
}

float labelLineHeight(const ui::UiContext& c, float fontSize) noexcept {
    const auto m = c.font().metrics();
    const float metricH = m.units_per_em
        ? static_cast<float>(m.ascent - m.descent) * fontSize / static_cast<float>(m.units_per_em)
        : fontSize * 1.25f;
    return std::ceil(std::max(fontSize * 1.3f, metricH + 1.0f));
}

float measureLabelWidth(const ui::UiContext& c, std::string_view text, float fontSize,
                        std::uint16_t weight, bool mono) {
    if (mono && c.glyphs.monospaceFonts() != nullptr) {
        const float sc = std::max(1.0f, c.scale);
        const auto layout =
            c.wrapText(text, fontSize, std::numeric_limits<float>::infinity(), true, weight);
        return static_cast<float>(layout.width / sc);
    }
    return c.width(text, fontSize, weight);
}

gfx::ParagraphLayout shapeMonoLine(ui::UiContext& c, std::string_view text,
                                   float fontSize, float physW, bool ellipsis,
                                   std::uint16_t weight, bool& clipped) {
    const auto* mono = c.glyphs.monospaceFonts();
    const float sc = c.scale > 0.0f ? c.scale : 1.0f;
    auto layout = c.wrapText(text, fontSize, std::numeric_limits<float>::infinity(), true, weight);
    clipped = layout.width > static_cast<double>(physW) + 0.5;
    if (clipped && ellipsis && mono != nullptr) {
        const std::string elided =
            gfx::TextLayout::ellipsize(text, *mono, fontSize, physW, sc, weight);
        layout = c.wrapText(elided, fontSize, std::numeric_limits<float>::infinity(), true, weight);
    }
    return layout;
}

void drawMonoLine(gfx::Painter& p, ui::UiContext& c, gfx::RectF box, std::string_view text,
                  Color color, float fontSize, bool centered, bool ellipsis,
                  std::uint16_t weight) {
    const auto* mono = c.glyphs.monospaceFonts();
    if (!mono) {
        c.text(p, box, text, color, fontSize, centered, ellipsis, weight);
        return;
    }
    const gfx::RectF phys = c.physical(box);
    bool clipped = false;
    const auto layout = shapeMonoLine(c, text, fontSize, phys.width, ellipsis, weight, clipped);
    if (layout.lines.empty()) return;
    const auto& run = layout.lines.front().run;
    const auto m = mono->primary().metrics();
    const float px = fontSize * (c.scale > 0.0f ? c.scale : 1.0f);
    const float offset = m.units_per_em
        ? static_cast<float>(m.ascent + m.descent) * px / static_cast<float>(m.units_per_em)
        : 0.7f * px;
    const float baseline = phys.y + (phys.height + offset) * 0.5f;
    const float x = centered ? phys.x + (phys.width - static_cast<float>(run.width())) * 0.5f
                             : phys.x;
    if (clipped) p.pushClip(phys);
    c.glyphs.draw(p, run, x, baseline, px, color, true);
    if (clipped) p.popClip();
}

void drawLabelText(gfx::Painter& p, ui::UiContext& c, gfx::RectF box, std::string_view text,
                   Color color, float fontSize, bool centered, bool ellipsis,
                   std::uint16_t weight, bool mono) {
    if (mono && c.glyphs.monospaceFonts() != nullptr) {
        drawMonoLine(p, c, box, text, color, fontSize, centered, ellipsis, weight);
        return;
    }
    c.text(p, box, text, color, fontSize, centered, ellipsis, weight);
}

void drawPillBackdrop(gfx::Painter& p, ui::UiContext& c, gfx::RectF outerBox,
                      Color ink, Color haloColor) {
    const Color fill = haloColor.a > 0u ? haloColor : Color{255, 255, 255, 240};
    const Color border{ink.r, ink.g, ink.b,
                       static_cast<std::uint8_t>(std::max<unsigned>(32u, unsigned(ink.a) / 4u))};
    const float radius = std::min(2.5f, outerBox.height * 0.25f);
    c.surface(p, outerBox, fill, radius, border, 0.75f);
}

void drawHaloAndInk(gfx::Painter& p, ui::UiContext& c, gfx::RectF textBox,
                    std::string_view text, const AnnotationList::LabelCmd& cmd,
                    bool centered, bool ellipsis) {
    const std::uint16_t weight = (cmd.flags & AnnotBold) != 0u ? 700u : 400u;
    const bool mono = (cmd.flags & AnnotMono) != 0u;
    if ((cmd.flags & AnnotHalo) != 0u && (cmd.flags & AnnotPill) == 0u && cmd.haloColor.a > 0u) {
        const gfx::RectF haloBox{textBox.x - 2.0f, textBox.y - 0.75f,
                                 textBox.width + 4.0f, textBox.height + 1.5f};
        const float radius = std::min(1.8f, haloBox.height * 0.2f);
        p.fillRoundedRect(c.physical(haloBox),
                          gfx::CornerRadii::uniform(radius * std::max(c.scale, 1.0f)),
                          ui::UiContext::rgba(cmd.haloColor));
    }
    if (cmd.color.a > 0u) {
        drawLabelText(p, c, textBox, text, cmd.color, cmd.fontSize,
                      centered, ellipsis, weight, mono);
    }
}

LabelMetrics measureLabelMetrics(const ui::UiContext& c, std::string_view text,
                                 const AnnotationList::LabelCmd& cmd, float sx) {
    const std::uint16_t weight = (cmd.flags & AnnotBold) != 0u ? 700u : 400u;
    const bool mono = (cmd.flags & AnnotMono) != 0u;
    const float rawW = std::max(1.0f, measureLabelWidth(c, text, cmd.fontSize, weight, mono));
    const float maxWLogical = cmd.maxW > 0.0f ? cmd.maxW * sx : 0.0f;
    const bool clip = (cmd.flags & AnnotClip) != 0u && maxWLogical > 0.0f;
    const float drawW = clip ? std::min(rawW, maxWLogical) : rawW;
    const bool ellipsis = clip && rawW > maxWLogical;
    return {drawW, labelLineHeight(c, cmd.fontSize), ellipsis};
}

bool rectInsideBounds(gfx::RectF box, gfx::RectF bounds, float pad) noexcept {
    return box.x >= bounds.x + pad && box.y >= bounds.y + pad &&
           box.right() <= bounds.right() - pad && box.bottom() <= bounds.bottom() - pad;
}

PlacementResult placeAnchoredBox(gfx::Vec2 anchor, float w, float h, float offsetPx,
                                 gfx::RectF bounds, const OccupiedBoxes& occupied) noexcept {
    const float d = std::max(2.0f, offsetPx);
    const float pad = std::min(2.0f, std::min(bounds.width, bounds.height) * 0.05f);
    for (std::size_t i = 0; i < kImhofSlots.size(); ++i) {
        const ImhofSlot& s = kImhofSlots[i];
        const gfx::RectF cand{
            anchor.x + s.dx * d + s.bx * w,
            anchor.y + s.dy * d + s.by * h,
            w,
            h,
        };
        if (rectInsideBounds(cand, bounds, pad) && !occupied.collides(cand)) {
            return {cand, i, true};
        }
    }
    return {};
}

void drawDisplacedLeader(gfx::Painter& p, const CoordMap& map, gfx::Vec2 anchor,
                         gfx::RectF box, Color ink, std::size_t slotIndex) {
    const float nx = std::clamp(anchor.x, box.x, box.right());
    const float ny = std::clamp(anchor.y, box.y, box.bottom());
    const float dx = nx - anchor.x;
    const float dy = ny - anchor.y;
    const float dist = std::hypot(dx, dy);
    if (dist <= 1.5f) return;
    if (slotIndex == 0u && dist <= 8.0f) return;
    const float ux = dx / dist;
    const float uy = dy / dist;
    const float trim = std::min(1.5f, dist * 0.2f);
    const gfx::Vec2 p0 = map.toPhysical({anchor.x + ux * trim, anchor.y + uy * trim});
    const gfx::Vec2 p1 = map.toPhysical({nx - ux * trim, ny - uy * trim});
    Color lineColor = ink;
    lineColor.a = static_cast<std::uint8_t>(std::max<unsigned>(48u, unsigned(ink.a) * 140u / 255u));
    drawSolidSegment(p, p0, p1, 0.75f, lineColor, map.uiScale);
}

void renderAnchoredLabel(gfx::Painter& p, ui::UiContext& c,
                         const AnnotationList::LabelCmd& cmd, std::string_view text,
                         const CoordMap& map, OccupiedBoxes& occupied) {
    const LabelMetrics lm = measureLabelMetrics(c, text, cmd, map.sx);
    const bool hasPill = (cmd.flags & AnnotPill) != 0u;
    const float padX = hasPill ? kPillPadX : 0.0f;
    const float padY = hasPill ? kPillPadY : 0.0f;
    const gfx::Vec2 anchor = map.toLogical(cmd.x, cmd.y);
    const PlacementResult res = placeAnchoredBox(
        anchor, lm.drawW + 2.0f * padX, lm.lineH + 2.0f * padY,
        cmd.anchorOffset, map.bounds, occupied);
    if (!res.placed) return;
    occupied.add(res.outerBox);
    drawDisplacedLeader(p, map, anchor, res.outerBox, cmd.color, res.slotIndex);
    if (hasPill) {
        drawPillBackdrop(p, c, res.outerBox, cmd.color, cmd.haloColor);
    }
    const float textW = lm.ellipsis ? lm.drawW : lm.drawW + 1.0f;
    const gfx::RectF textBox{res.outerBox.x + padX, res.outerBox.y + padY, textW, lm.lineH};
    drawHaloAndInk(p, c, textBox, text, cmd, false, lm.ellipsis);
}

float alignedGlyphX(float lx, float drawW, std::uint8_t alignRaw) noexcept {
    const auto align = static_cast<AnnotationAlign>(alignRaw);
    if (align == AnnotationAlign::Center) return lx - drawW * 0.5f;
    if (align == AnnotationAlign::Right) return lx - drawW;
    return lx;
}

void renderFixedLabel(gfx::Painter& p, ui::UiContext& c,
                      const AnnotationList::LabelCmd& cmd, std::string_view text,
                      const CoordMap& map, OccupiedBoxes& occupied) {
    const LabelMetrics lm = measureLabelMetrics(c, text, cmd, map.sx);
    const gfx::Vec2 pos = map.toLogical(cmd.x, cmd.y);
    const float gx = alignedGlyphX(pos.x, lm.drawW, cmd.align);
    const bool centered = static_cast<AnnotationAlign>(cmd.align) == AnnotationAlign::Center;
    const bool hasPill = (cmd.flags & AnnotPill) != 0u;
    const float padX = hasPill ? kPillPadX : 0.0f;
    const float padY = hasPill ? kPillPadY : 0.0f;
    const gfx::RectF outerBox{gx - padX, pos.y - padY,
                              lm.drawW + 2.0f * padX, lm.lineH + 2.0f * padY};
    occupied.add(outerBox);
    if (hasPill) {
        drawPillBackdrop(p, c, outerBox, cmd.color, cmd.haloColor);
    }
    const float slack = lm.ellipsis ? 0.0f : 1.0f;
    const float boxX = centered ? (gx - slack * 0.5f) : gx;
    const gfx::RectF textBox{boxX, pos.y, lm.drawW + slack, lm.lineH};
    drawHaloAndInk(p, c, textBox, text, cmd, centered, lm.ellipsis);
}

void renderLabels(gfx::Painter& p, ui::UiContext& c,
                  const AnnotationList& list, const CoordMap& map) {
    if (list.labels.empty()) return;
    std::vector<std::size_t> order(list.labels.size());
    std::iota(order.begin(), order.end(), std::size_t{0});
    std::stable_sort(order.begin(), order.end(), [&list](std::size_t a, std::size_t b) {
        return list.labels[a].priority < list.labels[b].priority;
    });
    OccupiedBoxes occupied{};
    for (const std::size_t idx : order) {
        const auto& cmd = list.labels[idx];
        const std::string_view text = list.textOf(cmd);
        if (text.empty() || !finiteVec(cmd.x, cmd.y)) continue;
        if ((cmd.flags & AnnotAnchored) != 0u) {
            renderAnchoredLabel(p, c, cmd, text, map, occupied);
        } else {
            renderFixedLabel(p, c, cmd, text, map, occupied);
        }
    }
}

} // namespace

void AnnotationList::clear() noexcept {
    textArena.clear();
    labels.clear();
    leaders.clear();
    markers.clear();
    rules.clear();
}

bool AnnotationList::empty() const noexcept {
    return labels.empty() && leaders.empty() && markers.empty() && rules.empty();
}

std::string_view AnnotationList::textOf(const LabelCmd& cmd) const noexcept {
    const std::size_t off = static_cast<std::size_t>(cmd.textOff);
    const std::size_t len = static_cast<std::size_t>(cmd.textLen);
    if (off > textArena.size() || len > textArena.size() - off) {
        return {};
    }
    return std::string_view(textArena).substr(off, len);
}

void AnnotationList::addLabel(float x, float y, std::string_view text, Color color,
                              float fontSize, AnnotationAlign align, std::uint8_t flags,
                              Color haloColor, float maxW, std::uint8_t priority) {
    if (text.empty()) return;
    const std::size_t off = textArena.size();
    if (off > kMaxArenaBytes || text.size() > kMaxArenaBytes - off) return;
    textArena.append(text);
    LabelCmd cmd{};
    cmd.x = x;
    cmd.y = y;
    cmd.maxW = maxW;
    cmd.fontSize = fontSize > 0.0f ? fontSize : 10.5f;
    cmd.anchorOffset = 0.0f;
    cmd.align = static_cast<std::uint8_t>(align);
    cmd.priority = priority;
    cmd.flags = flags;
    cmd.color = color;
    cmd.haloColor = haloColor;
    cmd.textOff = static_cast<std::uint32_t>(off);
    cmd.textLen = static_cast<std::uint32_t>(text.size());
    labels.push_back(cmd);
}

void AnnotationList::addAnchoredLabel(float anchorX, float anchorY, std::string_view text,
                                      Color color, Color haloColor, float fontSize,
                                      std::uint8_t priority, float offsetPx,
                                      std::uint8_t extraFlags) {
    if (text.empty()) return;
    const std::size_t off = textArena.size();
    if (off > kMaxArenaBytes || text.size() > kMaxArenaBytes - off) return;
    textArena.append(text);
    LabelCmd cmd{};
    cmd.x = anchorX;
    cmd.y = anchorY;
    cmd.maxW = 0.0f;
    cmd.fontSize = fontSize > 0.0f ? fontSize : 10.0f;
    cmd.anchorOffset = std::max(0.0f, offsetPx);
    cmd.align = static_cast<std::uint8_t>(AnnotationAlign::Left);
    cmd.priority = priority;
    cmd.flags = static_cast<std::uint8_t>(extraFlags | AnnotAnchored);
    cmd.color = color;
    cmd.haloColor = haloColor;
    cmd.textOff = static_cast<std::uint32_t>(off);
    cmd.textLen = static_cast<std::uint32_t>(text.size());
    labels.push_back(cmd);
}

void AnnotationList::addLeader(float x0, float y0, float x1, float y1, Color color,
                               float width, bool dashed) {
    leaders.push_back(LeaderCmd{x0, y0, x1, y1, width, color, dashed});
}

void AnnotationList::addMarker(float cx, float cy, float radius, AnnotationMarker shape,
                               Color stroke, Color fill) {
    markers.push_back(MarkerCmd{cx, cy, radius, stroke, fill, shape});
}

void AnnotationList::addRule(float x0, float y0, float x1, float y1, Color color,
                             float width) {
    rules.push_back(RuleCmd{x0, y0, x1, y1, width, color});
}

void renderAnnotations(gfx::Painter& p, ui::UiContext& c,
                       const AnnotationList& list,
                       gfx::RectF viewportBounds,
                       unsigned fbWidth, unsigned fbHeight) {
    if (list.empty() || !validViewport(viewportBounds, fbWidth, fbHeight)) {
        return;
    }
    const float uiScale = (std::isfinite(c.scale) && c.scale > 0.0f) ? c.scale : 1.0f;
    const CoordMap map{
        viewportBounds,
        viewportBounds.width / static_cast<float>(fbWidth),
        viewportBounds.height / static_cast<float>(fbHeight),
        uiScale,
    };
    ScopedClip clip(p, c.physical(viewportBounds));
    renderRules(p, list, map);
    renderLeaders(p, list, map);
    renderMarkers(p, list, map);
    renderLabels(p, c, list, map);
}

} // namespace nuski::holo
