// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include <nuski/ui/controls.h>

namespace nuski::ui::chrome {
struct ChromePalette {
    explicit ChromePalette(const ThemeTokens&);
    bool dark;
    Color hairline, selectionRim, band;
};

struct ControlSurface {
    Color fill, rim, top, bottom;
    Color ring(Color preferred) const;
    void paint(Painter&, const UiContext&, RectF, float radius) const;
};

ControlSurface desktopFace(const Widget&, const ThemeTokens&);
void desktopCombo(Painter&, UiContext&, ComboBox&);
void desktopCheck(Painter&, UiContext&, ToggleSwitch&);
ControlSurface tonal(const Widget&, const ThemeTokens&);
ControlSurface button(const Button&, const UiContext&);
bool filled(const Button&);
bool selected(const Button&);
bool buttonText(Painter&, UiContext&, RectF, std::string_view, Color, bool centered = false);
void chevronDown(Painter&, UiContext&, RectF, Color);
void focusStroke(Painter&, const UiContext&, const Widget& owner, RectF, float radius, Color,
                 Color separator = {0, 0, 0, 0});
void focusRing(Painter&, const UiContext&, const Widget&, Color);
} // namespace nuski::ui::chrome
