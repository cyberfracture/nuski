// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "chrome.h"

#include <algorithm>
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

void specularLine(Painter& p, const UiContext& c, RectF box, float radius, float width, Color top) {
    if (!top.a || box.empty()) return;
    const auto physical = snapped(c.physical(box), c.physical(box));
    const float border = width > 0.f ? width * c.scale : 0.f;
    const RectF inner = inset(physical, border, border);
    if (inner.width <= 1.f || inner.height <= 1.f) return;
    const float corner = std::min({std::max(0.f, radius * c.scale - border),
                                   inner.width * 0.5f, inner.height * 0.5f});
    const bool dark = relativeLuminance(top) < 0.5;
    const float height = std::min(std::max(1.f, std::round(c.scale)), inner.height);
    const auto sheen = UiContext::rgba(tint(top, white, dark ? 22 : 34));
    if (corner > 0.5f) {
        p.pushClip(inner, gfx::CornerRadii::uniform(corner));
        p.fillRoundedRect({inner.x, inner.y, inner.width, height}, {}, sheen);
        p.popClip();
        return;
    }
    p.fillRoundedRect({inner.x, inner.y, inner.width, height}, {}, sheen);
}
} // namespace

ChromePalette::ChromePalette(const ThemeTokens& t)
    : dark(relativeLuminance(t.window) < 0.5),
      hairline(tint(t.surface, t.text, dark ? 28 : 34)),
      selectionRim(tint(t.border, t.accent, 96)),
      band(dark ? tint(t.surfaceRaised, t.surfaceSunken, 56) : tint(t.surfaceRaised, t.text, 6)) {}

namespace {
ControlSurface styledTonalSurface(const ChromePalette& palette, const ThemeTokens& t,
                                  Color base, Color rim, bool hovered, InterfaceStyle mode) {
    if (mode == InterfaceStyle::Flat) return {base, rim, base, base};
    if (mode == InterfaceStyle::Minimal) {
        const Color quiet = hovered ? base : t.surface;
        return {quiet, hovered ? rim : t.border, quiet, quiet};
    }
    if (mode == InterfaceStyle::HighContrast)
        return {base, ensureContrastOnAll(t.borderStrong, std::array{base, t.window}, 3.0), base, base};
    if (mode == InterfaceStyle::Sculpted) {
        const Color top = tint(base, white, palette.dark ? 14 : 18);
        const Color bottom = tint(base, {}, palette.dark ? 16 : 10);
        return {base, rim, top, bottom};
    }
    if (palette.dark) return {base, rim, tint(base, white, 15), base};
    return {base, rim, base, tint(base, t.text, 8)};
}
} // namespace

ControlSurface tonal(const Widget& w, const ThemeTokens& t, ThemeStyle style) {
    if (!w.interactive()) return flat(t.surfaceSunken, t.divider);
    if (w.states.pressed || w.states.expanded) return flat(t.surfacePressed, t.border);
    const ChromePalette palette(t);
    const Color base = w.hovered ? t.surfaceHover : t.surfaceRaised;
    const Color rim = w.hovered ? t.border : palette.hairline;
    return styledTonalSurface(palette, t, base, rim, w.hovered, style.interfaceStyle);
}

bool isPushButton(const Button& b) {
    return (b.role == SemanticRole::Button || b.role == SemanticRole::Toggle) &&
           !dynamic_cast<const ToggleSwitch*>(&b);
}

ThemeStyle buttonStyle(const Button& b, ThemeStyle style) {
    if (!isPushButton(b)) return {};
    if (const auto* split = dynamic_cast<const SplitButton*>(b.parent()))
        style.buttonStyle = split->buttonStyleOverride.value_or(style.buttonStyle);
    style.buttonStyle = b.buttonStyleOverride.value_or(style.buttonStyle);
    return style;
}

