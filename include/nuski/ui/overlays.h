// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include <nuski/ui/controls.h>

namespace nuski::ui {
class PopupMenu : public Widget {
public:
    PopupMenu();
    Button& addItem(std::string key, std::string title, bool checkable = false, bool checked = false);
    void addSeparator();
    void highlight(size_t index);
    Signal<std::string> triggered;
    Signal<> dismissed;
    float minimumWidth{140};
    SizeF measure(float, float) override;
    void arrange(RectF) override;
    void paint(Painter&, UiContext&) override;
    bool onMove(const PointerMoveEvent&, UiContext&) override;
    bool onScroll(const ScrollEvent&, UiContext&) override;
    bool onKey(const KeyEvent&, UiContext&) override;
    void onDismiss(UiContext&) override { dismissed.emit(); }

private:
    void step(int direction);
    void choose(size_t index, UiContext&);
    void layoutItems();
    std::vector<std::string> keys_;
    std::vector<bool> checkable_;
    size_t current_{};
    float offset_{}, contentHeight_{};
};

class ModalDialog : public FlexBox {
public:
    explicit ModalDialog(std::string title);
    Label& heading;
    FlexBox& body;
    FlexBox& buttonBar;
    Signal<bool> finished;
    void accept();
    void reject();
    void paint(Painter&, UiContext&) override;
    bool onKey(const KeyEvent&, UiContext&) override;
    void onDismiss(UiContext&) override;

private:
    void finish(bool result);
    bool accepted_{}, done_{};
};

class ConfirmDialog : public ModalDialog {
public:
    ConfirmDialog(std::string title, std::string message, std::string confirm = "Confirm");
};
} // namespace nuski::ui
