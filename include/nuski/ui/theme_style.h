// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <cstdint>
#include <type_traits>

namespace nuski::ui {

enum class ButtonStylePreset : std::uint8_t { Classic, ModernFlat, Soft, Pill, Square, Outline, Compact };
enum class InterfaceStyle : std::uint8_t { Standard, Sculpted, Flat, Minimal, HighContrast, Desktop };
enum class UiDensity : std::uint8_t { Standard, Compact, Comfortable };

// Control geometry and rendering are independent of the color palette.
struct ThemeStyle {
    ButtonStylePreset buttonStyle{ButtonStylePreset::Classic};
    InterfaceStyle interfaceStyle{InterfaceStyle::Standard};
    UiDensity density{UiDensity::Standard};
    constexpr bool operator==(const ThemeStyle&) const = default;
};
static_assert(std::has_unique_object_representations_v<ThemeStyle>);

} // namespace nuski::ui
