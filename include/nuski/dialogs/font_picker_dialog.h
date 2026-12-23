// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include <nuski/ui/overlays.h>

#include <cstdint>
#include <string>
#include <vector>

namespace nuski::ui {
class LineEdit;
class SpinBox;
class VirtualList;
}

namespace nuski::dialogs {
// Paths are UTF-8. A collection can contain several weights at the same path.
struct FontOption {
    std::string family;
    std::string path;
    bool monospace{false};
    std::uint16_t weight{400};
    std::uint32_t faceIndex{};
    bool italic{};
};

struct FontSelection {
    std::string family;
    std::string path;
    float sizePt{14.f};
    bool monospaceOnly{false};
    std::uint16_t weight{400};
    std::uint32_t faceIndex{};
    bool operator==(const FontSelection&) const = default;
};

class FontPickerDialog : public ui::ModalDialog {
public:
    FontPickerDialog();
    // Injection before layout bypasses system discovery, even for an empty list.
    void setFonts(std::vector<FontOption> fonts);
    void setSelection(FontSelection selection);
    FontSelection selectedFont() const { return selection_; }
    Signal<FontSelection> fontChanged;
    Signal<FontSelection> fontAccepted;
    gfx::SizeF measure(float, float) override;
    bool onKey(const ui::KeyEvent&, ui::UiContext&) override;

private:
    class Specimen;
    void addFilters();
    void addActions();
    void rebuild(FontSelection desired);
    void selectFamily(FontSelection desired);
    void selectFace(FontSelection desired);
    void publish(FontSelection next);
    void acceptValid();

    bool loaded_{}, syncing_{}, discovering_{}, classifyMono_{};
    std::vector<FontOption> fonts_;
    FontSelection selection_;
    ui::LineEdit* search_{};
    ui::CheckBox* mono_{};
    ui::VirtualList* families_{};
    ui::VirtualList* weights_{};
    ui::SpinBox* size_{};
    ui::Button* ok_{};
    Specimen* specimen_{};
    std::vector<std::size_t> faces_;
};
} // namespace nuski::dialogs
