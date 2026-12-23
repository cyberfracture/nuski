// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "buttons.h"

#include <nuski/ui/icons.h>
#include <nuski/ui/overlays.h>

#include <array>
#include <utility>

namespace nuski::gallery {
namespace {
using namespace ui;
using Json = core::JsonValue;

struct Example {
    ButtonVariant variant;
    const char* style;
    const char* caption;
    const char* id;
};

constexpr std::array styles{
    Example{ButtonVariant::Primary, "Primary", "Save", "save"},
    Example{ButtonVariant::Tonal, "Tonal", "Cancel", "cancel"},
    Example{ButtonVariant::Outline, "Outline", "Browse…", "browse"},
    Example{ButtonVariant::Ghost, "Ghost", "Dismiss", "dismiss"},
    Example{ButtonVariant::AccentText, "Accent text", "Change", "change"},
    Example{ButtonVariant::Danger, "Danger", "Delete…", "delete"},
};

void assignIcon(ToolButton& button, std::string_view svg) {
    button.setMaskProvider(button.semanticId, [svg](unsigned px) { return icons::render(svg, px); });
}

void exportOptions(PopupMenu& popup) {
    popup.addItem("png", "Export as PNG");
    popup.addItem("pdf", "Export as PDF");
}

class ButtonPage final : public FlexBox {
public:
    ButtonPage(PageHeader& header, Json::Array& catalog, Widget& appearance)
        : FlexBox(Direction::Column, 14), catalog_(catalog) {
        semanticId = "buttons";
        auto& reset = item(header.actions.emplace<ToolButton>("", "Reset examples"), "ToolButton", "reset");
        assignIcon(reset, icons::refresh);
        reset.showTextBesideIcon = true;
        reset.keep(reset.clicked.connect(WeakRef<ButtonPage>(*this), &ButtonPage::resetExamples));
        addPresetSelector(appearance);
        addStyles();
        addToolbar();
        addStates();
        feedback_ = &item(emplace<Label>("Select a button to see its action.", 13.f, true), "Label", "result");
    }

private:
    Json::Array& catalog_;
    Label* feedback_{};
    SegmentedControl* size_{};
    ToggleButton* pin_{};
    ToggleSwitch* loading_{};
    ToggleSwitch* enabled_{};

    template<class T>
    T& item(T& widget, std::string type, std::string id) {
        widget.semanticId = "buttons/" + id;
        catalog_.emplace_back(Json::Object{{"type", std::move(type)}, {"semanticId", widget.semanticId}});
        return widget;
    }

    SectionCard& section(std::string title) {
        auto& card = emplace<SectionCard>(std::move(title));
        card.padding = 16;
        card.gap = 12;
        card.flexShrink = 0;
        return card;
    }

    void show(std::string message) {
        feedback_->accessibleName = std::move(message);
    }

    void addPresetSelector(Widget& host) {
        host.emplace<Label>("Button Style", 13.f, true);
        auto& selector = item(host.emplace<ComboBox>(std::vector<std::string>{
            "Classic", "Modern Flat", "Soft", "Pill", "Square", "Outline", "Compact"}), "ComboBox", "style");
        selector.accessibleName = "Button Style";
        selector.keep(selector.changed.connect(WeakRef<ButtonPage>(*this), [](ButtonPage& page, size_t index) {
            if (auto* ctx = page.contextPtr()) ctx->setButtonStyle(static_cast<ButtonStylePreset>(index));
        }));
    }

    void resetExamples() {
        size_->select(0);
        pin_->setChecked(true);
        loading_->setChecked(true);
        enabled_->setChecked(false);
        show("Examples reset.");
    }

    void confirmDelete() {
        auto* host = OverlayStack::ancestor(*this);
        if (!host || !contextPtr()) return;
        auto dialog = std::make_unique<ConfirmDialog>("Delete draft?", "This only affects the sample draft.",
                                                      "Delete", ConfirmationKind::Destructive);
        dialog->semanticId = "buttons/confirmation";
        dialog->buttonBar.children().front()->semanticId = "buttons/confirmation/cancel";
        dialog->buttonBar.children().back()->semanticId = "buttons/confirmation/delete";
        dialog->keep(dialog->finished.connect(WeakRef<ButtonPage>(*this), [](ButtonPage& page, bool accepted) {
            page.show(accepted ? "Sample draft deleted." : "Draft kept.");
        }));
        host->push(std::move(dialog), *contextPtr());
    }

    void addStyle(FlexBox& row, const Example& style) {
        auto& cell = row.emplace<FlexBox>(Direction::Column, 8.f);
        cell.preferred.width = 1;
        cell.flexGrow = 1;
        cell.align = Align::Center;
        auto& button = item(cell.emplace<Button>(style.caption, style.variant), "Button", style.id);
        cell.emplace<Label>(style.style, 13.f, true);
        button.keep(size_->changed.connect(WeakRef<Button>(button), [](Button& b, size_t index) {
            b.buttonSize = index == 0 ? ButtonSize::Regular : ButtonSize::Compact;
        }));
        button.keep(button.clicked.connect(WeakRef<ButtonPage>(*this), [style](ButtonPage& page) {
            if (style.variant == ButtonVariant::Danger) page.confirmDelete();
            else page.show(std::string(style.style) + " button pressed.");
        }));
    }

