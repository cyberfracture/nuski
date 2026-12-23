// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include <nuski/ui/overlays.h>

#include <array>
#include <optional>
#include <string_view>

namespace nuski::ui {
class LineEdit;
class Slider;
}

namespace nuski::dialogs {
class ColorPickerDialog : public ui::ModalDialog {
public:
    explicit ColorPickerDialog(Color initial = {});
    void setColor(Color color);
    Color selectedColor() const noexcept { return color_; }
    bool setHex(std::string_view hex);
    void setAlphaEnabled(bool enabled);
    bool alphaEnabled() const noexcept { return alphaEnabled_; }

    // Contrast is measured after compositing over the supplied opaque surface.
    void setContrastTarget(Color bg, double minRatio = 4.5);
    void clearContrastTarget();
    std::optional<double> contrastRatio() const noexcept;
    void autoFixContrast();
    bool onKey(const ui::KeyEvent&, ui::UiContext&) override;

    Signal<Color> colorChanged;
    Signal<Color> colorAccepted;

private:
    class Field;
    class Sample;
    void addInputs();
    void addSwatches();
    void addActions();
    void edit(std::size_t index, std::string_view text);
    void apply(Color color, bool fromField, ui::LineEdit* source = nullptr);
    void syncInputs(ui::LineEdit* source);
    void updateContrast();
    void acceptValid();

    Color color_{};
    bool alphaEnabled_{}, syncing_{};
    Field* plane_{};
    Field* hue_{};
    Sample* sample_{};
    std::array<ui::LineEdit*, 4> inputs_{};
    ui::CheckBox* alphaToggle_{};
    ui::Slider* alpha_{};
    ui::Button* ok_{};
    std::optional<Color> background_;
    double minimum_{4.5};
    ui::FlexBox* contrastRow_{};
    ui::Label* ratio_{};
    ui::StatusPill* badge_{};
    ui::Button* fix_{};
};
} // namespace nuski::dialogs
