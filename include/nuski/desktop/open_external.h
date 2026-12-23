// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <functional>
#include <string_view>

namespace nuski::desktop {
// Launch the system handler for a trusted URI or path. Success indicates launch only.
bool openExternal(std::string_view uriOrPath);

#ifdef __linux__
class DbusSession;

// Borrow fd only for the duration of this call. Returns whether queued.
// done reports the final portal response or failure (possibly synchronous).
// Destroying the session cancels outstanding callbacks.
bool openFileViaPortal(DbusSession&, int fd, std::string_view parentWindow, std::function<void(bool)> done);
bool printPdfViaPortal(DbusSession&, int fd, std::string_view title, std::string_view parentWindow,
                       std::function<void(bool)> done);
#endif
} // namespace nuski::desktop
