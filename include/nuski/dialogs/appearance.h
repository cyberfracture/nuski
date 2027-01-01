// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include <nuski/core/theme.h>
#include <nuski/ui/theme_style.h>

#include <array>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace nuski::ui {
class UiContext;
}

namespace nuski::appearance {
using nuski::Color;
using Tokens = ThemeTokens;

// A resolved palette for custom drawing and the equivalent native control tokens.
struct Scheme {
    std::string id;
    std::string name;
    bool dark{};
    Color paper, top, bar, edge;
    Color fg, body, muted, dim;
    Color accent, select, hover, row;
    Color green, yellow, purple, pink, orange;
    ThemeTokens tokens{};
};

// An editable appearance stores the user's original choices, including colors
// which may need contrast correction when resolving a particular scheme.
struct Look {
    std::string theme;
    std::string font;
    int zoom{100};
    ui::ThemeStyle controls{};
    bool reducedMotion{};
    bool framed{};
    bool tint{};
    bool highlight{true};
    bool desktop{};
    std::map<std::string, Color> colors;
    bool operator==(const Look&) const = default;
};

struct Library {
    Look current;
    std::map<std::string, Look> saved;
    // On failure the previous library remains intact.
    bool read(const std::filesystem::path& path);
    bool write(const std::filesystem::path& path) const;
    bool operator==(const Library&) const = default;
};

// Labels are also the persisted control names in version 1 of the format.
inline constexpr std::array buttons{"Classic", "Modern flat", "Soft", "Pill", "Square", "Outline", "Compact"};
inline constexpr std::array surfaces{"Standard", "Sculpted", "Flat", "Minimal", "High contrast", "Desktop"};
inline constexpr std::array densities{"Standard", "Compact", "Comfortable"};

struct Role {
    const char* id;
    const char* name;
    Color Scheme::*editor;
    Color ThemeTokens::*token;
    [[nodiscard]] Color sample(const Scheme& scheme) const noexcept;
};
extern const std::array<Role, 46> roles;
[[nodiscard]] bool supportsAlpha(std::string_view id) noexcept;

// The first entry is a portable System preview. Resolve System at display
// time to use the supplied tokens or the current platform palette.
[[nodiscard]] const std::vector<Scheme>& catalog();
[[nodiscard]] std::string canonical(std::string_view id);
[[nodiscard]] Scheme resolve(std::string_view id, std::optional<Color> custom = {},
                             const ThemeTokens* system = nullptr);
[[nodiscard]] Scheme resolve(const Look& look, const ThemeTokens* system = nullptr);
void applyStyle(ui::UiContext& context, const Look& look);

[[nodiscard]] std::string hex(Color color);
[[nodiscard]] std::string encode(const Look& look);
[[nodiscard]] std::optional<Look> decode(std::string_view text);
} // namespace nuski::appearance
