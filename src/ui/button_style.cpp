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
    return s.checked || s.focused || s.isDefault;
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

Color classicTonalFill(const ThemeTokens& t, Color base, Color tinted, bool pressed) noexcept {
    const auto shade = static_cast<std::uint8_t>(relativeLuminance(t.window) < 0.5 ? 14 : 8);
    if (pressed) tinted = tint(tinted, black, shade);
    if (contrast(t.buttonText, tinted) >= 4.5) return tinted;
    return pressed ? tint(base, black, shade) : base;
}

Color tonalFill(const ThemeTokens& t, const Preset& preset, const ButtonVisualState& s,
                Color brand) noexcept {
    const auto base = blend(t.button, t.window);
    const bool active = s.checked || s.pressed;
    if (!active && !s.hovered)
        return preset.treatment == Treatment::Soft ? tint(base, brand, 22) : base;
    const auto tinted = tint(base, brand, active ? preset.pressTint : preset.hoverTint);
    if (preset.treatment != Treatment::Classic) return tinted;
    return classicTonalFill(t, base, tinted, s.pressed);
}

Color outlineFill(const ThemeTokens& t, const Preset& preset, const ButtonVisualState& s,
                  Color brand) noexcept {
    if (s.pressed || s.checked) return tint(t.surface, brand, preset.pressTint);
    return s.hovered ? tint(t.surface, brand, preset.hoverTint) : clear;
}

Color ghostFill(const ThemeTokens& t, const ButtonVisualState& s, Color brand) noexcept {
    if (s.pressed) return t.surfacePressed;
    if (s.checked) return tint(t.surfacePressed, brand, s.hovered ? 42 : 24);
    return s.hovered ? t.surfaceHover : clear;
}

Color surfaceFill(const ThemeTokens& t, const Preset& preset, const ButtonVisualState& s,
                  Color brand) noexcept {
    const bool filled = s.variant == ButtonVariant::Tonal || solidVariant(s.variant);
    const bool outline = preset.treatment == Treatment::Outline;
    if (!s.enabled) return filled && !outline ? t.surfaceSunken : clear;
    if (outline) return outlineFill(t, preset, s, brand);
    if (filled) return tonalFill(t, preset, s, brand);
    return ghostFill(t, s, brand);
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
    if (s.variant == ButtonVariant::Ghost || s.variant == ButtonVariant::AccentText)
        return (s.enabled && s.focused) ? 2 : 0;
    if (s.enabled && emphasized(s)) return 2;
    return 1;
}

Color preferredBoundaryColor(const ThemeTokens& t, const Preset& preset,
                             const ButtonVisualState& s, Color brand) noexcept {
    const bool outlined = preset.treatment == Treatment::Outline && s.variant != ButtonVariant::Tonal;
    const bool branded = outlined || (s.enabled && (s.focused || s.isDefault));
    return branded ? brand : t.borderStrong;
}

