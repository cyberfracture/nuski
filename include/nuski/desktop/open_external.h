// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <string_view>

namespace nuski::desktop {
// Launch the system handler for a trusted URI or path. Success indicates launch only.
bool openExternal(std::string_view uriOrPath);
} // namespace nuski::desktop