float buttonPadding(const Button& b, ThemeStyle style) {
    const auto resolved = buttonStyle(b, style);
    const auto metrics = resolveButtonMetrics(resolved.buttonStyle, resolved);
    return b.buttonSize == ButtonSize::Compact ? metrics.compactPadding : metrics.padding;
}

namespace {
bool focusVisible(const Button& b, const UiContext& c) {
    return b.states.focused && (b.focusVisual == FocusVisual::Always ||
           (b.focusVisual == FocusVisual::Auto && c.focusVisible()));
}

// Navigation and menu items have their own selection affordances.
ButtonAppearance itemAppearance(const Button& b, const UiContext& c) {
    const auto& t = c.theme;
    ButtonAppearance a{};
    a.radius = c.itemRadius(b.focusCornerRadius);
    a.fill = clear;
    a.text = t.textDisabled;
    if (b.interactive()) {
        if (b.states.pressed) a.fill = t.surfacePressed;
        else if (b.states.selected) a.fill = t.selection;
        else if (b.hovered) a.fill = t.surfaceHover;
        a.text = b.states.selected ? ensureContrast(t.link, a.fill) : t.text;
    }
    a.gradientTop = a.fill;
    return a;
}
} // namespace

ButtonAppearance button(const Button& b, const UiContext& c) {
    if (!isPushButton(b)) return itemAppearance(b, c);
    if (c.compactDesktop()) return desktopButton(b, c);
    if (b.variant == ButtonVariant::Ghost && b.states.selected && !b.states.checked)
        return itemAppearance(b, c);
    const bool enabled = b.interactive();
    const auto variant = !enabled && dynamic_cast<const ToolButton*>(&b) ? ButtonVariant::Ghost : b.variant;
    const ButtonVisualState state{variant, b.buttonSize, enabled, b.hovered,
                                  b.states.pressed || b.states.expanded, b.states.checked || b.states.selected,
                                  focusVisible(b, c), b.isDefault, b.loading()};
    return resolveButtonAppearance(c.theme, buttonStyle(b, c.style), state, b.bounds.height);
}

namespace {
bool showCheckedBar(const Button& b, const ButtonAppearance& a) {
    return a.checkedIndicator && !b.states.expanded && b.bounds.height >= 28.f &&
           (!dynamic_cast<const ToolButton*>(&b) || b.bounds.width >= 44.f);
}

void paintButtonDecorations(Painter& p, const UiContext& c, const Button& b,
                            const ButtonAppearance& a) {
    if (showCheckedBar(b, a))
        c.fill(p, {b.bounds.x + b.bounds.width / 2 - 7, b.bounds.bottom() - 4, 14, 2}, a.text,
               c.controlRadius(1));
}

bool hasSculptedRestHighlight(const UiContext& c, const Button& b, const ButtonAppearance& a) {
    return c.style.interfaceStyle == InterfaceStyle::Sculpted && b.interactive() &&
           !b.states.pressed && !b.states.expanded && a.gradientTop != a.fill;
}
} // namespace

void paintButton(Painter& p, const UiContext& c, const Button& b, const ButtonAppearance& a) {
    // Clip both halves of a split button against one shared outer shape.
    const auto* split = dynamic_cast<const SplitButton*>(b.parent());
    const float borderW = focusVisible(b, c) ? std::min(a.borderWidth, 1.f) : a.borderWidth;
    const ControlSurface surface{a.fill, borderW > 0 ? a.border : clear, a.gradientTop, a.fill};
    const auto box = split ? split->bounds : b.bounds;
    // The appearance already includes any button or split-button preset override.
    const float radius = c.compactDesktop() ? 0.f : a.radius;
    surface.paint(p, c, box, radius, borderW);
    // A visible focus ring supplies its own inner stroke over this same edge.
    if (a.borderSeparator.a && borderW > 0 && !focusVisible(b, c))
        c.outline(p, inset(box, borderW, borderW), a.borderSeparator,
                  std::max(0.f, radius - borderW));
    if (hasSculptedRestHighlight(c, b, a)) specularLine(p, c, box, radius, borderW, a.gradientTop);
    paintButtonDecorations(p, c, b, a);
}

