// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <compare>
#include <cstdint>
#include <string_view>

#define NUSKI_VERSION_MAJOR 1
#define NUSKI_VERSION_MINOR 0
#define NUSKI_VERSION_PATCH 0
#define NUSKI_VERSION_ENCODE(major, minor, patch) (((major) * 10000) + ((minor) * 100) + (patch))
#define NUSKI_VERSION NUSKI_VERSION_ENCODE(NUSKI_VERSION_MAJOR, NUSKI_VERSION_MINOR, NUSKI_VERSION_PATCH)
#define NUSKI_VERSION_AT_LEAST(major, minor, patch) (NUSKI_VERSION >= NUSKI_VERSION_ENCODE(major, minor, patch))
#define NUSKI_VERSION_STRING "1.0.0"

#if defined(NUSKI_NO_DEPRECATED_WARNINGS)
#define NUSKI_DEPRECATED(msg)
#else
#define NUSKI_DEPRECATED(msg) [[deprecated(msg)]]
#endif

namespace nuski::core {

struct Version {
    std::uint32_t major{};
    std::uint32_t minor{};
    std::uint32_t patch{};

    constexpr bool operator==(const Version&) const noexcept = default;
    constexpr auto operator<=>(const Version&) const noexcept = default;
};

constexpr Version version() noexcept {
    return {NUSKI_VERSION_MAJOR, NUSKI_VERSION_MINOR, NUSKI_VERSION_PATCH};
}

constexpr std::string_view versionString() noexcept {
    return NUSKI_VERSION_STRING;
}

Version runtimeVersion() noexcept;
std::string_view runtimeVersionString() noexcept;

} // namespace nuski::core
