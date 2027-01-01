// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/dialogs/appearance.h>
#include "appearance_font.h"
#include <nuski/core/fs.h>
#include <nuski/core/json.h>
#include <nuski/ui/ui_context.h>
#include <nuski/window/window.h>

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <fstream>
#include <stdexcept>
#include <utility>

namespace nuski::appearance {

Color Role::sample(const Scheme& scheme) const noexcept {
    if (editor) return scheme.*editor;
    return token ? scheme.tokens.*token : Color{};
}

bool supportsAlpha(std::string_view id) noexcept {
    return id == "shadow" || id == "scrim";
}

namespace {
constexpr Role native(const char* key, const char* label, Color Tokens::*member) {
    return {key, label, nullptr, member};
}

constexpr Role extra(const char* key, const char* label, Color Scheme::*member) {
    return {key, label, member, nullptr};
}
} // namespace

// Entries with two members bind a custom drawing color to its native control counterpart.
const std::array<Role, 46> roles{{
    {"accent", "Accent", &Scheme::accent, &Tokens::accent},
    {"page", "Content background", &Scheme::paper, &Tokens::surface},
    {"text", "Content text", &Scheme::body, &Tokens::text},
    {"window", "Window background", &Scheme::top, &Tokens::window},
    {"title", "Window text", &Scheme::fg, &Tokens::windowText},
    {"muted", "Secondary text", &Scheme::muted, &Tokens::textSecondary},
    {"selection", "Selection", &Scheme::select, &Tokens::selection},
    native("selectedText", "Selected text", &Tokens::onSelection),
    {"row", "Alternate row", &Scheme::row, &Tokens::alternateBase},
    native("button", "Button background", &Tokens::button),
    native("buttonText", "Button text", &Tokens::buttonText),
    {"hover", "Hover background", &Scheme::hover, &Tokens::surfaceHover},
    extra("bar", "Toolbar", &Scheme::bar),
    {"edge", "Border", &Scheme::edge, &Tokens::border},
    {"dim", "Hints", &Scheme::dim, &Tokens::textMuted},
    native("popup", "Popup background", &Tokens::surfaceRaised),
    native("field", "Field background", &Tokens::surfaceSunken),
    native("focus", "Focus ring", &Tokens::focusRing),
    native("link", "Link", &Tokens::link),
    native("visited", "Visited link", &Tokens::linkVisited),
    native("tooltip", "Tooltip background", &Tokens::tooltip),
    native("tooltipText", "Tooltip text", &Tokens::onTooltip),
    native("scrollbar", "Scrollbar", &Tokens::scrollbar),
    native("success", "Success", &Tokens::success),
    native("info", "Information", &Tokens::info),
    native("warning", "Warning", &Tokens::warning),
    native("danger", "Danger", &Tokens::danger),
    native("pressed", "Pressed background", &Tokens::surfacePressed),
    native("disabled", "Disabled text", &Tokens::textDisabled),
    native("strongBorder", "Strong border", &Tokens::borderStrong),
    native("divider", "Divider", &Tokens::divider),
    native("accentHover", "Accent on hover", &Tokens::accentHover),
    native("accentPressed", "Pressed accent", &Tokens::accentPressed),
    native("onAccent", "Text on accent", &Tokens::onAccent),
    native("linkHover", "Link on hover", &Tokens::linkHover),
    native("onSuccess", "Text on success", &Tokens::onSuccess),
    native("onInfo", "Text on information", &Tokens::onInfo),
    native("onWarning", "Text on warning", &Tokens::onWarning),
    native("onDanger", "Text on danger", &Tokens::onDanger),
    native("scrim", "Dialog backdrop", &Tokens::scrim),
    native("shadow", "Shadow", &Tokens::shadow),
    extra("purple", "Violet", &Scheme::purple),
    extra("gold", "Gold", &Scheme::yellow),
    extra("pink", "Pink", &Scheme::pink),
    extra("green", "Green", &Scheme::green),
    extra("orange", "Orange", &Scheme::orange)
}};

namespace {
struct PaletteEntry {
    const char* key;
    const char* title;
    std::uint32_t window, surface, primary, secondary, accent;
};

// Nuski's first-party swatches. The order is shared by keyboard navigation and the gallery.
constexpr PaletteEntry palettes[]{
    {"graphite", "Graphite", 0x1D222B, 0x15191F, 0xF1F5FC, 0xA3AFBF, 0x85BAFF},
    {"daylight", "Daylight", 0xEFF2F7, 0xFFFFFF, 0x151B28, 0x495971, 0x195BD4},
    {"mint", "Mint Night", 0x16181C, 0x191B20, 0xF5F6FA, 0xA5ABB8, 0x71E1C2},
    {"midnight", "Midnight", 0x0C111C, 0x121B2A, 0xE8EFFB, 0xA1B2CC, 0x70D8ED},
    {"blue", "Ocean Blue", 0x102737, 0x183344, 0xE5F6FF, 0xA6C4D4, 0x7BDFEB},
    {"green", "Forest Green", 0x142A25, 0x1E3931, 0xE7F5ED, 0xAECBBB, 0x8FE1B4},
    {"purple", "Violet", 0x241E34, 0x302842, 0xF3EDFF, 0xC2B4D8, 0xCCB3FF},
    {"rose", "Rose", 0xF8F0F3, 0xFFFAFD, 0x432438, 0x745166, 0xA52B68},
    {"paper", "Paper", 0xF2EDDF, 0xFCF9EF, 0x3B3528, 0x6C604B, 0x7C5D29},
    {"almond", "Roasted Almond", 0xDBC1AC, 0xECE0D1, 0x321D0D, 0x967259, 0x967259},
    {"cobalt-night", "Cobalt Night", 0x26354D, 0x1B2435, 0xEAEAEA, 0xFFFFFF, 0x198CF5},
    {"seaglass", "Sea Glass", 0x1D222E, 0x1F2430, 0xCBCCC6, 0x9DA0A8, 0x95E6CB},
    {"harbor-coral", "Harbor Coral", 0x2C3746, 0x2C3746, 0xFEFEFE, 0xFCFDFD, 0xF77067},
    {"sage-linen", "Sage Linen", 0xEBE2D2, 0xFFFBF2, 0x072012, 0xC5B399, 0x76AE78},
    {"brown", "Brown", 0x30271F, 0x3B3026, 0xFFF3E4, 0xD4BDA5, 0xE7BA85},
    {"amber", "Amber", 0x292516, 0x342E1B, 0xFFF1C2, 0xD0BC82, 0xF2C45C},
    {"meadowlight", "Meadowlight", 0xD2D7A2, 0xE8EAD3, 0x31363B, 0x7F8C8D, 0xFFE757},
    {"porcelain", "Porcelain", 0xD1DAE5, 0xFFFFFF, 0x141312, 0x888786, 0x6E91B4},
    {"apricot-grove", "Apricot Grove", 0xFFC285, 0xFFDCB9, 0x4C3E31, 0x7F8C8D, 0x427C44},
    {"velvet-dusk", "Velvet Dusk", 0x1E1E2E, 0x1E1E2E, 0xCDD6F4, 0xBAC2DE, 0x9177B1},
    {"indigo", "Indigo", 0x23254A, 0x191B36, 0xEFEDFF, 0xB8BADD, 0xB3ACFF},
    {"mosswood", "Mosswood", 0x37332F, 0x202428, 0xACB4BC, 0xAAAAAA, 0x5E7575},
    {"rainstorm", "Rainstorm", 0x21222C, 0x21222C, 0xF8F8F2, 0xCECEC9, 0x3971AA},
    {"deep-current", "Deep Current", 0x011627, 0x04192C, 0xD6DEEB, 0xBEBEBE, 0x6184A2},
    {"fernlight", "Fernlight", 0x001304, 0x000B02, 0x6AF27A, 0x6E89A0, 0x00561E},
    {"alpine", "Alpine", 0xEDF5F2, 0xFFFFFF, 0x16202C, 0x536372, 0x007660},
    {"nord", "Nord", 0x2E3440, 0x272D38, 0xECEFF4, 0xA4B2C7, 0x88C0D0},
    {"light", "Light", 0xF4F6F9, 0xFFFFFF, 0x172332, 0x526174, 0x1767C5},
    {"dark", "Dark", 0x191D24, 0x222832, 0xEDF1F7, 0xA9B4C5, 0x89B8FF},
    {"solarized-dark", "Solarized Dark", 0x073642, 0x002B36, 0xB4C6C8, 0x93A1A1, 0x2AA198},
    {"solarized-light", "Solarized Light", 0xEEE8D5, 0xFDF6E3, 0x31474F, 0x586E75, 0x007985},
    {"cherry", "Black Cherry", 0x38182A, 0x241220, 0xFFE5EB, 0xE5AFC4, 0xFF8AA8},
    {"mist", "Coastal Mist", 0xDAE9EE, 0xF2F8FA, 0x12334C, 0x385674, 0x166A91},
    {"contrast-dark", "High Contrast Dark", 0x080808, 0x000000, 0xFFFFFF, 0xE5E5E5, 0xFFE100},
    {"contrast-light", "High Contrast Light", 0xF5F5F5, 0xFFFFFF, 0x000000, 0x242424, 0x0028B5},
};

constexpr Color rgb(std::uint32_t value) {
    return {std::uint8_t(value >> 16), std::uint8_t(value >> 8), std::uint8_t(value)};
}

Color overlay(Color base, Color tint, std::uint8_t opacity) {
    tint.a = opacity;
    return blend(tint, base);
}

void synchronize(Scheme& scheme) {
    for (const auto& role : roles) {
        if (role.token && role.editor) scheme.tokens.*role.token = scheme.*role.editor;
    }
}

struct Ink {
    Color Scheme::*target;
    Color night, day;
};

constexpr Ink inks[]{
    {&Scheme::green, rgb(0x86D9B9), rgb(0x06704F)},
    {&Scheme::yellow, rgb(0xF3C679), rgb(0x935606)},
    {&Scheme::purple, rgb(0xC8A5FF), rgb(0x7630B6)},
    {&Scheme::pink, rgb(0xFF94AC), rgb(0xB72658)},
    {&Scheme::orange, rgb(0xFFAC75), rgb(0xAB4312)}
};

void checkContent(Scheme& s, double ratio) {
    const std::array backgrounds{s.paper, s.row, s.select, s.hover};
    for (const auto& ink : inks)
        s.*ink.target = ensureContrastOnAll(s.*ink.target, backgrounds, ratio);
}

void deriveInks(Scheme& s, bool highContrast) {
    const double ratio = highContrast ? 7.0 : 4.5;
    const std::array backgrounds{s.paper, s.row, s.select, s.hover, s.bar, s.top};
    s.fg = ensureContrastOnAll(s.fg, backgrounds, ratio);
    s.body = ensureContrastOnAll(overlay(s.fg, s.paper, highContrast ? 0 : 22), backgrounds, ratio);
    s.muted = ensureContrastOnAll(s.muted, backgrounds, ratio);
    s.dim = ensureContrastOnAll(overlay(s.muted, s.top, 61), backgrounds, std::max(4.55, ratio));
    s.accent = ensureContrastOnAll(s.accent, backgrounds, ratio);
    for (const auto& ink : inks)
        s.*ink.target = overlay(s.dark ? ink.night : ink.day, s.accent, 31);
    checkContent(s, ratio);
}

Scheme makeScheme(std::string id, std::string name, SystemPalette base) {
    Scheme s;
    s.id = std::move(id);
    s.name = std::move(name);
    s.paper = base.surface;
    s.top = base.window;
    s.dark = relativeLuminance(s.paper) < 0.18;
    const bool highContrast = s.id.starts_with("contrast-");
    s.bar = overlay(s.top, s.paper, 89);
    s.edge = overlay(s.top, base.text, highContrast ? 179 : 36);
    s.hover = overlay(s.top, base.text, 20);
    s.row = overlay(s.paper, base.accent, highContrast ? 6 : 14);
    s.select = overlay(s.paper, base.accent, s.dark ? 65 : 45);
    s.fg = base.text;
    s.muted = base.muted;
    s.accent = base.accent;
    deriveInks(s, highContrast);
    s.tokens = themeTokensFromPalette({s.dark, s.top, s.paper, s.fg, s.muted, s.accent});
    s.tokens.onSelection = s.fg;
    s.tokens.focusRing = s.accent;
    s.tokens.onAccent = readableText(s.accent);
    synchronize(s);
    return s;
}

SystemPalette fromTokens(const ThemeTokens& t) {
    return {relativeLuminance(t.surface) < 0.18, t.window, t.surface, t.text, t.textSecondary, t.accent};
}

SystemPalette desktopPalette(const ThemeTokens* system) {
    if (system) return fromTokens(*system);
    const auto desktop = window::querySystemTheme();
    return {desktop.dark, desktop.windowBg, desktop.surfaceBg, desktop.text, desktop.muted, desktop.accent};
}

std::vector<Scheme> makeCatalog() {
    std::vector<Scheme> result;
    result.reserve(std::size(palettes) + 1);
    result.push_back(makeScheme("system", "System", fromTokens(themeTokens())));
    for (const auto& entry : palettes) {
        SystemPalette base{false, rgb(entry.window), rgb(entry.surface), rgb(entry.primary),
                           rgb(entry.secondary), rgb(entry.accent)};
        result.push_back(makeScheme(entry.key, entry.title, base));
    }
    return result;
}

std::string normalized(std::string_view input) {
    std::string result;
    for (char c : input) {
        if (c >= 'A' && c <= 'Z') c = char(c + ('a' - 'A'));
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) result += c;
    }
    return result;
}

Color overrideOr(const Look& look, const char* key, Color fallback) {
    const auto it = look.colors.find(key);
    return it == look.colors.end() ? fallback : it->second;
}

void applyOverrides(Scheme& s, const Look& look) {
    for (const auto& role : roles) {
        const auto found = look.colors.find(role.id);
        if (found == look.colors.end()) continue;
        if (role.editor) s.*role.editor = found->second;
        if (role.token) s.tokens.*role.token = found->second;
    }
}

// An imported surface can be on the opposite side of the luminance range.
// Move it toward a known readable background before checking the text colors.
Color readableSurface(Color desired, Color fallback, Color text) {
    for (int i = 0; i < 12; ++i) {
        if (contrast(desired, text) >= 4.5) return desired;
        desired = overlay(desired, fallback, 61);
    }
    return fallback;
}

void balanceSurfaces(Scheme& s) {
    s.fg = ensureContrast(s.fg, s.paper);
    s.top = readableSurface(s.top, s.paper, s.fg);
    for (auto* color : {&s.bar, &s.hover, &s.tokens.surfaceRaised, &s.tokens.surfacePressed})
        *color = readableSurface(*color, s.top, s.fg);
    for (auto* color : {&s.row, &s.select, &s.tokens.surfaceSunken})
        *color = readableSurface(*color, s.paper, s.fg);
    const std::array hosts{s.paper, s.row, s.select, s.hover, s.top, s.bar};
    for (auto* color : {&s.fg, &s.body, &s.muted, &s.dim, &s.accent})
        *color = ensureContrastOnAll(*color, hosts);
    checkContent(s, 4.5);
    synchronize(s);
}

void balanceControls(ThemeTokens& t, const Look& look) {
    const auto foreground = [&](const char* key, Color color) {
        return ensureContrast(overrideOr(look, key, readableText(color)), color);
    };
    t.onAccent = foreground("onAccent", t.accent);
    t.onInfo = foreground("onInfo", t.info);
    t.onSuccess = foreground("onSuccess", t.success);
    t.onWarning = foreground("onWarning", t.warning);
    t.onDanger = foreground("onDanger", t.danger);
    t.accentHover = ensureContrast(t.accentHover, t.onAccent);
    t.accentPressed = ensureContrast(t.accentPressed, t.onAccent);
    t.onTooltip = ensureContrast(t.onTooltip, t.tooltip);
    t.buttonText = ensureContrast(t.buttonText, t.button);
    t.onSelection = ensureContrast(t.onSelection, t.selection);
    t.textDisabled = ensureContrastOnAll(t.textDisabled, std::array{t.surface, t.window}, 3.0);
    for (auto* link : {&t.link, &t.linkHover, &t.linkVisited}) *link = ensureContrast(*link, t.surface);
}
} // namespace