Color ControlSurface::ring(Color preferred) const {
    return ensureContrastOnAll(preferred, std::array{fill, top, bottom}, 3.0);
}

void ControlSurface::paint(Painter& p, const UiContext& c, RectF box, float radius, float width) const {
    if (!fill.a && !rim.a) return;
    const auto bounds = c.physical(box);
    const auto r = snapped(bounds, bounds);
    box = {r.x / c.scale, r.y / c.scale, r.width / c.scale, r.height / c.scale};
    c.surface(p, box, fill, radius, rim, width);
    if (top == bottom) return;
    const float insetPx = (rim.a && width > 0.f) ? width * c.scale : 0.f;
    const RectF inner{r.x + insetPx, r.y + insetPx, r.width - 2 * insetPx, r.height - 2 * insetPx};
    if (inner.empty()) return;
    const RectF logical{inner.x / c.scale, inner.y / c.scale, inner.width / c.scale, inner.height / c.scale};
    const float innerRadius = std::max(0.f, radius * c.scale - insetPx) / c.scale;
    c.gradientFill(p, logical, top, bottom, innerRadius);
}

bool buttonText(Painter& p, UiContext& c, RectF box, std::string_view text, Color ink, bool centered) {
    const float size = c.uiFontSize();
    if (!centered && c.baseDirection == LayoutDirection::Rtl) {
        const float spare = std::max(0.f, box.width - std::ceil(c.width(text, size)));
        box.x += spare;
        box.width -= spare;
    }
    return c.text(p, box, text, ink, size, centered);
}

