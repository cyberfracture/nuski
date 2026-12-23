// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/core/theme.h>

#include <algorithm>
#include <array>
#include <cmath>

namespace nuski {
namespace {

constexpr unsigned maxChannel = 255;
constexpr Color black{};
constexpr Color white{255, 255, 255};

constexpr Color rgb(std::uint32_t hex) noexcept {
    return {static_cast<std::uint8_t>(hex >> 16), static_cast<std::uint8_t>(hex >> 8),
            static_cast<std::uint8_t>(hex)};
}

constexpr Color withAlpha(Color color, std::uint8_t alpha) noexcept {
    color.a = alpha;
    return color;
}

constexpr std::uint8_t premultiply(unsigned channel, unsigned alpha) noexcept {
    return static_cast<std::uint8_t>((channel * alpha + maxChannel / 2) / maxChannel);
}

constexpr std::uint8_t unpremultiply(unsigned channel, unsigned alpha) noexcept {
    const auto straight = (channel * maxChannel + alpha / 2) / alpha;
    return static_cast<std::uint8_t>(std::min(straight, maxChannel));
}

constexpr double pow24(double base) noexcept {
    const double sq = base * base;
    double root = 1.0;
    for (int i = 0; i < 24; ++i) {
        const double r2 = root * root;
        root = 0.2 * (4.0 * root + sq / (r2 * r2));
    }
    return sq * root;
}

constexpr double linearChannel(double srgb) noexcept {
    return srgb <= 0.04045 ? srgb / 12.92 : pow24((srgb + 0.055) / 1.055);
}

constexpr std::array<double, 256> luminanceTable() noexcept {
    std::array<double, 256> table{};
    for (std::size_t i = 0; i < table.size(); ++i) {
        table[i] = linearChannel(static_cast<double>(i) / maxChannel);
    }
    return table;
}

constexpr auto linearLuminance = luminanceTable();

double minimumContrast(Color color, std::span<const Color> backgrounds) noexcept {
    double result = 21.0;
    for (const Color background : backgrounds) {
        result = std::min(result, contrast(color, background));
    }
    return result;
}

Color shade(Color base, Color end, unsigned amount) noexcept {
    const auto channel = [amount](unsigned start, unsigned finish) {
        return static_cast<std::uint8_t>(
            (start * (maxChannel - amount) + finish * amount + maxChannel / 2) / maxChannel);
    };
    return {channel(base.r, end.r), channel(base.g, end.g), channel(base.b, end.b), base.a};
}

// Between adjacent background luminances the worst contrast peaks at the
// geometric mean of their WCAG-offset values. Check the two RGB8 samples
// straddling that peak for each red/green pair. Blue decreases as green rises.
void refineGap(double low, double high, Color& best, double& score) noexcept {
    const double peak = std::sqrt(low * high);
    if (peak <= low * score) return;
    const auto consider = [&](unsigned r, unsigned g, unsigned b) {
        const Color candidate{static_cast<std::uint8_t>(r), static_cast<std::uint8_t>(g),
                              static_cast<std::uint8_t>(b), best.a};
        const double value = relativeLuminance(candidate) + 0.05;
        const double result = std::min(value / low, high / value);
        if (result > score) {
            best = candidate;
            score = result;
        }
    };
    for (unsigned r = 0; r <= maxChannel; ++r) {
        unsigned b = maxChannel;
        for (unsigned g = 0; g <= maxChannel; ++g) {
            const double rg = 0.2126 * linearLuminance[r] + 0.7152 * linearLuminance[g];
            if (rg + 0.05 >= high / score) break;
            if (rg + 0.0722 + 0.05 <= low * score) continue;
            while (b && rg + 0.0722 * linearLuminance[b] + 0.05 > peak) --b;
            consider(r, g, b);
            if (b < maxChannel) consider(r, g, b + 1);
        }
    }
}

Color bestBetweenSurfaces(Color best, double score, std::span<const Color> backgrounds) noexcept {
    // The extrema (black and white) have already been checked. Walk the
    // distinct luminances in order without allocating in this noexcept API.
    double low = 0;
    for (;;) {
        double high = 2;
        for (Color color : backgrounds) {
            const double value = relativeLuminance(color) + 0.05;
            if (value > low) high = std::min(high, value);
        }
        if (high == 2) return best;
        if (low > 0) refineGap(low, high, best, score);
        low = high;
    }
}

struct Palette {
    std::uint32_t window;
    std::uint32_t surface;
    std::uint32_t raised;
    std::uint32_t sunken;
    std::uint32_t text;
    std::uint32_t accent;
};

constexpr std::array palettes{
    Palette{0x111827, 0x172033, 0x202C43, 0x0B1220, 0xEEF3FF, 0x8CB8FF}, // Midnight
    Palette{0x18191B, 0x212225, 0x2C2E32, 0x111214, 0xF3F4F5, 0xA9B8F9}, // Graphite
    Palette{0x2E3440, 0x343D4D, 0x3B4252, 0x262C37, 0xECEFF4, 0x88C0D0}, // Nord
    Palette{0x002B36, 0x073642, 0x124551, 0x00212A, 0xEEE8D5, 0x2AA198}, // Solarized Dark
    Palette{0xF1F4F9, 0xFFFFFF, 0xFFFFFF, 0xE5EAF2, 0x161D2F, 0x2457B5}, // Daylight
    Palette{0xF5F1E7, 0xFFFCF5, 0xFFFFFF, 0xEAE2D2, 0x302B23, 0x775132}, // Paper
    Palette{0xEAF0E8, 0xF6FAF4, 0xFCFFFA, 0xDDE8DB, 0x202F24, 0x306442}, // Sage
    Palette{0xFCF2DE, 0xFFFAEF, 0xFFFDFA, 0xF4E6C9, 0x352A1D, 0x8D4C0F}, // Amber
};

constexpr auto systemFallback = static_cast<unsigned>(Theme::Daylight) - 1;

void setTextAndControls(ThemeTokens& tokens, Color text, Color accent,
                        std::span<const Color> surfaces) noexcept {
    tokens.text = ensureContrastOnAll(text, surfaces);
    const auto muted = [&](std::uint8_t opacity) {
        return ensureContrastOnAll(blend(withAlpha(text, opacity), tokens.surface), surfaces);
    };
    tokens.textSecondary = muted(200);
    tokens.textMuted = muted(164);
    tokens.textDisabled = muted(130);
    tokens.border = blend(withAlpha(text, 45), tokens.surface);
    tokens.borderStrong = ensureContrastOnAll(tokens.border, surfaces, 3.0);
    tokens.divider = blend(withAlpha(text, 30), tokens.surface);
    tokens.accent = ensureContrastOnAll(accent, surfaces);
    tokens.onAccent = readableText(tokens.accent);
    tokens.accentHover = ensureContrast(blend(withAlpha(tokens.onAccent, 18), tokens.accent),
                                       tokens.onAccent);
    tokens.accentPressed = ensureContrast(blend(withAlpha(tokens.onAccent, 30), tokens.accent),
                                          tokens.onAccent);
    tokens.focusRing = tokens.accent;
    tokens.selection = blend(withAlpha(tokens.accent, 72), tokens.surface);
    tokens.onSelection = readableText(tokens.selection);
    tokens.link = tokens.accent;
    tokens.linkHover = ensureContrastOnAll(blend(withAlpha(text, 42), tokens.link), surfaces);
    tokens.scrollbar = tokens.borderStrong;
}

void setPaletteTextAndControls(ThemeTokens& tokens, Color text, Color muted, Color accent,
                               std::span<const Color> surfaces) noexcept {
    tokens.text = ensureContrastOnAll(text, surfaces);
    tokens.textSecondary = ensureContrastOnAll(muted, surfaces);
    const auto mutedText = [&](std::uint8_t opacity) {
        return ensureContrastOnAll(blend(withAlpha(tokens.text, opacity), tokens.surface), surfaces);
    };
    tokens.textMuted = mutedText(164);
    tokens.textDisabled = mutedText(130);
    tokens.border = blend(withAlpha(tokens.text, 45), tokens.surface);
    tokens.borderStrong = ensureContrastOnAll(tokens.border, surfaces, 3.0);
    tokens.divider = blend(withAlpha(tokens.text, 30), tokens.surface);
    tokens.accent = ensureContrastOnAll(accent, surfaces, 3.0);
    tokens.onAccent = readableText(tokens.accent);
    tokens.accentHover = ensureContrast(blend(withAlpha(tokens.onAccent, 18), tokens.accent),
                                       tokens.onAccent);
    tokens.accentPressed = ensureContrast(blend(withAlpha(tokens.onAccent, 30), tokens.accent),
                                          tokens.onAccent);
    tokens.focusRing = tokens.accent;
    tokens.selection = blend(withAlpha(tokens.accent, 72), tokens.surface);
    tokens.onSelection = ensureContrast(readableText(tokens.selection), tokens.selection);
    tokens.link = ensureContrastOnAll(tokens.accent, surfaces);
    tokens.linkHover = ensureContrastOnAll(blend(withAlpha(tokens.text, 42), tokens.link), surfaces);
    tokens.scrollbar = tokens.borderStrong;
}

void setStatusAndOverlays(ThemeTokens& tokens, std::span<const Color> surfaces) noexcept {
    tokens.success = ensureContrastOnAll(rgb(0x348455), surfaces);
    tokens.onSuccess = readableText(tokens.success);
    tokens.warning = ensureContrastOnAll(rgb(0xA36713), surfaces);
    tokens.onWarning = readableText(tokens.warning);
    tokens.danger = ensureContrastOnAll(rgb(0xC74750), surfaces);
    tokens.onDanger = readableText(tokens.danger);
    tokens.info = ensureContrastOnAll(rgb(0x387DB3), surfaces);
    tokens.onInfo = readableText(tokens.info);
    const bool dark = relativeLuminance(tokens.window) < 0.5;
    tokens.tooltip = dark ? rgb(0xEEF2F8) : rgb(0x252933);
    tokens.onTooltip = readableText(tokens.tooltip);
    tokens.scrim = withAlpha(black, dark ? 160 : 104);
    tokens.shadow = withAlpha(black, dark ? 112 : 52);
}

void setSemanticRoles(ThemeTokens& tokens, std::span<const Color> surfaces) noexcept {
    tokens.windowText = ensureContrast(tokens.text, tokens.window);
    tokens.button = tokens.surfaceRaised;
    tokens.buttonText = ensureContrast(tokens.text, tokens.button);
    tokens.alternateBase = ensureContrast(blend(withAlpha(tokens.text, 8), tokens.surface), tokens.text);
    const auto visited = blend(withAlpha(rgb(0x8954C4), 160), tokens.link);
    tokens.linkVisited = ensureContrastOnAll(visited, surfaces);
}

} // namespace

Color Color::fromPremultipliedRgba8(std::uint32_t rgba) noexcept {
    const auto packed = fromRgba8(rgba);
    if (packed.a == 0) {
        return {0, 0, 0, 0};
    }
    return {unpremultiply(packed.r, packed.a), unpremultiply(packed.g, packed.a),
            unpremultiply(packed.b, packed.a), packed.a};
}

std::uint32_t Color::premultipliedRgba8() const noexcept {
    return Color{premultiply(r, a), premultiply(g, a), premultiply(b, a), a}.rgba8();
}

double relativeLuminance(Color color) noexcept {
    return 0.2126 * linearLuminance[color.r] + 0.7152 * linearLuminance[color.g] +
           0.0722 * linearLuminance[color.b];
}

double contrast(Color first, Color second) noexcept {
    const auto [darker, lighter] = std::minmax(
        {relativeLuminance(first), relativeLuminance(second)});
    return (lighter + 0.05) / (darker + 0.05);
}

Color blend(Color foreground, Color background) noexcept {
    const unsigned front = foreground.a * maxChannel;
    const unsigned back = background.a * (maxChannel - foreground.a);
    const unsigned alpha = front + back;
    if (alpha == 0) {
        return {0, 0, 0, 0};
    }
    const auto channel = [&](unsigned fg, unsigned bg) {
        return static_cast<std::uint8_t>((fg * front + bg * back + alpha / 2) / alpha);
    };
    return {channel(foreground.r, background.r), channel(foreground.g, background.g),
            channel(foreground.b, background.b),
            static_cast<std::uint8_t>((alpha + maxChannel / 2) / maxChannel)};
}

Color readableText(Color background, Color light, Color dark) noexcept {
    return contrast(light, background) >= contrast(dark, background) ? light : dark;
}

Color ensureContrast(Color foreground, Color background, double ratio) noexcept {
    return ensureContrastOnAll(foreground, std::span(&background, 1), ratio);
}

Color ensureContrastOnAll(Color foreground, std::span<const Color> backgrounds, double ratio) noexcept {
    auto best = foreground;
    auto score = minimumContrast(foreground, backgrounds);
    if (backgrounds.empty() || score >= ratio) {
        return best;
    }
    for (unsigned amount = 1; amount <= maxChannel; ++amount) {
        const auto lighter = shade(foreground, white, amount);
        const auto darker = shade(foreground, black, amount);
        const auto lightScore = minimumContrast(lighter, backgrounds);
        const auto darkScore = minimumContrast(darker, backgrounds);
        const bool preferLight = lightScore > darkScore;
        const auto candidateScore = preferLight ? lightScore : darkScore;
        if (candidateScore > score) {
            best = preferLight ? lighter : darker;
            score = candidateScore;
        }
        if (score >= ratio) return best;
    }
    return bestBetweenSurfaces(best, score, backgrounds);
}

ThemeTokens themeTokens(Theme theme) noexcept {
    const auto index = static_cast<unsigned>(theme) - 1;
    const auto& palette = palettes[index < palettes.size() ? index : systemFallback];
    const auto text = rgb(palette.text);
    ThemeTokens tokens{};
    tokens.window = rgb(palette.window);
    tokens.surface = rgb(palette.surface);
    tokens.surfaceRaised = rgb(palette.raised);
    tokens.surfaceSunken = rgb(palette.sunken);
    tokens.surfaceHover = blend(withAlpha(text, 12), tokens.surface);
    tokens.surfacePressed = blend(withAlpha(text, 22), tokens.surface);
    const std::array surfaces{tokens.window, tokens.surface, tokens.surfaceRaised,
                              tokens.surfaceSunken, tokens.surfaceHover, tokens.surfacePressed};
    setTextAndControls(tokens, text, rgb(palette.accent), surfaces);
    setStatusAndOverlays(tokens, surfaces);
    setSemanticRoles(tokens, surfaces);
    return tokens;
}

ThemeTokens themeTokensFromPalette(const SystemPalette& palette) noexcept {
    ThemeTokens tokens{};
    const Color fallback = palette.dark ? black : white;
    tokens.window = blend(palette.window, fallback);
    tokens.surface = blend(palette.surface, tokens.window);
    tokens.surfaceRaised = shade(tokens.surface, white, palette.dark ? 28 : 42);
    tokens.surfaceSunken = shade(tokens.surface, black, palette.dark ? 28 : 18);
    const auto text = blend(palette.text, tokens.surface);
    tokens.surfaceHover = blend(withAlpha(text, 12), tokens.surface);
    tokens.surfacePressed = blend(withAlpha(text, 22), tokens.surface);
    const std::array surfaces{tokens.window, tokens.surface, tokens.surfaceRaised,
                              tokens.surfaceSunken, tokens.surfaceHover, tokens.surfacePressed};
    const auto muted = blend(palette.muted, tokens.surface);
    const auto accent = blend(palette.accent, tokens.surface);
    setPaletteTextAndControls(tokens, text, muted, accent, surfaces);
    setStatusAndOverlays(tokens, surfaces);
    setSemanticRoles(tokens, surfaces);
    const auto over = [](std::optional<Color> role, Color base, Color background) {
        return role ? blend(*role, background) : base;
    };
    tokens.windowText = ensureContrast(over(palette.windowText, tokens.windowText, tokens.window),
                                       tokens.window);
    tokens.button = over(palette.button, tokens.button, tokens.window);
    tokens.buttonText = ensureContrast(over(palette.buttonText, tokens.text, tokens.button), tokens.button);
    if (palette.alternateBase)
        tokens.alternateBase = ensureContrast(blend(*palette.alternateBase, tokens.surface), tokens.text);
    if (palette.linkVisited)
        tokens.linkVisited = ensureContrastOnAll(blend(*palette.linkVisited, tokens.surface), surfaces);
    return tokens;
}

} // namespace nuski
