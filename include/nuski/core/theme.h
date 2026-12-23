// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <type_traits>

namespace nuski {

// Straight sRGB channels. Packed RGBA8 puts R in the least-significant byte.
struct Color {
    std::uint8_t r = 0;
    std::uint8_t g = 0;
    std::uint8_t b = 0;
    std::uint8_t a = 255;

    [[nodiscard]] static constexpr Color fromRgba8(std::uint32_t rgba) noexcept {
        return {static_cast<std::uint8_t>(rgba), static_cast<std::uint8_t>(rgba >> 8),
                static_cast<std::uint8_t>(rgba >> 16), static_cast<std::uint8_t>(rgba >> 24)};
    }

    [[nodiscard]] constexpr std::uint32_t rgba8() const noexcept {
        return std::uint32_t{r} | (std::uint32_t{g} << 8) |
               (std::uint32_t{b} << 16) | (std::uint32_t{a} << 24);
    }

    [[nodiscard]] static Color fromPremultipliedRgba8(std::uint32_t rgba) noexcept;
    [[nodiscard]] std::uint32_t premultipliedRgba8() const noexcept;
    constexpr bool operator==(const Color&) const = default;
};

// Luminance and contrast use straight RGB. Composite translucent colors
// over their displayed background with blend() before measuring them.
[[nodiscard]] double relativeLuminance(Color color) noexcept;
[[nodiscard]] double contrast(Color first, Color second) noexcept;
[[nodiscard]] Color blend(Color foreground, Color background) noexcept;
[[nodiscard]] Color readableText(Color background, Color light = {255, 255, 255},
                                 Color dark = {}) noexcept;
// Prefers shades toward black and white. If neither direction reaches the
// requested ratio, finds the best minimum contrast attainable in RGB8.
[[nodiscard]] Color ensureContrast(Color foreground, Color background, double ratio = 4.5) noexcept;
[[nodiscard]] Color ensureContrastOnAll(Color foreground, std::span<const Color> backgrounds,
                                        double ratio = 4.5) noexcept;

struct ThemeTokens {
    Color window;
    Color surface;
    Color surfaceRaised;
    Color surfaceSunken;
    Color surfaceHover;
    Color surfacePressed;
    Color text;
    Color textSecondary;
    Color textMuted;
    Color textDisabled;
    Color border;
    Color borderStrong;
    Color divider;
    Color focusRing;
    Color accent;
    Color accentHover;
    Color accentPressed;
    Color onAccent;
    Color selection;
    Color onSelection;
    Color link;
    Color linkHover;
    Color success;
    Color onSuccess;
    Color warning;
    Color onWarning;
    Color danger;
    Color onDanger;
    Color info;
    Color onInfo;
    Color tooltip;
    Color onTooltip;
    Color scrim;
    Color shadow;
    Color scrollbar;
    Color windowText;
    Color button;
    Color buttonText;
    Color alternateBase;
    Color linkVisited;
};
static_assert(std::has_unique_object_representations_v<ThemeTokens>);

struct SystemPalette {
    bool dark = false;
    Color window;
    Color surface;
    Color text;
    Color muted;
    Color accent;
    std::optional<Color> windowText{};
    std::optional<Color> button{};
    std::optional<Color> buttonText{};
    std::optional<Color> alternateBase{};
    std::optional<Color> linkVisited{};
};

enum class Theme { System, Midnight, Graphite, Nord, SolarizedDark, Daylight, Paper, Sage, Amber };

// System uses Daylight as the portable fallback.
[[nodiscard]] ThemeTokens themeTokens(Theme theme = Theme::System) noexcept;
[[nodiscard]] ThemeTokens themeTokensFromPalette(const SystemPalette& palette) noexcept;

} // namespace nuski
