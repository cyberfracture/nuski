// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/window/window.h>

namespace nuski::window {

struct WindowHandle {
    std::uint32_t index{UINT32_MAX};
    std::uint64_t generation{};
    constexpr explicit operator bool() const noexcept { return generation != 0; }
    constexpr bool operator==(const WindowHandle&) const = default;
};

enum class WindowState { Constructing, Configuring, Visible, Closing, Retired };

// Loop-thread ownership. The loop must outlive the manager. Close is terminal
// and retirement follows delivery of the final CloseEvent on the loop.
class WindowManager {
public:
    explicit WindowManager(EventLoop& loop);
    ~WindowManager();
    WindowManager(const WindowManager&) = delete;
    WindowManager& operator=(const WindowManager&) = delete;

    [[nodiscard]] WindowHandle createNative(const WindowConfig& config = {});
    [[nodiscard]] WindowHandle createHeadless(const WindowConfig& config = {});
    [[nodiscard]] WindowHandle createPopup(WindowHandle parent, const PopupConfig& config = {});
    // Borrowed until retirement. Stale handles resolve to null and Retired.
    [[nodiscard]] Window* get(WindowHandle handle) const noexcept;
    [[nodiscard]] WindowState state(WindowHandle handle) const noexcept;
    [[nodiscard]] WindowHandle parent(WindowHandle handle) const noexcept;
    [[nodiscard]] std::size_t topLevelCount() const noexcept;
    // Reports support in the preferred native backend. Without a native backend,
    // this reflects the always-available headless implementation.
    [[nodiscard]] bool supportsRole(WindowRole role) const noexcept;
    bool close(WindowHandle handle);
    void quitOnLastWindowClosed(bool enabled) noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace nuski::window
