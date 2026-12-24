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
    void paint(Painter&, const UiContext&, RectF, float radius, float width = 1) const;
};

ControlSurface desktopFace(const Widget&, const ThemeTokens&);
ButtonAppearance desktopButton(const Button&, const UiContext&);
void desktopCombo(Painter&, UiContext&, ComboBox&);
void desktopCheck(Painter&, UiContext&, ToggleSwitch&);
ControlSurface tonal(const Widget&, const ThemeTokens&, ThemeStyle = {});
bool isPushButton(const Button&);
ThemeStyle buttonStyle(const Button&, ThemeStyle);
float buttonPadding(const Button&, ThemeStyle);
ButtonAppearance button(const Button&, const UiContext&);
void paintButton(Painter&, const UiContext&, const Button&, const ButtonAppearance&);
bool buttonText(Painter&, UiContext&, RectF, std::string_view, Color, bool centered = false);
void chevronDown(Painter&, UiContext&, RectF, Color);
void focusStroke(Painter&, const UiContext&, const Widget& owner, RectF, float radius, Color,
                 Color separator = {0, 0, 0, 0});
void focusRing(Painter&, const UiContext&, const Widget&, Color, std::optional<float> paintedRadius);
} // namespace nuski::ui::chrome