void chevronDown(Painter& p, UiContext& c, RectF box, Color color) {
    if (c.compactMetrics()) return c.drawChevron(p, box, color);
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

namespace {
<<<<<<< HEAD
gfx::CornerRadii focusRadii(const Widget& owner, float radius) {
    const auto* split = dynamic_cast<const SplitButton*>(owner.parent());
    if (!split || radius <= 0.f) return gfx::CornerRadii::uniform(radius);
    const bool rtl = split->resolvedDirection() == LayoutDirection::Rtl;
    const bool leading = (&owner == &split->primary) != rtl;
    return leading ? gfx::CornerRadii{radius, 0.f, 0.f, radius}
                   : gfx::CornerRadii{0.f, radius, radius, 0.f};
}

gfx::CornerRadii insetCornerRadii(gfx::CornerRadii r, float amount) {
    return {r.tl > 0.f ? std::max(0.f, r.tl - amount) : 0.f,
            r.tr > 0.f ? std::max(0.f, r.tr - amount) : 0.f,
            r.br > 0.f ? std::max(0.f, r.br - amount) : 0.f,
            r.bl > 0.f ? std::max(0.f, r.bl - amount) : 0.f};
}

void dotArc(Painter& p, float cx, float cy, float r, float startAngle, float step,
            float dot, gfx::Rgba8 color) {
    const int count = std::max(1, static_cast<int>(std::floor(1.5707963f * r / step)));
    for (int i = 1; i < count; ++i) {
        const float angle = startAngle + 1.5707963f * float(i) / float(count);
        const float x = std::round(cx + std::cos(angle) * r - dot * 0.5f);
        const float y = std::round(cy + std::sin(angle) * r - dot * 0.5f);
        p.fillRoundedRect({x, y, dot, dot}, {}, color);
    }
}

void dotEdges(Painter& p, RectF box, float corner, float step, float dot, gfx::Rgba8 color) {
    const auto mark = [&](float x, float y) { p.fillRoundedRect({x, y, dot, dot}, {}, color); };
    const float insetX = std::min(corner, box.width * 0.5f);
    const float insetY = std::min(corner, box.height * 0.5f);
    for (float dx = insetX; dx <= box.width - dot - insetX; dx += step) {
        mark(box.x + dx, box.y);
        mark(box.x + dx, box.bottom() - dot);
    }
    const float startY = insetY > 0.f ? insetY : step;
    for (float dy = startY; dy <= box.height - dot - insetY; dy += step) {
        mark(box.x, box.y + dy);
        mark(box.right() - dot, box.y + dy);
    }
}

void dottedFocus(Painter& p, const UiContext& c, const Button& b, Color ink, float radius,
                 bool hasSeparator) {
    if (b.bounds.height < 28.f || b.bounds.width < 34.f) return;
    const float pad = std::round((hasSeparator ? 4.5f : 3.5f) * c.scale);
    const auto box = inset(snapped(c.physical(b.bounds), c.physical(b.clippedBounds)), pad, pad);
    if (!validStrokeBox(box)) return;
    const float dot = std::max(1.f, std::round(c.scale));
    const float step = std::max(2 * dot, std::ceil(std::max(box.width, box.height) / 2048));
    ink.a = 190;
    const auto color = UiContext::rgba(ink);
    const float corner = std::min({std::max(0.f, radius * c.scale - pad),
                                   box.width * 0.5f, box.height * 0.5f});
    dotEdges(p, box, corner, step, dot, color);
    if (corner < step) return;
    const float r = corner - dot * 0.5f;
    dotArc(p, box.x + corner, box.y + corner, r, 3.1415926f, step, dot, color);
    dotArc(p, box.right() - corner, box.y + corner, r, -1.5707963f, step, dot, color);
    dotArc(p, box.right() - corner, box.bottom() - corner, r, 0.f, step, dot, color);
    dotArc(p, box.x + corner, box.bottom() - corner, r, 1.5707963f, step, dot, color);
}
bool hasFieldChrome(SemanticRole role) {
    return role == SemanticRole::ComboBox || role == SemanticRole::SpinBox ||
           role == SemanticRole::TextInput || role == SemanticRole::TextArea;
}

void drawFocusStroke(Painter& p, const UiContext& c, const Widget& owner, RectF bounds,
                     float logicalRadius, Color color, Color separator) {
    const float width = std::max(1.f, std::round(1.5f * c.scale));
    const float radius = std::round(logicalRadius * c.scale);
    const auto box = snapped(c.physical(bounds), c.physical(owner.clippedBounds));
    if (!validStrokeBox(box)) return;
    const auto radii = focusRadii(owner, radius);
    p.strokeRoundedRect(box, radii, width, UiContext::rgba(color));
    if (!separator.a) return;
    const auto inner = inset(box, width, width);
    p.strokeRoundedRect(inner, insetCornerRadii(radii, width),
                        std::max(1.f, std::round(c.scale)), UiContext::rgba(separator));
}
} // namespace

void focusStroke(Painter& p, const UiContext& c, const Widget& owner, RectF bounds,
                 float cornerRadius, Color color, Color separator) {
    drawFocusStroke(p, c, owner, bounds, c.focusRadius(cornerRadius), color, separator);
}
void focusRing(Painter& p, const UiContext& c, const Widget& w, Color color,
               std::optional<float> paintedRadius) {
    if (w.role == SemanticRole::ComboBox) color = tonal(w, c.theme, c.style).ring(color);
    Color separator = clear;
    float radius = c.focusRadius(w.focusCornerRadius);
    if (hasFieldChrome(w.role))
        radius = c.fieldRadius(w.focusCornerRadius, w.bounds.height);
    if (const auto* b = dynamic_cast<const Button*>(&w); b && paintedRadius) {
        if (w.focusCornerRadius == 6) radius = c.compactDesktop() ? 0.f : *paintedRadius;
        if (isPushButton(*b)) {
            const auto a = button(*b, c);
            if (a.dottedFocus && !c.compactDesktop())
                dottedFocus(p, c, *b, a.text, radius, a.focusSeparator.a != 0);
            separator = a.focusSeparator;
        }
    }
    drawFocusStroke(p, c, w, w.bounds, radius, color, separator);
}
} // namespace nuski::ui::chrome