    void addStyles() {
        auto& card = section("Button styles");
        size_ = &item(card.header.emplace<SegmentedControl>(
            std::vector<std::string>{"Regular", "Compact"}), "SegmentedControl", "size");
        size_->accessibleName = "Button size";
        size_->flexShrink = 0;
        auto& row = card.body.emplace<FlexBox>(Direction::Row, 6.f);
        row.align = Align::Center;
        row.preferred.height = 68;
        row.flexShrink = 0;
        for (const auto& style : styles) addStyle(row, style);
    }

    void addTool(FlexBox& row, std::string id, std::string label, std::string_view svg, bool caption = false) {
        auto& tool = item(row.emplace<ToolButton>("", label), "ToolButton", std::move(id));
        tool.buttonSize = ButtonSize::Compact;
        tool.showTextBesideIcon = caption;
        assignIcon(tool, svg);
        tool.keep(tool.clicked.connect(WeakRef<ButtonPage>(*this), [label](ButtonPage& page) {
            page.show("Toolbar command • " + label);
        }));
    }

    void addToolbar() {
        auto& row = section("Compact toolbar").body.emplace<FlexBox>(Direction::Row, 8.f);
        row.align = Align::Center;
        addTool(row, "open", "Open", icons::folder, true);
        addTool(row, "search", "Search", icons::search);
        addTool(row, "copy", "Copy", icons::copy);
        addTool(row, "refresh", "Refresh", icons::refresh);
        row.emplace<Divider>().preferred.height = 20;
        pin_ = &item(row.emplace<ToggleButton>("Pin", true, ButtonVariant::Ghost), "ToggleButton", "pin");
        pin_->buttonSize = ButtonSize::Compact;
        pin_->keep(pin_->toggled.connect(WeakRef<ButtonPage>(*this), [](ButtonPage& page, bool pinned) {
            page.show(pinned ? "Toolbar pinned." : "Toolbar unpinned.");
        }));
        row.emplace<Widget>().flexGrow = 1;
        auto& menu = item(row.emplace<MenuButton>("View", [](PopupMenu& popup) {
            popup.addItem("list", "List view");
            popup.addItem("grid", "Grid view");
        }), "MenuButton", "view");
        menu.buttonSize = ButtonSize::Compact;
        menu.keep(menu.triggered.connect(WeakRef<ButtonPage>(*this), [](ButtonPage& page, std::string key) {
            page.show(key == "list" ? "List view selected." : "Grid view selected.");
        }));
        auto& split = item(row.emplace<SplitButton>("Export", exportOptions, ButtonVariant::Primary),
                           "SplitButton", "export");
        split.buttonSize = ButtonSize::Compact;
        split.keep(split.primary.clicked.connect(WeakRef<ButtonPage>(*this), [](ButtonPage& page) {
            page.show("Default export selected.");
        }));
        split.keep(split.menu.triggered.connect(WeakRef<ButtonPage>(*this), [](ButtonPage& page, std::string key) {
            page.show(key == "png" ? "PNG export selected." : "PDF export selected.");
        }));
    }

    ToggleSwitch& stateRow(Widget& body, std::string name, bool checked, std::string id, std::string caption) {
        auto& row = body.emplace<FlexBox>(Direction::Row, 12.f);
        row.align = Align::Center;
        auto& toggle = item(row.emplace<ToggleSwitch>(name, checked), "ToggleSwitch", id);
        row.emplace<Widget>().flexGrow = 1;
        auto& button = item(row.emplace<Button>(caption), "Button", id + "/preview");
        button.preferred.width = 120;
        button.keep(button.clicked.connect(WeakRef<ButtonPage>(*this), [caption](ButtonPage& page) {
            page.show(caption + " pressed.");
        }));
        if (id == "loading") {
            button.setLoading(checked);
            button.keep(toggle.toggled.connect(WeakRef<Button>(button), &Button::setLoading));
        } else {
            button.states.enabled = checked;
            button.keep(toggle.toggled.connect(WeakRef<Button>(button),
                                                [](Button& b, bool enabled) { b.states.enabled = enabled; }));
        }
        return toggle;
    }

    void addStates() {
        auto& body = section("Button states").body;
        body.gap = 10;
        loading_ = &stateRow(body, "Sync in progress", true, "loading", "Sync now");
        body.emplace<Divider>();
        enabled_ = &stateRow(body, "Allow sharing", false, "enabled", "Share");
    }
};
} // namespace

void addButtonPage(ui::Widget& pages, ui::PageHeader& header, core::JsonValue::Array& catalog) {
    auto* root = &pages;
    while (root->parent()) root = root->parent();
    auto* themes = root->find("theme");
    pages.emplace<ButtonPage>(header, catalog, themes ? *themes : header.actions);
}
} // namespace nuski::gallery
