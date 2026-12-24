// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "chrome.h"
#include <nuski/ui/icons.h>

#include <algorithm>
#include <array>

namespace nuski::ui {
void UiContext::setCompactDesktop(bool enabled) {
    if (compactDesktop_ == enabled) return;
    compactDesktop_ = enabled;
    invalidateRetained();
    if (window) window->requestFrame();
}

// Filled paths keep the ends flat and the join sharp at fractional display scales.
// Each context caches the rasterized masks, independent of the current tint.
void UiContext::drawChevron(Painter& p, RectF slot, Color ink, Chevron direction) {
    auto& mask = direction == Chevron::Up ? upChevron_ :
                 direction == Chevron::Right ? rightChevron_ : downChevron_;
    if (!mask) {
        const auto key = direction == Chevron::Up ? "up" : direction == Chevron::Right ? "right" : "down";
        mask.setProvider(std::string("nuski/desktop/") + key, [direction](unsigned px) {
            constexpr auto down = "<svg viewBox='0 0 12 12'><path fill='white' d='M1 4 L2.3 2.7 L6 6.4 L9.7 2.7 L11 4 L6 9 Z'/></svg>";
            constexpr auto up = "<svg viewBox='0 0 12 12'><path fill='white' d='M1 8 L2.3 9.3 L6 5.6 L9.7 9.3 L11 8 L6 3 Z'/></svg>";
            constexpr auto right = "<svg viewBox='0 0 12 12'><path fill='white' d='M4 1 L2.7 2.3 L6.4 6 L2.7 9.7 L4 11 L9 6 Z'/></svg>";
            return icons::render(direction == Chevron::Up ? up : direction == Chevron::Right ? right : down, px);
        });
    }
    const auto size = std::min({12.f, slot.width, slot.height});
    mask.draw(p, *this, {slot.x + (slot.width - size) / 2, slot.y + (slot.height - size) / 2,
                         size, size}, ink);
}

namespace chrome {
namespace {
constexpr Color white{255, 255, 255};
constexpr Color black{};

Color tint(Color base, Color ink, std::uint8_t alpha) {
    ink.a = alpha;
    return blend(ink, base);
}

Color withAlpha(Color color, std::uint8_t alpha) {
    color.a = alpha;
    return color;
}

bool distinct(Color a, Color b) {
    return std::abs(int(a.r) - int(b.r)) + std::abs(int(a.g) - int(b.g)) +
           std::abs(int(a.b) - int(b.b)) >= 18;
}

struct FaceGradient {
    Color top, bottom;
};

FaceGradient desktopGradient(Color base, bool dark, bool active) {
    if (active)
        return {tint(base, black, dark ? 24 : 20), tint(base, dark ? black : white, dark ? 4 : 8)};
    return {tint(base, white, dark ? 18 : 42), tint(base, black, dark ? 14 : 10)};
}

Color desktopRestEdge(Color base, const ThemeTokens& t, bool dark) {
    if (dark) return tint(base, white, 38);
    if (contrast(t.border, base) >= 1.35 || contrast(t.border, t.window) >= 1.35) return t.border;
    return tint(base, black, 52);
}

Color desktopHighlightRim(Color edge, const ThemeTokens& t, bool dark, bool active) {
    Color accent = t.accent;
    if (dark && relativeLuminance(accent) <= relativeLuminance(edge))
        accent = tint(accent, t.text, 128);
    const auto strength = static_cast<std::uint8_t>(active ? 165 : 210);
    const Color blended = blend(withAlpha(accent, strength), edge);
    if (distinct(blended, edge)) return blended;
    return tint(edge, dark ? white : black, 48);
}

Color desktopTonalBase(const ThemeTokens& t, bool dark, bool hot, bool active) {
    if (active) return tint(tint(t.button, t.accent, 18), black, dark ? 26 : 20);
    if (!hot) return t.button;
    const Color lifted = tint(t.button, white, dark ? 16 : 20);
    return tint(lifted, t.accent, 26);
}
} // namespace

ControlSurface desktopFace(const Widget& w, const ThemeTokens& t) {
    if (!w.interactive()) {
        const Color muted = blend(withAlpha(t.window, 100), t.button);
        return {muted, t.divider, muted, muted};
    }
    const bool active = w.states.pressed || w.states.expanded;
    const bool hot = w.hovered && !active;
    const bool dark = relativeLuminance(t.button) < 0.32;
    const Color base = desktopTonalBase(t, dark, hot, active);
    const auto [top, bottom] = desktopGradient(base, dark, active);
    const Color edge = desktopRestEdge(base, t, dark);
    const Color rim = (hot || active) ? desktopHighlightRim(edge, t, dark, active) : edge;
    return {base, rim, top, bottom};
}

ButtonAppearance desktopButton(const Button& b, const UiContext& c) {
    const ThemeStyle style{ButtonStylePreset::Square, InterfaceStyle::Desktop, c.style.density};
    const ButtonVisualState state{b.variant, b.buttonSize, b.interactive(), b.hovered,
                                  b.states.pressed || b.states.expanded,
                                  b.states.checked || b.states.selected,
                                  false, b.isDefault, b.loading()};
    auto a = resolveButtonAppearance(c.theme, style, state, b.bounds.height);
    a.radius = 0.f;
    return a;
}

void desktopCombo(Painter& p, UiContext& c, ComboBox& w) {
    const auto& t = c.theme;
    const auto b = w.bounds;
    const float radius = c.fieldRadius(4.f, b.height);
    const bool rtl = w.resolvedDirection() == LayoutDirection::Rtl;
    const float width = std::min(21.f, b.width);
    const RectF slot{rtl ? b.x : b.right() - width, b.y, width, b.height};
    auto label = inset(b, 6, 0);
    if (rtl) label.x += width;
    label.width = std::max(0.f, label.width - width);
    const auto ink = w.interactive() ? t.text : t.textDisabled;
    const auto face = desktopFace(w, t);
    c.fill(p, b, t.surface, radius);
    if (radius > 0.f) p.pushClip(c.physical(b), gfx::CornerRadii::uniform(radius * c.scale));
    c.gradientFill(p, slot, face.top, face.bottom);
    c.fill(p, {rtl ? slot.right() - 1 : slot.x, b.y, 1, b.height}, face.rim);
    if (radius > 0.f) p.popClip();
    c.outline(p, b, face.rim, radius);
    w.textTruncated = buttonText(p, c, label, w.value, ink);
    c.drawChevron(p, slot, ensureContrastOnAll(ink, std::array{face.top, face.bottom}, 3.0));
}

void desktopCheck(Painter& p, UiContext& c, ToggleSwitch& w) {
    const auto& t = c.theme;
    const auto b = w.bounds;
    const float radius = c.controlRadius(2.f);
    const bool rtl = w.resolvedDirection() == LayoutDirection::Rtl;
    const RectF check{rtl ? b.right() - 16 : b.x + 2, b.y + (b.height - 14) / 2, 14, 14};
    const auto accent = w.interactive() ? t.accent : t.textDisabled;
    c.surface(p, check, w.states.checked ? accent : t.surface, radius, w.hovered ? accent : t.border);
    if (w.states.checked) {
        const auto r = c.physical(check);
        const auto ink = c.rgba(ensureContrast(t.onAccent, accent));
        const gfx::Vec2 mid{r.x + 6 * c.scale, r.y + 10 * c.scale};
        p.drawCapsule({r.x + 3 * c.scale, r.y + 7 * c.scale}, mid, 1.5f * c.scale, ink);
        p.drawCapsule(mid, {r.x + 11 * c.scale, r.y + 4 * c.scale}, 1.5f * c.scale, ink);
    }
    const RectF label{rtl ? b.x : b.x + 21, b.y, std::max(0.f, b.width - 21), b.height};
    w.textTruncated = w.showLabel && buttonText(p, c, label, w.accessibleName,
                                               w.interactive() ? t.text : t.textDisabled);
}
} // namespace chrome
} // namespace nuski::ui
