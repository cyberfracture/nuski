// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include <nuski/ui/overlays.h>

#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace nuski::dialogs {
class PreferencesDialog;

// Choice values are zero-based integer indices. A monostate value denotes a
// standalone action. A monostate defaultValue omits the reset affordance.
using PreferenceValue = std::variant<std::monostate, bool, int, std::string>;

struct PreferenceAction {
    std::string id;
    std::string caption;
    std::string tooltip;
    // The widget is the associated editor, or the button for standalone actions.
    std::function<void(PreferencesDialog&, ui::Widget&, ui::UiContext&)> invoke;
};

struct PreferenceField {
    std::string key;
    std::string label;
    PreferenceValue value;
    PreferenceValue defaultValue;
    std::vector<std::string> choices;
    int minimum{std::numeric_limits<int>::lowest()};
    int maximum{std::numeric_limits<int>::max()};
    std::string unit;
    std::string hint;
    std::string keywords;
    std::string placeholder;
    bool enabled{true};
    bool sensitive{};
    bool secret{};
    bool multiline{};
    // Optional alternative notation for an integer, e.g. a time of day.
    std::function<std::string(int)> formatInteger;
    std::function<std::optional<int>(std::string_view)> parseInteger;
    std::string integerError;
    // Return an empty message on success.
    std::function<std::string(const PreferenceValue&)> validate;
    PreferenceAction action;
};

struct PreferenceGroup {
    std::string title;
    std::vector<PreferenceField> fields;
    std::string hint;
    bool tabular{};
    float labelFraction{0.45f};
};

struct PreferencePage {
    std::string title;
    std::vector<PreferenceGroup> groups;
    std::string iconSvg;
};

struct PreferenceChange {
    std::string key;
    PreferenceValue value;
    bool operator==(const PreferenceChange&) const = default;
};
using PreferenceChanges = std::vector<PreferenceChange>;

// Page titles and field keys must be unique. Search uses field metadata only.
// The host owns persistence, including any external draft discarded on finished(false).
class PreferencesDialog final : public ui::ModalDialog {
public:
    explicit PreferencesDialog(std::vector<PreferencePage> pages, std::string initialPage = {},
                               std::string title = "Preferences");
    ~PreferencesDialog() override;
    std::string currentPage() const;
    bool selectPage(std::string_view title);
    bool dirty() const;

    // Validate and stage only changed values, in display order. A custom action
    // can stage a subset by key prefix without committing those values.
    std::optional<PreferenceChanges> stageChanges(std::string_view keyPrefix = {});
    // Call after Apply succeeds. Edits made since submission stay in the editor.
    void acknowledge(const PreferenceChanges& saved);
    bool showError(std::string_view key, std::string message);

    // The boolean is true for OK, false for Apply. On successful OK call accept().
    // If persistence fails, call showError() and keep the dialog open.
    Signal<const PreferenceChanges&, bool> submitted;
    Signal<std::string> pageChanged;
    void arrange(gfx::RectF box) override;
    bool onKey(const ui::KeyEvent&, ui::UiContext&) override;

private:
    struct State;
    std::unique_ptr<State> state_;
};
} // namespace nuski::dialogs
