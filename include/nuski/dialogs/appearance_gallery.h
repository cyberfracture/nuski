// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include <nuski/dialogs/appearance.h>
#include <nuski/ui/layout.h>

#include <functional>

namespace nuski::appearance {

// The host can label its content controls and draw a sample in each palette tile.
// Set zoomStep to a percentage for document zoom, or zero for one-pixel increments.
struct GalleryOptions {
    Look defaults{.theme = "graphite", .font = {}, .colors = {}};
    std::string contentTitle = "Editor";
    std::string highlightLabel = "Highlight current line";
    std::string fontLabel = "Default font";
    std::string accentGroup = "Content colors";
    std::map<std::string, std::string> colorLabels;
    int baseSize = 16;
    int minZoom = 56;
    int maxZoom = 300;
    int zoomStep = 0;
    bool monospaceOnly = true;
    std::function<void(gfx::Painter&, ui::UiContext&, gfx::RectF, const Scheme&)> sample;
};

using AppearancePreview = std::function<void(const Library&, bool)>;

// Live edits and rollback call preview with commit=false. Only Apply sets it true.
// The host owns persistence, including the choice of profile and settings path.
void gallery(ui::OverlayStack& stack, ui::UiContext& context, Library initial,
             AppearancePreview preview, GalleryOptions options = {});

} // namespace nuski::appearance
