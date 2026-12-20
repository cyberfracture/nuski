// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include <nuski/ui/controls.h>

namespace nuski::ui {
class SectionCard : public FlexBox {
public:
    SectionCard(std::string title, std::string subtitle = {}, std::unique_ptr<Widget> action = {});
    FlexBox& header;
    FlexBox& body;
    Widget& addRow(std::unique_ptr<Widget> row, bool divider = true);
    void paint(Painter&, UiContext&) override;
};

class SettingRow : public FlexBox {
public:
    SettingRow(std::string title, std::string description, std::unique_ptr<Widget> trailing);
    Widget& trailing;

private:
    Widget& addControl(std::string, std::string, std::unique_ptr<Widget>);
};

class PageHeader : public FlexBox {
public:
    explicit PageHeader(std::string title, std::string subtitle = {}, bool showBack = true);
    ToolButton& back;
    FlexBox& actions;
    Signal<> backRequested;

private:
    FlexBox& addActions(std::string, std::string);
};

class NavRail : public FlexBox {
public:
    explicit NavRail(bool compact = false);
    Button& addItem(std::string key, std::string title, std::string icon, std::string badge = {},
                    std::string caption = {});
    void setItemMask(std::string_view key, std::string baseKey, IconMask::Provider provider);
    void setDirty(std::string_view key, bool dirty);
    void setCompact(bool compact);
    bool compact() const { return compact_; }
    void setBadge(std::string_view key, std::string badge);
    void select(std::string key);
    Signal<std::string> selected;
    void paint(Painter&, UiContext&) override;

private:
    bool compact_;
};

class SaveBar : public FlexBox {
private:
    Label* message_{};

public:
    explicit SaveBar(std::string message = "Unsaved changes");
    bool alwaysVisible{};
    FlexBox& actions;
    Button& discardButton();
    Button& saveButton();
    void setMessage(std::string message);
    void setDirty(bool dirty);
    Signal<> discardRequested, saveRequested;
    void paint(Painter&, UiContext&) override;

private:
    Button* discard_{};
    Button* save_{};
};

class ResponsiveController {
public:
    enum class Mode { Compact, Standard, Wide };
    explicit ResponsiveController(float standard = 720, float wide = 1120);
    Mode update(float width);
    Mode mode() const { return mode_; }
    Signal<Mode> changed;

private:
    float standard_, wide_;
    Mode mode_{Mode::Standard};
    bool initialized_{};
};
} // namespace nuski::ui
