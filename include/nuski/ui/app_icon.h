// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/gfx/image.h>

#include <filesystem>
#include <string>
#include <vector>

namespace nuski::gfx { class Painter; }

namespace nuski::ui {
class UiContext;

// Bounded local artwork for a toolbar or application icon. Missing, oversized
// or undecodable images return an empty result.
[[nodiscard]] gfx::Image loadIconImage(const std::filesystem::path& path);

// Multi-resolution PNGs for native windows, tray entries and custom chrome.
class AppIcon {
public:
    // Search assets/icons/SIZE.png, assets/NAME-SIZE.png, then the sibling
    // icons/hicolor/SIZExSIZE/apps/NAME.png. Fall back to assets/NAME.png.
    // Each load replaces the previous set. The name is a single application ID.
    void load(const std::filesystem::path& assets, std::string name);
    void apply(UiContext& context) const;

    // Smallest raster covering the requested physical size, or the largest
    // available raster. Returns an empty image if no artwork could be loaded.
    [[nodiscard]] const gfx::Image& image(unsigned pixels) const noexcept;
    void draw(gfx::Painter& painter, UiContext& context, gfx::RectF box) const;

private:
    std::string key_;
    std::vector<gfx::Image> sizes_;
};

} // namespace nuski::ui
