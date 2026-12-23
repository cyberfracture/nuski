// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/core/theme.h>
#include <nuski/ui/theme_style.h>

namespace nuski::ui {

enum class ButtonVariant { Primary, Tonal, Ghost, Danger, Outline, AccentText };
enum class ButtonSize { Regular, Compact };

// Intrinsic dimensions in logical pixels. Padding is per side.
struct ButtonMetrics {
    float height, compactHeight;
    float padding, compactPadding;
    float radius;
};

struct ButtonVisualState {
    ButtonVariant variant{ButtonVariant::Tonal};
    ButtonSize size{ButtonSize::Regular};
    bool enabled{true};
    bool hovered{};
    bool pressed{};
    bool checked{};
    bool focused{};
    bool isDefault{};
    bool loading{};
};

struct ButtonAppearance {
    Color fill, text, border, focusRing;
    Color gradientTop;
    Color focusSeparator{0, 0, 0, 0};
    // Inner stroke when no single color can contrast with both window and fill.
    Color borderSeparator{0, 0, 0, 0};
    float radius{};
    float borderWidth{};
    bool dottedFocus{};
    bool checkedIndicator{};
};

[[nodiscard]] ButtonMetrics resolveButtonMetrics(ButtonStylePreset) noexcept;
[[nodiscard]] ButtonMetrics resolveButtonMetrics(ButtonStylePreset, const ThemeStyle&) noexcept;
[[nodiscard]] ButtonAppearance resolveButtonAppearance(const ThemeTokens&, const ThemeStyle&,
                                                        const ButtonVisualState&,
                                                        float arrangedHeight) noexcept;

} // namespace nuski::ui
