// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "chrome.h"

#include <array>
#include <cmath>

namespace nuski::ui::chrome {
namespace {
constexpr Color clear{0, 0, 0, 0};
constexpr Color white{255, 255, 255};

Color tint(Color base, Color ink, std::uint8_t alpha) {
    ink.a = alpha;
    return blend(ink, base);
}

ControlSurface flat(Color fill, Color rim = clear) {
    return {fill, rim, fill, fill};
}

ControlSurface ghost(const Button& b, const ThemeTokens& t) {
    if (!b.interactive()) return flat(clear);
    if (b.states.pressed) return flat(t.surfacePressed);
    if (selected(b)) return flat(t.selection, ChromePalette(t).selectionRim);
    return flat(b.hovered ? t.surfaceHover : clear);
}

ControlSurface outline(const Button& b, const ThemeTokens& t) {
    if (!b.interactive()) return flat(clear, t.border);
    auto style = ghost(b, t);
    style.rim = t.borderStrong;
    if (selected(b) || b.hovered || b.states.pressed)
        style.rim = ensureContrast(t.link, style.fill, 3.0);
    return style;
}

Color solidFill(const Button& b, const ThemeTokens& t) {
    const bool danger = b.variant == ButtonVariant::Danger;
    if (!b.states.pressed && !b.hovered) return danger ? t.danger : t.accent;
    if (danger) return tint(t.danger, readableText(t.onDanger), b.states.pressed ? 46 : 22);
    return b.states.pressed ? t.accentPressed : t.accentHover;
}

ControlSurface solid(const Button& b, const ThemeTokens& t) {
    const Color ink = b.variant == ButtonVariant::Danger ? t.onDanger : t.onAccent;
    const Color base = ensureContrast(solidFill(b, t), ink);
    const Color rim = ensureContrast(tint(base, {}, 16), ink);
    const Color top = ensureContrast(tint(base, white, b.states.pressed ? 4 : 13), ink);
    return {base, rim, top, base};
}

RectF snapped(RectF r, RectF clip) {
    // At a half-open clip edge the last covered pixel center must lie inside
    // the clip. Interior edges (e.g. a splitter grip) follow ordinary rounding.
    const auto edge = [](float x, float limit) {
        return x == limit ? std::ceil(x - 0.5f) : std::round(x);
    };
    const float x = edge(r.x, clip.x), y = edge(r.y, clip.y);
    return {x, y, edge(r.right(), clip.right()) - x, edge(r.bottom(), clip.bottom()) - y};
}

bool validStrokeBox(RectF r) {
    return !r.empty() && std::isfinite(r.x) && std::isfinite(r.y) &&
           std::isfinite(r.right()) && std::isfinite(r.bottom());
}
} // namespace

ChromePalette::ChromePalette(const ThemeTokens& t)
    : dark(relativeLuminance(t.window) < 0.5),
      hairline(tint(t.surface, t.text, dark ? 28 : 34)),
      selectionRim(tint(t.border, t.accent, 96)),
      band(dark ? tint(t.surfaceRaised, t.surfaceSunken, 56) : tint(t.surfaceRaised, t.text, 6)) {}

ControlSurface tonal(const Widget& w, const ThemeTokens& t) {
    if (!w.interactive()) return flat(t.surfaceSunken, t.divider);
    if (w.states.pressed || w.states.expanded) return flat(t.surfacePressed, t.border);
    const ChromePalette palette(t);
    const Color base = w.hovered ? t.surfaceHover : t.surfaceRaised;
    const Color rim = w.hovered ? t.border : palette.hairline;
    if (palette.dark) return {base, rim, tint(base, white, 15), base};
    return {base, rim, base, tint(base, t.text, 8)};
}

bool selected(const Button& b) {
    if (b.states.selected || b.states.expanded) return true;
    return b.states.checked && (b.role == SemanticRole::Button || dynamic_cast<const ToggleButton*>(&b));
}

bool filled(const Button& b) {
    if (!b.interactive()) return false;
    if (b.variant == ButtonVariant::Tonal) return b.states.selected || b.states.checked;
    return b.variant == ButtonVariant::Primary || b.variant == ButtonVariant::Danger;
}

ControlSurface button(const Button& b, const UiContext& c) {
    const auto& t = c.theme;
    if (b.variant == ButtonVariant::Outline) return outline(b, t);
    if (b.variant == ButtonVariant::Ghost || b.variant == ButtonVariant::AccentText)
        return ghost(b, t);
    if (filled(b)) return solid(b, t);
    return c.compactDesktop() ? desktopFace(b, t) : tonal(b, t);
}

Color ControlSurface::ring(Color preferred) const {
    return ensureContrastOnAll(preferred, std::array{fill, top, bottom}, 3.0);
}

void ControlSurface::paint(Painter& p, const UiContext& c, RectF box, float radius) const {
    if (!fill.a && !rim.a) return;
    const auto bounds = c.physical(box);
    const auto r = snapped(bounds, bounds);
    box = {r.x / c.scale, r.y / c.scale, r.width / c.scale, r.height / c.scale};
    c.surface(p, box, fill, radius, rim);
    if (top != bottom) c.gradientFill(p, inset(box, 1, 1), top, bottom, std::max(0.f, radius - 1));
}

bool buttonText(Painter& p, UiContext& c, RectF box, std::string_view text, Color ink, bool centered) {
    const float size = c.compactDesktop() ? 12.5f : 14.f;
    if (!centered && c.baseDirection == LayoutDirection::Rtl) {
        const float spare = std::max(0.f, box.width - std::ceil(c.width(text, size)));
        box.x += spare;
        box.width -= spare;
    }
    return c.text(p, box, text, ink, size, centered);
}

void chevronDown(Painter& p, UiContext& c, RectF box, Color color) {
    if (c.compactDesktop()) return c.drawChevron(p, box, color);
    const auto r = c.physical(box);
    const auto col = UiContext::rgba(color);
    const float stroke = std::max(0.9f, 0.95f * c.scale);
    const float cx = r.x + r.width * 0.5f;
    const float cy = r.y + r.height * 0.52f;
    const float dx = 3.8f * c.scale;
    const float dy = 2.4f * c.scale;
    p.drawCapsule({cx - dx, cy - dy}, {cx, cy + dy}, stroke, col);
    p.drawCapsule({cx, cy + dy}, {cx + dx, cy - dy}, stroke, col);
}

void focusStroke(Painter& p, const UiContext& c, const Widget& owner, RectF bounds,
                 float cornerRadius, Color color, Color separator) {
    const float width = std::max(1.f, std::round(1.5f * c.scale));
    const float radius = std::round(c.controlRadius(cornerRadius) * c.scale);
    const auto box = snapped(c.physical(bounds), c.physical(owner.clippedBounds));
    if (!validStrokeBox(box)) return;
    p.strokeRoundedRect(box, gfx::CornerRadii::uniform(radius), width, UiContext::rgba(color));
    if (!separator.a) return;
    const auto inner = inset(box, width, width);
    p.strokeRoundedRect(inner, gfx::CornerRadii::uniform(std::max(0.f, radius - width)),
                        std::max(1.f, std::round(c.scale)), UiContext::rgba(separator));
}

void focusRing(Painter& p, const UiContext& c, const Widget& w, Color color) {
    if (w.role == SemanticRole::ComboBox) color = tonal(w, c.theme).ring(color);
    Color separator = clear;
    if (auto* b = dynamic_cast<const Button*>(&w); b && filled(*b)) {
        const auto style = button(*b, c);
        separator = ensureContrastOnAll(c.theme.surface,
                                        std::array{color, style.fill, style.top, style.bottom}, 3.0);
    }
    focusStroke(p, c, w, w.bounds, w.focusCornerRadius, color, separator);
}
} // namespace nuski::ui::chrome
