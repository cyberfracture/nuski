// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/desktop/open_external.h>
#include <algorithm>
#include <string>
#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#include <shellapi.h>
#include <climits>
#else
#include <nuski/core/process.h>
#endif

namespace nuski::desktop {
namespace {
bool isValidExternalTarget(std::string_view target) {
    if (target.empty() || target.front() == '-' || target.find_first_not_of(' ') == target.npos)
        return false;
    return !std::any_of(target.begin(), target.end(),
                        [](unsigned char c) { return c < 32 || c == 127; });
}
} // namespace

bool openExternal(std::string_view target) {
    if (!isValidExternalTarget(target))
        return false;
#ifdef _WIN32
    if (target.size() > INT_MAX)
        return false;
    std::wstring wide(target.size(), L'\0');
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, target.data(),
                             static_cast<int>(target.size()), wide.data(), static_cast<int>(wide.size())))
        return false;
    auto result = ShellExecuteW(nullptr, L"open", wide.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    return reinterpret_cast<INT_PTR>(result) > 32;
#elif defined(__APPLE__)
    return core::Process::spawnDetached("open", {std::string(target)});
#elif defined(__linux__)
    return core::Process::spawnDetached("xdg-open", {std::string(target)});
#else
    return false;
#endif
}
} // namespace nuski::desktop