const std::vector<Scheme>& catalog() {
    static const auto schemes = makeCatalog();
    return schemes;
}

std::string canonical(std::string_view id) {
    const auto key = normalized(id);
    if (key == "ocean") return "blue";
    if (key == "forest") return "green";
    for (const auto& entry : catalog()) {
        if (normalized(entry.id) == key || normalized(entry.name) == key) return entry.id;
    }
    return {};
}

Scheme resolve(std::string_view id, std::optional<Color> custom, const ThemeTokens* system) {
    if (id == "system") {
        auto base = desktopPalette(system);
        if (custom) base.accent = *custom;
        return makeScheme("system", "System", base);
    }
    const auto& choices = catalog();
    auto match = std::ranges::find(choices, id, &Scheme::id);
    if (match == choices.end()) return choices.at(1);
    if (!custom) return *match;
    return makeScheme(match->id, match->name,
                      {match->dark, match->top, match->paper, match->fg, match->muted, *custom});
}

Scheme resolve(const Look& look, const ThemeTokens* system) {
    auto initial = resolve(look.theme, {}, system);
    if (look.colors.empty()) return initial;
    // Recompute dependents from the five palette inputs, then apply explicit role choices.
    const SystemPalette base{initial.dark, overrideOr(look, "window", initial.top),
                             overrideOr(look, "page", initial.paper), overrideOr(look, "text", initial.fg),
                             overrideOr(look, "muted", initial.muted), overrideOr(look, "accent", initial.accent)};
    auto result = makeScheme(initial.id, initial.name, base);
    applyOverrides(result, look);
    balanceSurfaces(result);
    balanceControls(result.tokens, look);
    return result;
}

