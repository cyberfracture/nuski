// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/core/event_loop.h>
#include <nuski/core/signal.h>
#include <nuski/gfx/image.h>
#include <string>
#include <vector>

namespace nuski::desktop {

class DbusSession;

struct TrayAction {
    std::string id;
    std::string label;
};

struct TrayOptions {
    std::string title{"Nuski"};
    std::string iconName{"application-x-executable"};
    gfx::Image icon; // Optional RGBA8 icon, up to 128 x 128.
    std::vector<gfx::Image> icons; // Optional multi-size RGBA8 icons, each up to 128 x 128.
    std::vector<TrayAction> menu;
};

// Construct on the UI thread. The loop must outlive the icon. Check availability
// before hiding a window, since Linux registration is asynchronous.
class SystemTrayIcon final {
public:
    explicit SystemTrayIcon(EventLoop&, TrayOptions = {});
#ifdef __linux__
    // Use a dedicated session for the lifetime of the exported item.
    explicit SystemTrayIcon(std::unique_ptr<DbusSession>, TrayOptions = {});
    // Update the exported StatusNotifierItem and DBusMenu on the loop thread.
    void setIcon(gfx::Image);
    void setIcons(std::vector<gfx::Image>);
    void setTitle(std::string);
    void setTooltip(std::string title, std::string body);
    void setMenu(std::vector<TrayAction>);
#endif
    ~SystemTrayIcon();
    [[nodiscard]] bool isAvailable() const noexcept;

    Signal<> activated;
    Signal<std::string> menuActionTriggered;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace nuski::desktop
