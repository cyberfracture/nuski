// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/gfx/software_backend.h>
#include <nuski/ui/data_views.h>
#include <nuski/ui/desktop_controls.h>
#include <nuski/ui/dsl.h>
#include <nuski/ui/overlays.h>
#include <nuski/ui/rich_controls.h>
#include <nuski/ui/text_controls.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <source_location>
#include <stdexcept>

namespace {
using namespace nuski;
using namespace nuski::ui;
using Preset = ButtonStylePreset;

constexpr std::array presets{Preset::Classic, Preset::ModernFlat, Preset::Soft, Preset::Pill,
                             Preset::Square, Preset::Outline, Preset::Compact};
constexpr std::array variants{ButtonVariant::Primary, ButtonVariant::Tonal, ButtonVariant::Ghost,
                              ButtonVariant::Danger, ButtonVariant::Outline, ButtonVariant::AccentText};
constexpr std::array states{
    ButtonVisualState{}, ButtonVisualState{.hovered = true}, ButtonVisualState{.pressed = true},
    ButtonVisualState{.checked = true}, ButtonVisualState{.focused = true},
    ButtonVisualState{.isDefault = true}, ButtonVisualState{.loading = true},
    ButtonVisualState{.enabled = false}, ButtonVisualState{.hovered = true, .pressed = true, .focused = true},
    ButtonVisualState{.checked = true, .focused = true, .loading = true},
};

void check(bool ok, std::source_location at = std::source_location::current()) {
    if (!ok) throw std::runtime_error(std::string(at.file_name()) + ":" + std::to_string(at.line()));
}

void exactContrast() {
    // No neutral RGB8 gray can reach 4.58 against both ends of the scale.
    const Color black{}, white{255, 255, 255};
    const std::array hosts{white, black, white};
    const auto result = ensureContrastOnAll(white, hosts, 4.58);
    check(contrast(result, black) >= 4.58 && contrast(result, white) >= 4.58);
    const auto best = ensureContrastOnAll(white, hosts, 7);
    check(std::min(contrast(best, white), contrast(best, black)) > std::sqrt(21.) - 0.00001);
    check(ensureContrastOnAll(result, hosts) == result);
    check(ensureContrastOnAll(result, {}) == result);
}

bool isSelfBoundedSolid(const ThemeTokens& t, const ButtonAppearance& a, const ButtonVisualState& state,
                        bool interfaceStyled, bool highContrast) {
    if (highContrast || state.focused || a.fill.a != 255 || contrast(a.fill, t.window) < 3.0) return false;
    if (state.variant == ButtonVariant::Primary || state.variant == ButtonVariant::Danger) return true;
    return interfaceStyled && state.checked && state.variant == ButtonVariant::Tonal;
}

void verifyBorderContrast(const ThemeTokens& t, const ButtonAppearance& a) {
    check(contrast(a.border, t.window) >= 3);
    if (a.borderSeparator.a) {
        check(contrast(a.border, a.borderSeparator) >= 3);
        check(contrast(a.borderSeparator, a.fill) >= 3);
        check(contrast(a.borderSeparator, a.gradientTop) >= 3);
        return;
    }
    if (a.fill.a == 255) {
        check(contrast(a.border, a.fill) >= 3);
        return;
    }
    for (auto host : {t.window, t.surface, t.surfaceRaised, t.surfaceSunken, t.alternateBase})
        check(contrast(a.border, blend(a.fill, host)) >= 3);
}

void verifyBoundary(const ThemeTokens& t, const ButtonAppearance& a, const ButtonVisualState& state,
                    bool interfaceStyled = false, bool highContrast = false) {
    if (!state.enabled && !a.fill.a) {
        if (interfaceStyled) return;
        const bool plain = state.variant == ButtonVariant::Ghost || state.variant == ButtonVariant::AccentText;
        check(a.border == t.border && a.borderWidth == (plain ? 0 : 1));
        return;
    }
    if (isSelfBoundedSolid(t, a, state, interfaceStyled, highContrast)) {
        check(a.borderSeparator.a == 0);
        return;
    }
    verifyBorderContrast(t, a);
}

void verifyAppearance(const ThemeTokens& t, const ButtonAppearance& a, const ButtonVisualState& state,
                      bool interfaceStyled = false, bool highContrast = false) {
    verifyBoundary(t, a, state, interfaceStyled, highContrast);
    for (auto host : {t.window, t.surface, t.surfaceRaised, t.surfaceSunken, t.alternateBase}) {
        const auto fill = blend(a.fill, host);
        check(contrast(a.text, fill) >= 4.5);
        check(contrast(a.text, blend(a.gradientTop, host)) >= 4.5);
        check(contrast(a.focusRing, host) >= 3);
    }
    if (a.focusSeparator.a) {
        check(contrast(a.focusSeparator, a.focusRing) >= 3);
        check(contrast(a.focusSeparator, a.fill) >= 3);
        check(contrast(a.focusSeparator, a.gradientTop) >= 3);
    } else if (a.fill.a == 255) {
        check(contrast(a.focusRing, a.fill) >= 3);
    } else if (a.fill.a > 0) {
        for (auto host : {t.window, t.surface, t.surfaceRaised, t.surfaceSunken, t.alternateBase})
            check(contrast(a.focusRing, blend(a.fill, host)) >= 3);
    }
}

void verifyBrand(const ThemeTokens& t, Preset preset, const ButtonVisualState& s,
                 const ButtonAppearance& a) {
    if (!s.enabled || s.hovered || s.pressed) return;
    if (preset == Preset::Soft || preset == Preset::Outline) return;
    if (s.variant == ButtonVariant::Primary) check(a.fill == t.accent);
    if (s.variant == ButtonVariant::Danger) check(a.fill == t.danger);
}

void matrix(const ThemeTokens& t) {
    check(contrast(t.windowText, t.window) >= 4.5);
    check(contrast(t.buttonText, t.button) >= 4.5);
    check(contrast(t.text, t.alternateBase) >= 4.5);
    check(t.alternateBase != t.surface && t.linkVisited != t.link);
    for (auto surface : {t.window, t.surface, t.surfaceRaised, t.surfaceSunken, t.alternateBase})
        check(contrast(t.linkVisited, surface) >= 4.5);
    for (auto preset : presets) {
        const auto metrics = resolveButtonMetrics(preset);
        for (auto variant : variants) {
            for (auto size : {ButtonSize::Regular, ButtonSize::Compact}) {
                const auto height = size == ButtonSize::Regular ? metrics.height : metrics.compactHeight;
                for (auto state : states) {
                    state.variant = variant;
                    state.size = size;
                    const auto a = resolveButtonAppearance(t, {preset}, state, height);
                    verifyAppearance(t, a, state);
                    verifyBrand(t, preset, state, a);
                }
            }
        }
    }
}

void focusHosts() {
    for (auto member : {&ThemeTokens::window, &ThemeTokens::surface, &ThemeTokens::surfaceRaised,
                        &ThemeTokens::surfaceSunken, &ThemeTokens::alternateBase}) {
        auto t = themeTokens();
        t.window = t.surface = t.surfaceRaised = t.surfaceSunken = t.alternateBase = {255, 255, 255};
        t.*member = {222, 222, 222};
        t.focusRing = {140, 140, 140};
        const auto clear = resolveButtonAppearance(t, {}, {.variant = ButtonVariant::Ghost}, 34);
        check(contrast(clear.focusRing, t.*member) >= 3);
        // A fallback chosen against only the fill and white window would accept this text.
        t.text = t.focusRing;
        t.focusRing = {};
        t.button = {32, 32, 32};
        const auto opaque = resolveButtonAppearance(t, {}, {.focused = true}, 34);
        check(contrast(opaque.focusRing, t.*member) >= 3);
        check(contrast(opaque.focusRing, t.button) >= 3);
    }
    // No single stroke can cover white, black and mid-gray simultaneously.
    auto t = themeTokens();
    t.alternateBase = {};
    t.button = {118, 118, 118};
    const auto mixed = resolveButtonAppearance(t, {}, {.focused = true}, 34);
    for (auto host : {t.window, t.surface, t.surfaceRaised, t.surfaceSunken, t.alternateBase})
        check(contrast(mixed.focusRing, host) >= 3);
    check(mixed.focusSeparator.a && contrast(mixed.focusSeparator, t.button) >= 3);
    check(contrast(mixed.focusSeparator, mixed.focusRing) >= 3);
}

void allThemes() {
    for (auto theme : {Theme::System, Theme::Daylight, Theme::Paper, Theme::Amber, Theme::Sage,
                       Theme::Midnight, Theme::Graphite, Theme::Nord, Theme::SolarizedDark})
        matrix(themeTokens(theme));
    matrix(themeTokensFromPalette({false, {242, 244, 248}, {255, 255, 255}, {32, 36, 44},
                                   {118, 124, 132}, {174, 184, 196}}));
    matrix(themeTokensFromPalette({true, {18, 20, 25}, {28, 31, 38}, {232, 235, 240},
                                   {145, 151, 160}, {91, 101, 120}}));
}

void classicSolidAndGhostHighlights(const ThemeTokens& t) {
    // Solid buttons keep top-down lighting at rest even on dark themes with dark text.
    const auto dark = themeTokens(Theme::Midnight);
    const auto darkPrim = resolveButtonAppearance(dark, {}, {.variant = ButtonVariant::Primary}, 34);
    check(relativeLuminance(darkPrim.gradientTop) >= relativeLuminance(darkPrim.fill));
    const auto darkHover = resolveButtonAppearance(
        dark, {}, {.variant = ButtonVariant::Primary, .hovered = true}, 34);
    const auto darkPress = resolveButtonAppearance(
        dark, {}, {.variant = ButtonVariant::Primary, .pressed = true}, 34);
    check(darkHover.fill != darkPrim.fill && darkPress.fill != darkPrim.fill && darkPress.fill != darkHover.fill);
    // Ghost hover/press fills stay translucent so highlights adapt to any host surface.
    const auto ghostHover = resolveButtonAppearance(t, {}, {.variant = ButtonVariant::Ghost, .hovered = true}, 34);
    const auto ghostPress = resolveButtonAppearance(t, {}, {.variant = ButtonVariant::Ghost, .pressed = true}, 34);
    check(ghostHover.fill.a > 0 && ghostHover.fill.a < 255);
    check(ghostPress.fill.a > ghostHover.fill.a && ghostPress.fill.a < 255);
}

void classic() {
    auto t = themeTokens();
    const auto resolve = [&](ButtonVisualState state) { return resolveButtonAppearance(t, {}, state, 34); };
    const auto rest = resolve({});
    check(rest.radius == 6 && rest.borderWidth == 1 && rest.border == t.borderStrong);
    check(rest.fill == t.button && rest.text == t.buttonText);
    auto accent = t.accent;
    accent.a = 33;
    const auto tinted = blend(accent, t.button);
    check(resolve({.hovered = true}).fill == tinted);
    const auto checked = resolve({.checked = true});
    check(checked.fill != rest.fill && checked.fill != tinted && checked.borderWidth == 1);
    const auto pressed = resolve({.pressed = true});
    const Color shade{0, 0, 0, 14};
    check(pressed.fill == blend(shade, tinted));
    check(pressed.borderWidth == 1 && pressed.border != t.accent && contrast(pressed.border, t.window) >= 3);
    const auto focus = resolve({.focused = true});
    check(focus.dottedFocus && focus.borderWidth == 2 && focus.border == t.accent);
    check(resolve({.isDefault = true}).borderWidth == 2);
    classicSolidAndGhostHighlights(t);
    t.accent = {};
    t.buttonText = {118, 118, 118};
    t.borderStrong = t.window;
    check(resolve({.hovered = true}).fill == t.button);
    check(resolve({}).border == t.text);
    t.text = t.window;
    check(resolve({}).border == Color{});
}

void pressBorderRules() {
    const auto t = themeTokens();
    for (auto variant : {ButtonVariant::Tonal, ButtonVariant::Primary, ButtonVariant::Danger,
                         ButtonVariant::Ghost, ButtonVariant::AccentText}) {
        for (auto state : {ButtonVisualState{}, ButtonVisualState{.hovered = true}, ButtonVisualState{.pressed = true}}) {
            state.variant = variant;
            const auto a = resolveButtonAppearance(t, {}, state, 34);
            const bool plain = variant == ButtonVariant::Ghost || variant == ButtonVariant::AccentText;
            check(a.borderWidth == (plain ? 0 : 1));
            check(contrast(a.border, t.window) >= 3);
        }
    }
    const auto checkedGhost = resolveButtonAppearance(t, {}, {.variant = ButtonVariant::Ghost, .checked = true}, 34);
    check(checkedGhost.borderWidth == 0);
    for (auto preset : {Preset::ModernFlat, Preset::Outline, Preset::Soft}) {
        const ThemeStyle style{preset, InterfaceStyle::Sculpted, UiDensity::Standard};
        const auto rest = resolveButtonAppearance(t, style, {}, 34);
        const auto pressed = resolveButtonAppearance(t, style, {.pressed = true}, 34);
        check(pressed.fill != rest.fill);
    }
    const ThemeStyle sculpted{Preset::Classic, InterfaceStyle::Sculpted, UiDensity::Standard};
    const auto ghostRest = resolveButtonAppearance(t, sculpted, {.variant = ButtonVariant::Ghost}, 34);
    const auto ghostPressed =
        resolveButtonAppearance(t, sculpted, {.variant = ButtonVariant::Ghost, .pressed = true}, 34);
    check(ghostPressed.fill != ghostRest.fill && ghostPressed.borderWidth == 0);
}

void flatClassicRestIdentity() {
    const auto t = themeTokens();
    const ThemeStyle standard{Preset::Classic, InterfaceStyle::Standard, UiDensity::Standard};
    const ThemeStyle flat{Preset::Classic, InterfaceStyle::Flat, UiDensity::Standard};
    const auto a = resolveButtonAppearance(t, standard, {}, 34);
    const auto b = resolveButtonAppearance(t, flat, {}, 34);
    check(a.fill == b.fill && a.gradientTop == b.gradientTop && a.text == b.text);
    check(a.border == b.border && a.borderWidth == b.borderWidth && a.radius == b.radius);
}

void sculptedSheenTheme(const ThemeTokens& t, bool dark) {
    const ThemeStyle style{Preset::Classic, InterfaceStyle::Sculpted, UiDensity::Standard};
    const auto base = blend(t.button, t.window);
    const auto rest = resolveButtonAppearance(t, style, {}, 34);
    const auto pressed = resolveButtonAppearance(t, style, {.pressed = true}, 34);
    const auto restLight = static_cast<std::uint8_t>(dark ? 14 : 18);
    const auto restShade = static_cast<std::uint8_t>(dark ? 16 : 10);
    const auto pressTop = static_cast<std::uint8_t>(dark ? 24 : 18);
    const auto pressBottom = static_cast<std::uint8_t>(dark ? 10 : 6);
    check(rest.gradientTop == blend(Color{255, 255, 255, restLight}, base));
    check(rest.fill == blend(Color{0, 0, 0, restShade}, base));
    check(pressed.gradientTop == blend(Color{0, 0, 0, pressTop}, base));
    check(pressed.fill == blend(Color{0, 0, 0, pressBottom}, base));
}

void sculptedSheen() {
    sculptedSheenTheme(themeTokens(Theme::Daylight), false);
    sculptedSheenTheme(themeTokens(Theme::Midnight), true);
}

struct Scene {
    UiContext ctx;
    FlexBox row;
    Button& b;
    gfx::DrawList list;
    gfx::SoftwareBackend renderer;
    explicit Scene(const gfx::FontFace& font) : ctx(font), b(row.emplace<Button>("Save")) {
        row.align = Align::Start;
        check(renderer.resize(200, 48));
    }
    std::uint64_t frame() {
        ctx.RenderFrame(row, list, 200, 48);
        renderer.render(list, ctx.glyphs.atlas, ctx.sprites.atlas);
        return renderer.frameDigest();
    }
};

void colors(Scene& s) {
    const auto classic = s.frame();
    check(s.frame() == classic && s.ctx.retainedHits == 1);
    const auto epoch = s.ctx.layoutEpoch();
    const auto layout = s.ctx.layoutRevision;
    const auto tokens = s.ctx.tokenRevision();
    const auto style = s.ctx.controlStyleRevision();
    auto changed = s.ctx.theme;
    changed.button = {222, 234, 255};
    s.ctx.setTheme(changed);
    s.ctx.setTheme(changed);
    check(s.ctx.tokenRevision() == tokens + 1 && s.ctx.controlStyleRevision() == style);
    const auto next = s.frame();
    check(next != classic && s.ctx.retainedHits == 1);
    check(s.ctx.layoutEpoch() == epoch && s.ctx.layoutRevision == layout);
    check(s.ctx.lastMeasureArrangeUs == 0 && s.frame() == next && s.ctx.retainedHits == 2);
    s.ctx.theme = themeTokens(Theme::Midnight);
    check(s.frame() != next && s.ctx.tokenRevision() == tokens + 2);
}

void liveStyles(Scene& s) {
    const auto classic = s.frame();
    const auto size = s.b.bounds;
    const auto node = s.b.nodeId();
    const auto epoch = s.ctx.layoutEpoch();
    const auto style = s.ctx.controlStyleRevision();
    const auto tokens = s.ctx.tokenRevision();
    const auto hits = s.ctx.retainedHits;
    s.ctx.setButtonStyle(Preset::Pill);
    s.ctx.setThemeStyle({Preset::Pill});
    check(s.ctx.layoutEpoch() == epoch + 1 && s.ctx.controlStyleRevision() == style + 1);
    const auto pill = s.frame();
    check(pill != classic && s.ctx.retainedHits == hits);
    check(s.b.bounds.width > size.width && s.b.bounds.height > size.height);
    check(s.frame() == pill && s.ctx.retainedHits == hits + 1);
    s.ctx.setThemeStyle({Preset::Compact});
    check(s.frame() != pill && s.b.bounds.height < size.height && s.b.bounds.width < size.width);
    check(s.ctx.tokenRevision() == tokens && s.b.nodeId() == node);
    s.ctx.style.buttonStyle = Preset::Classic;
    check(s.frame() == classic && s.ctx.controlStyleRevision() == style + 3);
}

void overrides(Scene& s) {
    const auto classic = s.frame();
    auto hits = s.ctx.retainedHits;
    s.b.buttonStyleOverride = Preset::Compact;
    const auto compact = s.frame();
    check(compact != classic && s.ctx.retainedHits == hits);
    check(s.frame() == compact && s.ctx.retainedHits == hits + 1);
    s.ctx.setButtonStyle(Preset::Pill);
    check(s.frame() == compact);
    s.b.buttonStyleOverride.reset();
    const auto pill = s.frame();
    check(pill != compact && pill != classic);
    s.b.isDefault = true;
    check(s.frame() != pill);
    s.b.isDefault = false;
    s.ctx.setTheme(themeTokens());
    s.b.buttonStyleOverride = Preset::Square;
    s.frame();
    check(s.b.bounds.height == resolveButtonMetrics(Preset::Square).height);
    check(s.list.prims()[1].p0 == 0);
}

void keyboardFocus(const gfx::FontFace& font) {
    Scene s(font);
    s.frame();
    s.ctx.focus(&s.b, FocusReason::Keyboard);
    const auto focused = s.frame();
    const auto dots = [&] {
        return std::ranges::count_if(s.list.prims(), [](const gfx::DrawPrim& p) {
            return p.kind == std::uint8_t(gfx::PrimKind::RoundedRect) && p.x1 - p.x0 == 1 && p.y1 - p.y0 == 1;
        });
    };
    check(dots() > 10);
    s.ctx.setFocusVisible(false);
    check(s.frame() != focused && dots() == 0);
    s.ctx.setFocusVisible(true);
    s.ctx.setButtonStyle(Preset::ModernFlat);
    s.frame();
    check(dots() == 0 && s.ctx.focused() == &s.b);
}

void radiusOrder(UiContext& c) {
    constexpr std::array order{Preset::Square, Preset::Compact, Preset::ModernFlat, Preset::Classic,
                               Preset::Outline, Preset::Soft, Preset::Pill};
    constexpr std::array caps{0.f, 10.f, 12.f, 14.f, 14.f, 16.f, 18.f};
    for (float size : {0.f, 0.5f, 6.f, 12.f, 14.f, 16.f, 20.f, 32.f, 40.f, 64.f}) {
        float surface = 0, pill = 0;
        for (size_t i = 0; i < order.size(); ++i) {
            c.setButtonStyle(order[i]);
            check(c.surfaceRadius(32) == caps[i]);
            check(c.surfaceRadius(size) >= surface);
            check(c.pillRadius(size) >= pill);
            surface = c.surfaceRadius(size);
            pill = c.pillRadius(size);
            check(pill <= size / 2);
            if (order[i] == Preset::Classic) check(pill == size / 2);
        }
    }
}

void radiusPresets(const gfx::FontFace& font) {
    UiContext c(font);
    radiusOrder(c);
    for (auto preset : {Preset::Classic, Preset::Outline}) {
        c.setButtonStyle(preset);
        check(c.surfaceRadius(12) == 12 && c.itemRadius() == 5);
        check(c.fieldRadius(5, 34) == 5 && c.pillRadius(24) == 12);
        check(c.focusRadius(7) == 7);
    }
    float previous = 0;
    for (auto preset : {Preset::Compact, Preset::ModernFlat, Preset::Classic, Preset::Soft, Preset::Pill}) {
        c.setButtonStyle(preset);
        const float radius = c.surfaceRadius(6);
        check(radius > previous && radius <= 9);
        check(c.itemRadius(6) == radius && c.focusRadius(6) == radius);
        check(c.fieldRadius(6, 37) == radius);
        previous = radius;
    }
    check(c.fieldRadius(5, 36) == 18 && c.pillRadius(44) == 22);
    check(c.surfaceRadius(32) <= 18);
    c.setCompactDesktop(true);
    check(c.fieldRadius(5, 25) == 0 && c.pillRadius(24) == 0);
    check(c.surfaceRadius(12) == 0);
    check(c.itemRadius() == 0);
    check(c.focusRadius(6) == 0);
}

void checkSquareChrome(const gfx::DrawList& list) {
    for (const auto& p : list.prims()) {
        const auto kind = gfx::PrimKind(p.kind);
        if (kind == gfx::PrimKind::RoundedRect || kind == gfx::PrimKind::Shadow) {
            check(p.p0 == 0 && p.p1 == 0);
            check(p.p2 == 0 && p.p3 == 0);
        }
    }
    for (const auto& clip : list.clips()) {
        check(!clip.r_tl && !clip.r_tr);
        check(!clip.r_br && !clip.r_bl);
    }
}

void checkFace(const gfx::DrawList& list, const Widget& w, float radius) {
    const auto id = semanticHash(w.semanticId);
    const auto prims = list.prims();
    const auto it = std::ranges::find_if(prims, [id](const auto& p) {
        return p.semantic_id == id && p.kind == std::uint8_t(gfx::PrimKind::RoundedRect);
    });
    check(it != prims.end() && it->p0 == radius);
}

void checkFocusStroke(const gfx::DrawList& list, const Widget& w, float radius) {
    const auto id = semanticHash(w.semanticId);
    check(std::ranges::any_of(list.prims(), [&](const gfx::DrawPrim& p) {
        return p.semantic_id == id && p.kind == std::uint8_t(gfx::PrimKind::RoundedRect) &&
               !p.fill_rgba && p.param_8_8 == 512 && p.p0 == radius;
    }));
}

void pillOverride(const gfx::FontFace& font) {
    Scene s(font);
    s.b.semanticId = "save";
    s.ctx.setButtonStyle(Preset::Square);
    s.b.buttonStyleOverride = Preset::Pill;
    s.frame();
    s.ctx.focus(&s.b, FocusReason::Keyboard);
    s.frame();
    const float radius = s.b.bounds.height / 2;
    check(radius > 0);
    checkFace(s.list, s.b, radius);
    checkFocusStroke(s.list, s.b, radius);
    s.ctx.setCompactDesktop(true);
    s.frame();
    checkFace(s.list, s.b, 0);
    checkFocusStroke(s.list, s.b, 0);
}

void pillField(const gfx::FontFace& font, LineEdit& edit) {
    UiContext c(font);
    gfx::DrawList list;
    edit.semanticId = "field";
    c.setButtonStyle(Preset::Pill);
    c.RenderFrame(edit, list, 160, 32);
    c.focus(&edit, FocusReason::Keyboard);
    c.RenderFrame(edit, list, 160, 32);
    checkFace(list, edit, 16);
    check(std::ranges::any_of(list.prims(), [](const auto& p) {
        return p.kind == std::uint8_t(gfx::PrimKind::RoundedRect) && p.p0 == 16 && p.param_8_8 == 384;
    }));
    check(std::ranges::none_of(list.prims(), [](const auto& p) {
        return p.kind == std::uint8_t(gfx::PrimKind::RoundedRect) && p.y0 == 30 && p.y1 == 32 &&
               (p.x0 < 16 || p.x1 > 144);
    }));
    edit.focusVisual = FocusVisual::Always;
    c.RenderFrame(edit, list, 160, 32);
    checkFocusStroke(list, edit, 16);
}

void pillFields(const gfx::FontFace& font) {
    LineEdit line;
    TextEdit area;
    pillField(font, line);
    pillField(font, area);

    UiContext c(font);
    SpinBox spin;
    gfx::DrawList list;
    spin.semanticId = "spin";
    c.setButtonStyle(Preset::Pill);
    c.RenderFrame(spin, list, 160, 32);
    checkFace(list, spin, 16);
    for (auto box : {spin.decrementBounds(), spin.incrementBounds()}) {
        const auto count = std::ranges::count_if(list.prims(), [&](const auto& p) {
            return p.kind == std::uint8_t(gfx::PrimKind::RoundedRect) && p.x0 == box.x &&
                   p.x1 == box.right() && p.y0 == box.y && p.y1 == box.bottom() && p.p0 == 14;
        });
        check(count == 2); // Fill and outline.
    }
}

void checkRowFill(const gfx::DrawList& list, const Widget& view, Color color, float radius) {
    const auto id = semanticHash(view.semanticId);
    check(std::ranges::any_of(list.prims(), [&](const auto& p) {
        return p.semantic_id == id && p.kind == std::uint8_t(gfx::PrimKind::RoundedRect) &&
               p.fill_rgba == color.rgba8() && p.p0 == radius;
    }));
}

void controlCorners(const gfx::FontFace& font) {
    UiContext c(font);
    OverlayStack root;
    gfx::DrawList list;
    auto& column = root.emplace<FlexBox>(Direction::Column);
    column.emplace<Button>("Save").semanticId = "save";
    auto& nav = column.emplace<Button>("Home", ButtonVariant::Ghost);
    nav.semanticId = "nav";
    nav.role = SemanticRole::NavItem;
    nav.states.selected = true;
    auto& tabs = column.emplace<TabBar>();
    tabs.style = TabStyle::Document;
    auto& tab = tabs.addTab("tab", "File", true);
    auto& edit = column.emplace<LineEdit>("Name");
    edit.semanticId = "edit";
    auto& combo = column.emplace<ComboBox>(std::vector<std::string>{"One", "Two"});
    combo.semanticId = "combo";
    column.emplace<CheckBox>("Check", true).semanticId = "check";
    column.emplace<RadioButton>("Radio", "group", true).semanticId = "radio";
    auto& table = column.emplace<TableView>();
    table.semanticId = "table";
    table.setColumns({{"name", "Name"}});
    table.setRows({{"File"}});
    table.selectRow(0);
    auto& tree = column.emplace<TreeView>();
    tree.semanticId = "tree";
    tree.setRoots({{.id = "folder", .label = "Folder", .detail = {}, .children = {},
                    .badgeText = "1", .badgeAccent = true}});
    tree.selectId("folder");
    column.emplace<Badge>("New").semanticId = "badge";
    column.emplace<StatusPill>("Ready").semanticId = "status";
    auto render = [&] { c.RenderFrame(root, list, 360, 640); };
    render();
    checkFace(list, nav, 6);
    checkFace(list, tab, 6);
    checkFace(list, edit, 5);
    checkFace(list, combo, 6);
    checkRowFill(list, tree, c.theme.selection, 5);
    checkRowFill(list, tree, c.theme.accent, 9);
    c.setUiDensity(UiDensity::Compact);
    render();
    checkFace(list, edit, 5);
    c.setButtonStyle(Preset::Square);
    c.focus(&nav, FocusReason::Keyboard);
    render();
    for (const auto& child : column.children())
        if (child.get() != &tabs) checkFace(list, *child, 0);
    checkFace(list, tab, 0);
    checkFocusStroke(list, nav, 0);
    checkRowFill(list, table, c.theme.selection, 0);
    checkRowFill(list, tree, c.theme.selection, 0);
    checkRowFill(list, tree, c.theme.accent, 0);
    checkSquareChrome(list);
    check(combo.open(c));
    render();
    check(root.top() != nullptr);
    checkFace(list, *root.top(), 0);
    checkSquareChrome(list);
    check(root.close(c));
}

void geometry() {
    const auto theme = themeTokens();
    check(resolveButtonAppearance(theme, {Preset::Pill}, {}, 52).radius == 26);
    check(resolveButtonAppearance(theme, {Preset::Square}, {}, 52).radius == 0);
    const auto nan = std::numeric_limits<float>::quiet_NaN();
    check(resolveButtonAppearance(theme, {Preset::Pill}, {.size = ButtonSize::Compact}, nan).radius == 16);
    check(resolveButtonMetrics(static_cast<Preset>(255)).radius == 6);
    auto fixed = dsl::button("Fixed").buttonStyle(Preset::Pill).size(72, 45).build();
    check(fixed->measure(80, 60).height == 45);
}

void checkCompactMetric(Preset preset) {
    const auto dense = resolveButtonMetrics(preset, {preset, InterfaceStyle::Standard, UiDensity::Compact});
    const float wantH = preset == Preset::Compact ? 23.f : 25.f;
    const float wantCH = preset == Preset::Compact ? 21.f : 23.f;
    const float wantP = preset == Preset::Compact ? 7.f : (preset == Preset::Pill ? 13.f : 9.f);
    const float wantCP = preset == Preset::Compact ? 5.f : (preset == Preset::Pill ? 10.f : 7.f);
    check(dense.height == wantH && dense.compactHeight == wantCH);
    check(dense.padding == wantP && dense.compactPadding == wantCP);
}

void densityMetrics() {
    for (auto preset : presets) {
        checkCompactMetric(preset);
        const ThemeStyle comfortable{preset, InterfaceStyle::Sculpted, UiDensity::Comfortable};
        const auto base = resolveButtonMetrics(preset);
        const auto roomy = resolveButtonMetrics(preset, comfortable);
        check(roomy.height == base.height + 4 && roomy.compactHeight == base.compactHeight + 4);
        check(roomy.padding == base.padding + 4 && roomy.compactPadding == base.compactPadding + 4);
    }
}

void interfaceMatrix() {
    constexpr std::array interfaces{InterfaceStyle::Sculpted, InterfaceStyle::Flat,
                                    InterfaceStyle::Minimal, InterfaceStyle::HighContrast};
    constexpr std::array densities{UiDensity::Standard, UiDensity::Compact, UiDensity::Comfortable};
    for (auto theme : {Theme::Daylight, Theme::Midnight}) {
        const auto t = themeTokens(theme);
        for (auto interface : interfaces) {
            for (auto density : densities) {
                for (auto preset : presets) {
                    const ThemeStyle style{preset, interface, density};
                    const auto metrics = resolveButtonMetrics(preset, style);
                    for (auto variant : variants) {
                        for (auto size : {ButtonSize::Regular, ButtonSize::Compact}) {
                            const auto height = size == ButtonSize::Regular ? metrics.height : metrics.compactHeight;
                            for (auto state : states) {
                                state.variant = variant;
                                state.size = size;
                                const auto appearance = resolveButtonAppearance(t, style, state, height);
                                try {
                                    verifyAppearance(t, appearance, state, true,
                                                     interface == InterfaceStyle::HighContrast);
                                } catch (...) {
                                    std::cerr << "interface " << int(interface) << " density " << int(density)
                                              << " preset " << int(preset) << " variant " << int(variant)
                                              << " checked " << state.checked << " hovered " << state.hovered
                                              << " pressed " << state.pressed << " enabled " << state.enabled << '\n';
                                    throw;
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}

std::uint64_t presetDigest(const gfx::FontFace& font, Preset preset, ButtonVisualState state) {
    Scene s(font);
    s.ctx.setInterfaceStyle(InterfaceStyle::Sculpted);
    s.ctx.setButtonStyle(preset);
    s.b.hovered = state.hovered;
    s.b.states.pressed = state.pressed;
    s.b.states.checked = state.checked;
    return s.frame();
}

void sculptedDigests(const gfx::FontFace& font) {
    for (auto state : {ButtonVisualState{}, ButtonVisualState{.hovered = true},
                       ButtonVisualState{.pressed = true}, ButtonVisualState{.checked = true}}) {
        std::array<std::uint64_t, presets.size()> digests{};
        for (std::size_t i = 0; i < presets.size(); ++i) digests[i] = presetDigest(font, presets[i], state);
        for (std::size_t i = 0; i < digests.size(); ++i)
            for (std::size_t j = i + 1; j < digests.size(); ++j) check(digests[i] != digests[j]);
    }
    const auto t = themeTokens();
    const ThemeStyle sculptClassic{Preset::Classic, InterfaceStyle::Sculpted, UiDensity::Standard};
    const ThemeStyle sculptFlat{Preset::ModernFlat, InterfaceStyle::Sculpted, UiDensity::Standard};
    const auto classicA = resolveButtonAppearance(t, sculptClassic, {}, 34);
    const auto flatA = resolveButtonAppearance(t, sculptFlat, {}, 34);
    check(classicA.gradientTop != classicA.fill && flatA.gradientTop == flatA.fill);
    const ThemeStyle sculptOutline{Preset::Outline, InterfaceStyle::Sculpted, UiDensity::Standard};
    const auto outline = resolveButtonAppearance(t, sculptOutline, {}, 34);
    check(outline.fill.a == 0 && outline.borderWidth == 1.5f);
}

gfx::MaskImage solidMask(unsigned px) {
    return {px, px, std::vector<std::uint8_t>(px * px, 255)};
}

bool squareMask(const gfx::DrawPrim& prim, float px) {
    return prim.kind == std::uint8_t(gfx::PrimKind::GlyphMask) &&
           std::abs(prim.x1 - prim.x0 - px) < 0.6f && std::abs(prim.y1 - prim.y0 - px) < 0.6f;
}

void buttonMasks(const gfx::FontFace& font) {
    Scene s(font);
    const auto plain = s.b.measure(200, 50);
    s.b.setMask("test/solid", solidMask(14));
    const auto withIcon = s.b.measure(200, 50);
    check(s.b.hasMask() && withIcon.width == plain.width + 19);
    s.frame();
    check(std::ranges::any_of(s.list.prims(), [](const gfx::DrawPrim& p) { return squareMask(p, 14); }));

    auto& menu = s.row.emplace<MenuButton>("Menu", [](PopupMenu&) {});
    menu.showLabel = false;
    menu.showChevron = false;
    menu.setMask("test/menu", solidMask(14));
    s.frame();
    check(menu.bounds.width == menu.bounds.height);
    check(std::ranges::count_if(s.list.prims(), [](const gfx::DrawPrim& p) { return squareMask(p, 14); }) >= 2);
}

void verifyDesktopPresets(const ThemeTokens& t, const ThemeStyle& classic) {
    check(resolveButtonAppearance(t, {Preset::Square, InterfaceStyle::Desktop}, {}, 25).radius == 0.f);
    check(resolveButtonAppearance(t, {Preset::Pill, InterfaceStyle::Desktop}, {}, 24).radius == 12.f);
    const auto outlined = resolveButtonAppearance(t, {Preset::Outline, InterfaceStyle::Desktop}, {}, 25);
    check(outlined.fill.a == 0 && outlined.borderWidth == 1.f);
    const auto ghost = resolveButtonAppearance(t, classic, {.variant = ButtonVariant::Ghost}, 25);
    const auto ghostHot = resolveButtonAppearance(t, classic, {.variant = ButtonVariant::Ghost, .hovered = true}, 25);
    check(ghost.fill.a == 0 && ghost.borderWidth == 0.f && ghostHot.fill.a > 0 && ghostHot.borderWidth == 1.f);
}

void verifyDesktopTheme(const ThemeTokens& t) {
    const ThemeStyle classic{Preset::Classic, InterfaceStyle::Desktop, UiDensity::Compact};
    const auto rest = resolveButtonAppearance(t, classic, {}, 25);
    const auto hover = resolveButtonAppearance(t, classic, {.hovered = true}, 25);
    const auto press = resolveButtonAppearance(t, classic, {.pressed = true}, 25);
    const auto checked = resolveButtonAppearance(t, classic, {.checked = true}, 25);
    check(rest.radius == 6.f && rest.gradientTop != rest.fill && rest.borderWidth == 1.f);
    check(hover.fill != rest.fill && hover.border != rest.border);
    check(press.fill != rest.fill && press.gradientTop != rest.gradientTop);
    check(checked.fill != rest.fill && contrast(checked.text, checked.fill) >= 4.5);
    check(contrast(rest.text, rest.fill) >= 4.5 && contrast(rest.text, rest.gradientTop) >= 4.5);
    verifyDesktopPresets(t, classic);
}

void desktopInterface(const gfx::FontFace& font) {
    verifyDesktopTheme(themeTokens(Theme::Daylight));
    verifyDesktopTheme(themeTokens(Theme::Midnight));
    Scene s(font);
    s.ctx.setThemeStyle({Preset::Classic, InterfaceStyle::Desktop, UiDensity::Compact});
    auto& combo = s.row.emplace<ComboBox>(std::vector<std::string>{"One", "Two"});
    combo.semanticId = "desktopCombo";
    auto& box = s.row.emplace<CheckBox>("Desktop", true);
    box.semanticId = "desktopCheck";
    s.frame();
    checkFace(s.list, s.b, 6.f);
    s.ctx.setButtonStyle(Preset::Square);
    s.frame();
    checkFace(s.list, s.b, 0.f);
}
} // namespace

int main() {
    try {
        exactContrast();
        allThemes();
        focusHosts();
        classic();
        pressBorderRules();
        flatClassicRestIdentity();
        sculptedSheen();
        geometry();
        densityMetrics();
        interfaceMatrix();
        const auto face = gfx::FontFace::loadFile(NUSKI_TEST_FONT);
        check(face.has_value());
        radiusPresets(*face);
        pillOverride(*face);
        pillFields(*face);
        controlCorners(*face);
        sculptedDigests(*face);
        buttonMasks(*face);
        desktopInterface(*face);
        Scene scene(*face);
        colors(scene);
        liveStyles(scene);
        overrides(scene);
        keyboardFocus(*face);
        std::cout << "Theme button tests passed\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