void applyStyle(ui::UiContext& context, const Look& look) {
    context.reducedMotion = look.reducedMotion;
    context.setCompactDesktop(look.desktop);
    context.setThemeStyle(look.controls);
}

std::string hex(Color color) {
    constexpr std::string_view digits = "0123456789ABCDEF";
    std::string result{"#"};
    for (auto channel : {color.r, color.g, color.b, color.a}) {
        result.push_back(digits[channel >> 4]);
        result.push_back(digits[channel & 15]);
    }
    if (color.a == 255) result.resize(7);
    return result;
}

namespace {
namespace fs = std::filesystem;
using Json = core::JsonValue;
using Object = Json::Object;
constexpr std::size_t maxClipboard = 32768;
constexpr std::size_t maxLibrary = 1024 * 1024;
constexpr std::size_t maxPresets = 64;
constexpr core::JsonParseOptions parseLimits{true, 8};

struct Setting {
    const char* key;
    bool Look::*value;
};

constexpr Setting options[]{
    {"desktop", &Look::desktop}, {"highlight", &Look::highlight},
    {"framed", &Look::framed}, {"tint", &Look::tint}, {"reducedMotion", &Look::reducedMotion}
};

Json toJson(const Look& look) {
    Object result;
    result["nuskiAppearance"] = 1;
    result["theme"] = look.theme;
    result["zoom"] = look.zoom;
    result["font"] = look.font;
    result["button"] = buttons.at(static_cast<std::size_t>(look.controls.buttonStyle));
    result["interface"] = surfaces.at(static_cast<std::size_t>(look.controls.interfaceStyle));
    result["density"] = densities.at(static_cast<std::size_t>(look.controls.density));
    for (auto option : options) result[option.key] = look.*option.value;
    Object colors;
    for (const auto& [id, color] : look.colors) colors[id] = hex(color);
    result["colors"] = std::move(colors);
    return result;
}

template<class T>
const T* member(const Object& object, const char* key) {
    auto found = object.find(key);
    return found == object.end() ? nullptr : found->second.getIf<T>();
}

template<class Enum, std::size_t N>
bool readChoice(const Object& object, const char* field, const std::array<const char*, N>& labels, Enum& out) {
    const auto* label = member<std::string>(object, field);
    if (!label) return false;
    auto match = std::find(labels.begin(), labels.end(), *label);
    if (match == labels.end()) return false;
    out = static_cast<Enum>(match - labels.begin());
    return true;
}

std::optional<Color> readColor(std::string_view key, const Json& value) {
    if (std::ranges::find(roles, key, &Role::id) == roles.end()) return {};
    const auto* encoded = value.getIf<std::string>();
    if (!encoded || !encoded->starts_with('#')) return {};
    const bool alpha = encoded->size() == 9 && supportsAlpha(key);
    if (!alpha && encoded->size() != 7) return {};
    std::uint32_t rgba{};
    const auto* end = encoded->data() + encoded->size();
    const auto result = std::from_chars(encoded->data() + 1, end, rgba, 16);
    if (result.ec != std::errc{} || result.ptr != end) return {};
    if (!alpha) rgba = (rgba << 8) | 255;
    return Color{std::uint8_t(rgba >> 24), std::uint8_t(rgba >> 16), std::uint8_t(rgba >> 8), std::uint8_t(rgba)};
}

bool readColors(const Object& object, Look& look) {
    const auto* colors = member<Object>(object, "colors");
    if (!colors) return !object.contains("colors");
    for (const auto& [key, value] : *colors) {
        auto color = readColor(key, value);
        if (!color) return false;
        look.colors.emplace(key, *color);
    }
    return true;
}

void readOptions(const Object& object, Look& look) {
    for (auto option : options) {
        if (auto* flag = member<bool>(object, option.key)) look.*option.value = *flag;
    }
    if (auto* scale = member<std::int64_t>(object, "zoom"))
        look.zoom = int(std::clamp<std::int64_t>(*scale, 20, 300));
    if (auto* font = member<std::string>(object, "font"); font && detail::validFontFile(detail::fontPath(*font)))
        look.font = *font;
}

std::optional<Look> fromJson(const Object* object) {
    if (!object) return {};
    const auto* version = member<std::int64_t>(*object, "nuskiAppearance");
    const auto* theme = member<std::string>(*object, "theme");
    if (!version || *version != 1 || !theme) return {};
    Look value;
    value.theme = canonical(*theme);
    if (value.theme.empty()) return {};
    if (!readChoice(*object, "button", buttons, value.controls.buttonStyle)) return {};
    if (!readChoice(*object, "interface", surfaces, value.controls.interfaceStyle)) return {};
    if (!readChoice(*object, "density", densities, value.controls.density)) return {};
    if (!readColors(*object, value)) return {};
    readOptions(*object, value);
    return value;
}

bool validName(std::string_view name) {
    return !name.empty() && name.size() <= 96 && name.find_first_of("\r\n\0", 0, 3) == std::string_view::npos;
}

void readPresets(const Object& source, Library& library) {
    for (const auto& [name, json] : source) {
        if (library.saved.size() == maxPresets) break;
        if (!validName(name)) continue;
        if (auto preset = fromJson(json.getIf<Object>())) library.saved.emplace(name, std::move(*preset));
    }
}

std::optional<Json> loadFile(const fs::path& path) {
    std::error_code error;
    auto size = fs::file_size(path, error);
    if (error || size == 0 || size > maxLibrary) return {};
    std::ifstream file(path, std::ios::binary);
    std::string text(static_cast<std::size_t>(size), '\0');
    if (!file.read(text.data(), static_cast<std::streamsize>(size))) return {};
    return Json::parse(text, parseLimits);
}

std::optional<Json> libraryJson(const Library& library) {
    if (library.saved.size() > maxPresets) return {};
    auto current = toJson(library.current);
    if (!fromJson(current.getIf<Object>())) return {};
    Object presets;
    for (const auto& [name, look] : library.saved) {
        if (!validName(name)) return {};
        auto data = toJson(look);
        if (!fromJson(data.getIf<Object>())) return {};
        presets.emplace(name, std::move(data));
    }
    Object root;
    root["current"] = std::move(current);
    root["presets"] = std::move(presets);
    return Json(std::move(root));
}
} // namespace

std::string encode(const Look& look) {
    return toJson(look).serialize(2);
}

std::optional<Look> decode(std::string_view text) {
    if (text.size() > maxClipboard) return {};
    const auto json = Json::parse(text, parseLimits);
    return json ? fromJson(json->getIf<Object>()) : std::nullopt;
}

bool Library::read(const std::filesystem::path& path) {
    const auto json = loadFile(path);
    const auto* root = json ? json->getIf<Object>() : nullptr;
    if (!root) return false;
    auto look = fromJson(member<Object>(*root, "current"));
    if (!look) return false;
    Library replacement;
    replacement.current = std::move(*look);
    if (auto* presets = member<Object>(*root, "presets")) readPresets(*presets, replacement);
    *this = std::move(replacement);
    return true;
}

bool Library::write(const std::filesystem::path& path) const {
    try {
        auto root = libraryJson(*this);
        if (!root) return false;
        auto text = root->serialize(2);
        if (text.size() > maxLibrary) return false;
        std::error_code error;
        if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), error);
        return !error && core::AtomicFile::write(path, text, nullptr, true);
    } catch (const std::logic_error&) {
        // Invalid UTF-8 or a control enum outside its set of choices.
        return false;
    }
}
} // namespace nuski::appearance
