// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/ui/button_style.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <span>

namespace nuski::ui {
namespace {
constexpr Color clear{0, 0, 0, 0};
constexpr Color white{255, 255, 255};
constexpr Color black{};

enum class Treatment { Classic, Flat, Soft, Outline };

struct Preset {
    ButtonMetrics metrics;
    Treatment treatment;
    std::uint8_t hoverTint, pressTint;
};

constexpr std::array presets{
    Preset{{34, 30, 14, 12, 6}, Treatment::Classic, 33, 33},
    Preset{{34, 30, 14, 12, 4}, Treatment::Flat, 24, 48},
    Preset{{36, 32, 16, 14, 10}, Treatment::Soft, 40, 64},
    Preset{{36, 32, 20, 16, 18}, Treatment::Flat, 32, 56},
    Preset{{34, 30, 12, 10, 0}, Treatment::Flat, 24, 48},
    Preset{{34, 30, 14, 12, 6}, Treatment::Outline, 22, 44},
    Preset{{28, 26, 10, 9, 3}, Treatment::Flat, 24, 48},
};

const Preset& presetFor(ButtonStylePreset style) noexcept {
    const auto index = static_cast<std::size_t>(style);
    return presets[index < presets.size() ? index : 0];
}

Color tint(Color base, Color ink, std::uint8_t alpha) noexcept {
    ink.a = alpha;
    return blend(ink, base);
}

double boundaryScore(Color color, Color fill, Color window) noexcept {
    return std::min(contrast(color, fill), contrast(color, window));
}

// A stroke between two luminances needs a 3:1 ratio on each side, hence 9:1
// between the endpoints. Otherwise only a darker or lighter stroke can work.
bool needsSeparator(Color fill, Color host) noexcept {
    return contrast(fill, host) < 9 && boundaryScore(black, fill, host) < 3 &&
           boundaryScore(white, fill, host) < 3;
}

Color boundary(Color preferred, Color fill, const ThemeTokens& t) noexcept {
    if (preferred.a == 255 && boundaryScore(preferred, fill, t.window) >= 3) return preferred;
    if (t.text.a == 255 && boundaryScore(t.text, fill, t.window) >= 3) return t.text;
    const double dark = boundaryScore(black, fill, t.window);
    const double light = boundaryScore(white, fill, t.window);
    if (std::max(dark, light) >= 3) return dark >= light ? black : white;
    return ensureContrastOnAll(preferred, std::array{fill, t.window}, 3);
}

bool emphasized(const ButtonVisualState& s) noexcept {
    return s.pressed || s.checked || s.focused || s.isDefault;
}

bool solidVariant(ButtonVariant variant) noexcept {
    return variant == ButtonVariant::Primary || variant == ButtonVariant::Danger;
}

bool solidButton(const Preset& preset, const ButtonVisualState& s) noexcept {
    return s.enabled && solidVariant(s.variant) && preset.treatment != Treatment::Soft &&
           preset.treatment != Treatment::Outline;
}

Color solidFill(const ButtonVisualState& s, Color brand, Color ink) noexcept {
    if (!s.hovered && !s.pressed) return brand;
    const auto tinted = tint(brand, ink, s.pressed ? 36 : 18);
    return ensureContrast(tinted, ink);
}

Color tonalFill(const ThemeTokens& t, const Preset& preset, const ButtonVisualState& s,
                Color brand) noexcept {
    const auto base = blend(t.button, t.window);
    const bool active = s.checked || s.pressed;
    if (!active && !s.hovered)
        return preset.treatment == Treatment::Soft ? tint(base, brand, 22) : base;
    const auto tinted = tint(base, brand, active ? preset.pressTint : preset.hoverTint);
    if (preset.treatment == Treatment::Classic && contrast(t.buttonText, tinted) < 4.5) return base;
    return tinted;
}

Color outlineFill(const ThemeTokens& t, const Preset& preset, const ButtonVisualState& s,
                  Color brand) noexcept {
    if (s.pressed || s.checked) return tint(t.surface, brand, preset.pressTint);
    return s.hovered ? tint(t.surface, brand, preset.hoverTint) : clear;
}

Color surfaceFill(const ThemeTokens& t, const Preset& preset, const ButtonVisualState& s,
                  Color brand) noexcept {
    const bool filled = s.variant == ButtonVariant::Tonal || solidVariant(s.variant);
    const bool outline = preset.treatment == Treatment::Outline;
    if (!s.enabled) return filled && !outline ? t.surfaceSunken : clear;
    if (outline) return outlineFill(t, preset, s, brand);
    if (filled) return tonalFill(t, preset, s, brand);
    if (s.pressed) return t.surfacePressed;
    if (s.checked) return t.selection;
    return s.hovered ? t.surfaceHover : clear;
}

Color surfaceInk(const ThemeTokens& t, const ButtonVisualState& s) noexcept {
    if (s.variant == ButtonVariant::Tonal) return t.buttonText;
    if (s.variant == ButtonVariant::Danger) return t.danger;
    if (s.variant == ButtonVariant::AccentText) return s.hovered ? t.linkHover : t.link;
    if (s.variant == ButtonVariant::Primary || s.checked) return t.link;
    return t.text;
}

Color readableInk(Color ink, Color fill, const ThemeTokens& t) noexcept {
    if (fill.a) return ensureContrast(blend(ink, fill), fill);
    return ensureContrastOnAll(ink, std::array{t.window, t.surface, t.surfaceRaised, t.surfaceSunken,
                                              t.surfaceHover, t.surfacePressed, t.alternateBase});
}

float strokeWidth(const ButtonVisualState& s) noexcept {
    if (s.enabled && emphasized(s)) return 2;
    if (s.variant == ButtonVariant::Ghost || s.variant == ButtonVariant::AccentText) return 0;
    return 1;
}

void resolveBoundary(ButtonAppearance& a, const ThemeTokens& t, const Preset& preset,
                     const ButtonVisualState& s, Color brand) noexcept {
    a.borderWidth = strokeWidth(s);
    if (!s.enabled && !a.fill.a) {
        a.border = t.border;
        return;
    }
    const bool outlined = preset.treatment == Treatment::Outline && s.variant != ButtonVariant::Tonal;
    const auto preferred = a.borderWidth == 2 || outlined ? brand : t.borderStrong;
    if (a.fill.a && needsSeparator(a.fill, t.window)) {
        a.border = readableText(t.window);
        a.borderSeparator = readableText(a.fill);
    } else if (a.fill.a) {
        a.border = boundary(preferred, a.fill, t);
    } else {
        a.border = ensureContrastOnAll(preferred, std::array{t.window, t.surface, t.surfaceRaised,
                                                            t.surfaceSunken, t.alternateBase}, 3);
    }
}

void resolveFocus(ButtonAppearance& a, const ThemeTokens& t, bool solid) noexcept {
    const std::array surfaces{t.window, t.surface, t.surfaceRaised, t.surfaceSunken, t.alternateBase, a.fill};
    const auto hosts = std::span(surfaces).first<5>();
    if (!a.fill.a) {
        a.focusRing = ensureContrastOnAll(t.focusRing, hosts, 3);
        return;
    }
    bool separate = std::ranges::any_of(hosts, [&](Color host) {
        return needsSeparator(a.fill, host);
    });
    if (!separate) {
        a.focusRing = ensureContrastOnAll(t.focusRing, surfaces, 3);
        // A mixed light/dark palette can pass each pair but lack a common stroke.
        separate = std::ranges::any_of(surfaces, [&](Color bg) { return contrast(a.focusRing, bg) < 3; });
    }
    if (separate) a.focusRing = ensureContrastOnAll(t.focusRing, hosts, 3);
    if (solid || separate)
        a.focusSeparator = ensureContrastOnAll(t.surface, std::array{a.focusRing, a.fill, a.gradientTop}, 3);
}

Color gradientTop(const ButtonAppearance& a, Treatment treatment, bool solid, bool pressed) noexcept {
    if (!solid || treatment != Treatment::Classic) return a.fill;
    return ensureContrast(tint(a.fill, a.text, pressed ? 4 : 13), a.text);
}

float radiusFor(ButtonStylePreset style, ButtonSize size, float height) noexcept {
    const auto& metrics = presetFor(style).metrics;
    if (!(height > 0 && std::isfinite(height)))
        height = size == ButtonSize::Compact ? metrics.compactHeight : metrics.height;
    return style == ButtonStylePreset::Pill ? height / 2 : std::min(metrics.radius, height / 2);
}
} // namespace

ButtonMetrics resolveButtonMetrics(ButtonStylePreset style) noexcept {
    return presetFor(style).metrics;
}

ButtonAppearance resolveButtonAppearance(const ThemeTokens& t, const ThemeStyle& style,
                                         const ButtonVisualState& state, float arrangedHeight) noexcept {
    const auto& preset = presetFor(style.buttonStyle);
    auto s = state;
    if (!s.enabled || s.loading) s.hovered = s.pressed = false;
    const bool danger = s.variant == ButtonVariant::Danger;
    const Color brand = danger ? t.danger : t.accent;
    const bool solid = solidButton(preset, s);
    const auto ink = solid ? (danger ? t.onDanger : t.onAccent) : surfaceInk(t, s);
    ButtonAppearance a{};
    a.radius = radiusFor(style.buttonStyle, s.size, arrangedHeight);
    a.fill = solid ? solidFill(s, brand, ink) : surfaceFill(t, preset, s, brand);
    a.text = s.enabled ? readableInk(ink, a.fill, t) : t.textDisabled;
    resolveBoundary(a, t, preset, s, brand);
    a.dottedFocus = preset.treatment == Treatment::Classic;
    a.gradientTop = gradientTop(a, preset.treatment, solid, s.pressed);
    a.checkedIndicator = s.enabled && s.checked;
    resolveFocus(a, t, solid);
    return a;
}

} // namespace nuski::ui
