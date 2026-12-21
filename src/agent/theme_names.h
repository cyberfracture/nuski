// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/core/theme.h>

#include <array>
#include <string_view>

namespace nuski::agent::detail {

// Audit reports must use names that can be replayed in view.configure and audit.sweep.
inline constexpr auto themeNames = std::to_array<std::string_view>({
    "System", "Midnight", "Graphite", "Nord", "SolarizedDark", "Daylight", "Paper", "Sage", "Amber"
});
static_assert(themeNames.size() == static_cast<std::size_t>(Theme::Amber) + 1);

} // namespace nuski::agent::detail
