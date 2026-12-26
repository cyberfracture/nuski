// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/ui/controls.h>
#include <nuski/ui/icons.h>
#include <nuski/ui/overlays.h>
#include <nuski/ui/text_controls.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace nuski::ui {

struct Action {
    std::string id;
    std::string label;
    std::string shortcutHint;
    std::string iconSvg;
    Key key{Key::Unknown};
    std::uint8_t mods{window::ModNone};
    bool enabled{true};
    bool checkable{false};
    bool checked{false};
    std::function<void()> trigger;
};

class ActionRegistry : public WeakAnchor {
public:
    void registerAction(Action action);
    Action* find(std::string_view id) noexcept;
    const Action* find(std::string_view id) const noexcept;
    bool trigger(std::string_view id);
    bool setEnabled(std::string_view id, bool enabled);
    bool setChecked(std::string_view id, bool checked);
    void bindShortcuts(UiContext& context);
    void bindShortcuts(UiContext& context, Widget& scope);
    std::string shortcutConflict(std::string_view id, Key key, std::uint8_t mods) const;
    bool setShortcut(std::string_view id, Key key, std::uint8_t mods, std::string hint = {});
    void bind(Button& button, std::string id);
    void populate(PopupMenu& menu, const std::vector<std::string>& ids);
    const std::vector<Action>& all() const noexcept { return actions_; }

    Signal<std::string> actionChanged;

private:
    std::vector<Action> actions_;
};

class UndoStack : public WeakAnchor {
public:
    explicit UndoStack(std::size_t limit = 100) : limit_(limit) {}
    bool push(std::function<void()> apply, std::function<void()> revert);
    bool canUndo() const noexcept { return cursor_ != 0; }
    bool canRedo() const noexcept { return cursor_ < entries_.size(); }
    bool undo();
    bool redo();
    void clear();
    void bind(ActionRegistry& registry, std::string undoId = "edit.undo", std::string redoId = "edit.redo");
    Signal<> changed;

private:
    struct Entry { std::function<void()> apply, revert; };
    void execute(const std::function<void()>& fn);
    std::size_t limit_, cursor_{};
    bool executing_{};
    std::vector<Entry> entries_;
    std::vector<ScopedConnection> bindings_;
};

class MenuBar : public FlexBox {
public:
    explicit MenuBar(ActionRegistry* registry = nullptr);

    void setRegistry(ActionRegistry* registry);
    Button& addMenu(std::string key, std::string title, std::vector<std::string> actionIds);
    bool openMenu(std::string_view key, UiContext& context);
    bool onMove(const PointerMoveEvent&, UiContext&) override;
    bool onPointer(const PointerButtonEvent&, UiContext&) override;

    void paint(Painter& p, UiContext& c) override;

private:
    struct MenuGroup {
        std::string key;
        WeakRef<Button> button;
        std::vector<std::string> actionIds;
    };

    const MenuGroup* findGroup(std::string_view key) const noexcept;
    const MenuGroup* groupAt(float x, float y) const;
    void switchMenu(std::string_view key, int direction, UiContext&);
    bool showMenu(const MenuGroup&, UiContext&, bool keyboard);
    void connectMenu(PopupMenu&, const MenuGroup&);

    WeakRef<ActionRegistry> registry_;
    std::vector<MenuGroup> groups_;
    WeakRef<PopupMenu> activeMenu_;
};

class ToolBar : public FlexBox {
public:
    explicit ToolBar(ActionRegistry* registry = nullptr);

    void setRegistry(ActionRegistry* registry);
    ToolButton& addAction(std::string actionId);
    void addSeparator();
    void syncFromRegistry();

    void paint(Painter& p, UiContext& c) override;

private:
    struct Item {
        std::string actionId;
        WeakRef<ToolButton> button;
        std::string lastIconSvg;
    };

    void connectRegistry();
    void syncItem(Item& item);

    WeakRef<ActionRegistry> registry_;
    ScopedConnection registryConn_;
    std::vector<Item> items_;
};

class StatusBar : public FlexBox {
public:
    StatusBar();

    void setSegment(std::string key, std::string text, bool trailing = false);
    bool removeSegment(std::string_view key);
    std::string_view segmentText(std::string_view key) const noexcept;

    SizeF measure(float availW, float availH) override;
    void paint(Painter& p, UiContext& c) override;

private:
    struct Segment {
        std::string key;
        bool trailing{false};
        WeakRef<Label> label;
    };

    Segment* findSegment(std::string_view key) noexcept;
    const Segment* findSegment(std::string_view key) const noexcept;

    WeakRef<FlexBox> leading_;
    WeakRef<FlexBox> trailing_;
    std::vector<Segment> segments_;
};

std::optional<int> fuzzyScore(std::string_view query, std::string_view candidate);

class CommandPalette : public FlexBox {
public:
    explicit CommandPalette(ActionRegistry& registry);

    static CommandPalette& open(ActionRegistry& registry, OverlayStack& overlays, UiContext& context);
    static CommandPalette& open(std::unique_ptr<CommandPalette> palette, OverlayStack& overlays,
                                UiContext& context);
    void dismiss(UiContext& context);

    LineEdit* filterPtr() const noexcept;
    LineEdit& filter() const;
    std::size_t matchCount() const noexcept { return matches_.size(); }
    std::size_t selectedIndex() const noexcept { return selected_; }
    std::string_view selectedActionId() const noexcept;
    void setQuery(std::string query);

    Signal<std::string> executed;
    Signal<> dismissed;

    void paint(Painter& p, UiContext& c) override;
    bool onKey(const KeyEvent& e, UiContext& c) override;
    void onDismiss(UiContext& c) override;

private:
    struct Match {
        std::string id;
        std::string label;
        std::string shortcutHint;
        int score{0};
    };

    class ResultList;

    void rebuildMatches();
    void syncSelectionValue();
    void selectIndex(std::size_t index);
    void moveSelection(int delta);
    void executeIndex(std::size_t index, UiContext& c);
    void executeSelected(UiContext& c);

    WeakRef<ActionRegistry> registry_;
    WeakRef<LineEdit> filter_;
    WeakRef<ResultList> results_;
    std::vector<Match> matches_;
    std::size_t selected_{0};
    bool dismissedFlag_{false};
};

} // namespace nuski::ui
