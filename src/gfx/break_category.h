// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include <cstdint>

namespace nuski::gfx::detail {
enum class BreakCategory : std::uint8_t { Other, Initial, Final, Mark, ReservedEmoji };
BreakCategory breakCategory(char32_t cp) noexcept;
} // namespace nuski::gfx::detail
