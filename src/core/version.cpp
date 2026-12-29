// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/core/version.h>

namespace nuski::core {

Version runtimeVersion() noexcept {
    return version();
}

std::string_view runtimeVersionString() noexcept {
    return versionString();
}

} // namespace nuski::core
