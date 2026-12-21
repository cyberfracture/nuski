// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#if defined(__linux__)
#include <string>
#include <string_view>
#include <vector>

namespace nuski::window {
class Window;
struct FileDialogOptions;

namespace detail {
enum class PortalStatus { Selected, Cancelled, Unavailable };

struct PortalResult {
    PortalStatus status{PortalStatus::Unavailable};
    std::vector<std::string> paths;
};

PortalResult portalOpenFileDialog(const Window* parent, const FileDialogOptions& opts,
                                  std::string_view busAddressOverride = {});
PortalResult portalSaveFileDialog(const Window* parent, const FileDialogOptions& opts,
                                  std::string_view busAddressOverride = {});
PortalResult portalSelectFolderDialog(const Window* parent, const FileDialogOptions& opts,
                                      std::string_view busAddressOverride = {});
} // namespace detail
} // namespace nuski::window
#endif
