// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/ui/controls.h>

namespace nuski::ui {

// Fit a decoded RGBA icon inside a square of physical pixels, preserving aspect
// ratio. Only alpha contributes. Small reductions (24 px or less) reinforce thin
// lines. Returns an empty mask for invalid images or sizes outside 1..1024.
[[nodiscard]] gfx::MaskImage toolbarIconMask(const gfx::Image& source, unsigned pixels);

// A square icon command sized by UiContext density. The name is exposed to
// accessibility and is also the initial tooltip. Set tooltip independently to
// include a description or shortcut. Selection uses primary button styling.
class ToolbarButton : public ToolButton {
public:
    explicit ToolbarButton(std::string name);
    bool framed{}; // Use a tonal surface at rest.
    bool tinted{}; // Use the accent at rest as well as on hover.

    // The key identifies the image content in the shared atlas. Use a new key
    // when replacing artwork. An empty image clears the mask.
    void setIconImage(std::string key, gfx::Image image);
    SizeF measure(float availableWidth, float availableHeight) override;
    void paint(Painter&, UiContext&) override;
};

} // namespace nuski::ui