void resolveBoundary(ButtonAppearance& a, const ThemeTokens& t, const Preset& preset,
                     const ButtonVisualState& s, Color brand, float forcedWidth = -1.f) noexcept {
    a.borderWidth = forcedWidth >= 0.f ? forcedWidth : strokeWidth(s);
    if (!s.enabled && !a.fill.a) {
        a.border = t.border;
        return;
    }
    const auto preferred = preferredBoundaryColor(t, preset, s, brand);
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
    if (a.focusSeparator.a && (contrast(a.focusSeparator, a.focusRing) < 3 ||
                               contrast(a.focusSeparator, a.fill) < 3 ||
                               contrast(a.focusSeparator, a.gradientTop) < 3))
        a.focusSeparator = clear;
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

ButtonVisualState normalizedState(ButtonVisualState s) noexcept {
    if (!s.enabled || s.loading) s.hovered = s.pressed = false;
    return s;
}

Color brandInk(const ThemeTokens& t, bool danger) noexcept {
    return danger ? t.onDanger : t.onAccent;
}

ButtonAppearance standardAppearance(const ThemeTokens& t, const ThemeStyle& style,
                                    ButtonVisualState s, float arrangedHeight) noexcept {
    const auto& preset = presetFor(style.buttonStyle);
    const bool danger = s.variant == ButtonVariant::Danger;
    const Color brand = danger ? t.danger : t.accent;
    const bool solid = solidButton(preset, s);
    const auto ink = solid ? brandInk(t, danger) : surfaceInk(t, s);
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

std::uint8_t presetTint(ButtonStylePreset type, const ButtonVisualState& s) noexcept {
    if (s.pressed) return type == ButtonStylePreset::Soft ? 64 : 48;
    if (s.hovered) return type == ButtonStylePreset::Soft ? 40 : 24;
    return type == ButtonStylePreset::Soft ? 28 : 8;
}

Color mattePresetFill(ButtonStylePreset type, Color current, const ThemeTokens& t,
                      Color brand, const ButtonVisualState& s) noexcept {
    if (!current.a) return current;
    if (type == ButtonStylePreset::Soft) return tint(t.surface, brand, presetTint(type, s));
    if (type == ButtonStylePreset::ModernFlat) return tint(current, t.text, 5);
    if (type == ButtonStylePreset::Pill) return tint(current, brand, 10);
    if (type == ButtonStylePreset::Square) return tint(current, t.text, 4);
    if (type == ButtonStylePreset::Compact) return tint(current, t.window, 16);
    return current;
}

Color outlinePresetFill(const ThemeTokens& t, const ButtonVisualState& s, Color brand) noexcept {
    if (s.pressed || s.checked) return tint(t.surface, brand, 72);
    if (s.hovered) return tint(t.surface, brand, 36);
    return clear;
}

bool accentChecked(const ButtonVisualState& s) noexcept {
    return s.enabled && s.checked && s.variant == ButtonVariant::Tonal;
}

Color solidLikeFill(const ThemeTokens& t, const ButtonVisualState& s, bool danger) noexcept {
    const Color brand = danger ? t.danger : t.accent;
    return solidFill(s, brand, brandInk(t, danger));
}

Color styledFill(ButtonStylePreset type, const ThemeTokens& t, const ButtonVisualState& s,
                 Color current, bool danger) noexcept {
    if (!s.enabled) return current;
    if (type == ButtonStylePreset::Outline) return outlinePresetFill(t, s, danger ? t.danger : t.accent);
    if (solidVariant(s.variant) || accentChecked(s)) return solidLikeFill(t, s, danger);
    return mattePresetFill(type, current, t, danger ? t.danger : t.accent, s);
}

Color readableStyledInk(Color ink, const ButtonAppearance& a, const ThemeTokens& t) noexcept {
    if (!a.fill.a) return readableInk(ink, a.fill, t);
    return ensureContrastOnAll(ink, std::array{a.fill, a.gradientTop}, 4.5);
}

struct GradientAlphas {
    std::uint8_t top, bottom;
};

GradientAlphas sculptedAlphas(bool pressed, bool dark) noexcept {
    if (pressed) return {static_cast<std::uint8_t>(dark ? 24 : 18), static_cast<std::uint8_t>(dark ? 10 : 6)};
    return {static_cast<std::uint8_t>(dark ? 14 : 18), static_cast<std::uint8_t>(dark ? 16 : 10)};
}

void applySculptedGradient(ButtonAppearance& a, bool pressed, bool dark, Color ink) noexcept {
    if (!a.fill.a) return;
    const Color base = a.fill;
    const auto alphas = sculptedAlphas(pressed, dark);
    const Color topInk = pressed ? black : white;
    constexpr std::array damping{1.0, 0.75, 0.5, 0.25, 0.0};
    for (const double amplitude : damping) {
        const auto topAmount = static_cast<std::uint8_t>(std::lround(alphas.top * amplitude));
        const auto bottomAmount = static_cast<std::uint8_t>(std::lround(alphas.bottom * amplitude));
        const Color top = tint(base, topInk, topAmount);
        const Color bottom = tint(base, black, bottomAmount);
        if (contrast(top, ink) < 4.5 || contrast(bottom, ink) < 4.5) continue;
        a.gradientTop = top;
        a.fill = bottom;
        return;
    }
}

float sculptedRadius(ButtonStylePreset type, float radius) noexcept {
    if (type == ButtonStylePreset::Classic) return 5.f;
    if (type == ButtonStylePreset::Soft) return 8.f;
    if (type == ButtonStylePreset::Compact) return 3.f;
    if (type == ButtonStylePreset::ModernFlat) return 4.f;
    return radius;
}

bool sculptedGradient(ButtonStylePreset type, bool solidLike) noexcept {
    if (type == ButtonStylePreset::ModernFlat || type == ButtonStylePreset::Outline) return false;
    return type != ButtonStylePreset::Soft || solidLike;
}

void finalizeSculptedInk(ButtonAppearance& a, const ThemeTokens& t, Color ink, bool enabled) noexcept {
    if (!enabled) {
        a.text = t.textDisabled;
        return;
    }
    a.text = readableStyledInk(ink, a, t);
}

bool usesSculptedPressSheen(const ThemeStyle& style, const ButtonVisualState& s,
                            bool solidLike) noexcept {
    return s.enabled && sculptedGradient(style.buttonStyle, solidLike) &&
           (s.variant == ButtonVariant::Tonal || solidLike);
}

void applySculpted(ButtonAppearance& a, const ThemeTokens& t, const ThemeStyle& style,
                   const Preset& preset, const ButtonVisualState& s, bool danger) noexcept {
    const bool solidLike = s.enabled && (solidVariant(s.variant) || accentChecked(s));
    const Color brand = danger ? t.danger : t.accent;
    a.radius = sculptedRadius(style.buttonStyle, a.radius);
    auto fillState = s;
    if (usesSculptedPressSheen(style, s, solidLike)) fillState.pressed = false;
    const auto baseFill = surfaceFill(t, preset, fillState, brand);
    a.fill = styledFill(style.buttonStyle, t, fillState, baseFill, danger);
    a.gradientTop = a.fill;
    finalizeSculptedInk(a, t, solidLike ? brandInk(t, danger) : surfaceInk(t, s), s.enabled);
    if (s.enabled && sculptedGradient(style.buttonStyle, solidLike))
        applySculptedGradient(a, s.pressed, relativeLuminance(t.window) < 0.5, a.text);
    const float width = style.buttonStyle == ButtonStylePreset::Outline ? 1.5f : -1.f;
    resolveBoundary(a, t, preset, s, brand, width);
    a.dottedFocus = a.checkedIndicator = false;
    resolveFocus(a, t, solidLike);
}

void applyFlat(ButtonAppearance& a, const ThemeTokens& t, const ThemeStyle& style,
               const Preset& preset, const ButtonVisualState& s, bool danger) noexcept {
    const bool solidLike = s.enabled && (solidVariant(s.variant) || accentChecked(s));
    a.fill = styledFill(style.buttonStyle, t, s, a.fill, danger);
    a.gradientTop = a.fill;
    const auto ink = solidLike ? brandInk(t, danger) : surfaceInk(t, s);
    a.text = s.enabled ? readableStyledInk(ink, a, t) : t.textDisabled;
    float width = style.buttonStyle == ButtonStylePreset::Outline ? 1.f : strokeWidth(s);
    if (solidLike && s.variant != ButtonVariant::Ghost && s.variant != ButtonVariant::AccentText) width = 1.f;
    resolveBoundary(a, t, preset, s, danger ? t.danger : t.accent, width);
    a.dottedFocus = false;
    a.checkedIndicator = false;
    resolveFocus(a, t, solidLike);
}

Color minimalRestFill(ButtonStylePreset type, const ThemeTokens& t, Color brand) noexcept {
    if (type == ButtonStylePreset::Soft) return tint(t.surface, brand, 12);
    if (type == ButtonStylePreset::ModernFlat) return tint(t.surface, t.text, 4);
    if (type == ButtonStylePreset::Square) return tint(t.surface, t.text, 3);
    if (type == ButtonStylePreset::Compact) return tint(t.surface, t.window, 12);
    return t.surface;
}

bool plainVariant(ButtonVariant variant) noexcept {
    return variant == ButtonVariant::Ghost || variant == ButtonVariant::AccentText;
}

Color minimalStateFill(const ThemeTokens& t, const ButtonVisualState& s, Color brand,
                       ButtonStylePreset type) noexcept {
    if (s.pressed) return t.surfacePressed;
    if (s.hovered) return t.surfaceHover;
    if (s.checked) return tint(t.surface, brand, 18);
    return plainVariant(s.variant) ? clear : minimalRestFill(type, t, brand);
}

Color minimalFill(ButtonStylePreset type, const ThemeTokens& t, const ButtonVisualState& s,
                  bool danger) noexcept {
    const Color brand = danger ? t.danger : t.accent;
    if (!s.enabled) return plainVariant(s.variant) ? clear : t.surfaceSunken;
    if (solidVariant(s.variant)) return solidLikeFill(t, s, danger);
    if (type == ButtonStylePreset::Outline) return outlinePresetFill(t, s, brand);
    return minimalStateFill(t, s, brand, type);
}

float minimalStrokeWidth(ButtonStylePreset type, const ButtonVisualState& s) noexcept {
    if (plainVariant(s.variant) && !(s.enabled && emphasized(s))) return 0.f;
    const bool hairline = type == ButtonStylePreset::Outline || s.variant == ButtonVariant::Outline;
    return hairline ? 1.f : 0.75f;
}

void applyMinimal(ButtonAppearance& a, const ThemeTokens& t, const ThemeStyle& style,
                  const Preset& preset, const ButtonVisualState& s, bool danger) noexcept {
    const bool solid = s.enabled && solidVariant(s.variant);
    const Color brand = danger ? t.danger : t.accent;
    a.fill = minimalFill(style.buttonStyle, t, s, danger);
    a.gradientTop = a.fill;
    const auto ink = solid ? brandInk(t, danger) : surfaceInk(t, s);
    a.text = s.enabled ? readableStyledInk(ink, a, t) : t.textDisabled;
    resolveBoundary(a, t, preset, s, brand, minimalStrokeWidth(style.buttonStyle, s));
    a.dottedFocus = false;
    a.checkedIndicator = s.enabled && s.checked;
    resolveFocus(a, t, solid);
}

float highContrastStrokeWidth(const ButtonVisualState& s) noexcept {
    if (plainVariant(s.variant) && !(s.enabled && (emphasized(s) || s.hovered))) return 0.f;
    return emphasized(s) ? 2.f : 1.5f;
}

void applyHighContrast(ButtonAppearance& a, const ThemeTokens& t, const ThemeStyle& style,
                       const Preset& preset, const ButtonVisualState& s, bool danger) noexcept {
    const bool solidLike = s.enabled && (solidVariant(s.variant) || accentChecked(s));
    const Color brand = danger ? t.danger : t.accent;
    a.fill = styledFill(style.buttonStyle, t, s, a.fill, danger);
    a.gradientTop = a.fill;
    const auto ink = solidLike ? brandInk(t, danger) : surfaceInk(t, s);
    a.text = s.enabled ? readableStyledInk(ink, a, t) : t.textDisabled;
    resolveBoundary(a, t, preset, s, brand, highContrastStrokeWidth(s));
    a.dottedFocus = true;
    a.checkedIndicator = false;
    resolveFocus(a, t, solidLike);
}

void applyInterfaceStyle(ButtonAppearance& a, const ThemeTokens& t, const ThemeStyle& style,
                         const ButtonVisualState& s) noexcept {
    const auto& preset = presetFor(style.buttonStyle);
    const bool danger = s.variant == ButtonVariant::Danger;
    a.borderSeparator = a.focusSeparator = clear;
    if (style.interfaceStyle == InterfaceStyle::Sculpted) applySculpted(a, t, style, preset, s, danger);
    else if (style.interfaceStyle == InterfaceStyle::Flat) applyFlat(a, t, style, preset, s, danger);
    else if (style.interfaceStyle == InterfaceStyle::Minimal) applyMinimal(a, t, style, preset, s, danger);
    else if (style.interfaceStyle == InterfaceStyle::HighContrast) applyHighContrast(a, t, style, preset, s, danger);
}
} // namespace

ButtonMetrics resolveButtonMetrics(ButtonStylePreset style) noexcept {
    return presetFor(style).metrics;
}

ButtonMetrics resolveButtonMetrics(ButtonStylePreset style, const ThemeStyle& themeStyle) noexcept {
    const auto metrics = resolveButtonMetrics(style);
    if (themeStyle.density == UiDensity::Compact) {
        if (style == ButtonStylePreset::Compact) return {23, 21, 7, 5, metrics.radius};
        if (style == ButtonStylePreset::Pill) return {25, 23, 13, 10, metrics.radius};
        return {25, 23, 9, 7, metrics.radius};
    }
    if (themeStyle.density != UiDensity::Comfortable) return metrics;
    return {metrics.height + 4, metrics.compactHeight + 4,
            metrics.padding + 4, metrics.compactPadding + 4, metrics.radius};
}

ButtonAppearance resolveButtonAppearance(const ThemeTokens& t, const ThemeStyle& style,
                                         const ButtonVisualState& state, float arrangedHeight) noexcept {
    const auto s = normalizedState(state);
    auto a = standardAppearance(t, style, s, arrangedHeight);
    if (style.interfaceStyle != InterfaceStyle::Standard) applyInterfaceStyle(a, t, style, s);
    return a;
}

} // namespace nuski::ui
