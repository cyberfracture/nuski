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
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace nuski::ui {

enum class BevelStyle : std::uint8_t {
    Raised,
    Sunken,
    ThinRaised,
    ThinSunken,
    Etched,
    WindowFrame
};

void paintBevel(gfx::Painter& p, const UiContext& c, gfx::RectF box, BevelStyle style);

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
    friend class UndoStack;
    friend class PopupMenu;
    static void retireLater(UiContext& c, std::unique_ptr<Widget> w) {
        c.retireLater(std::move(w));
    }
    struct ConnectionPair {
        ScopedConnection connection;
        bool bound{true};
        void disconnect() noexcept {
            bound = false;
            connection.disconnect();
        }
        bool active() const noexcept { return bound; }
    };
    struct ButtonBinding {
        NodeId id{};
        std::string actionId;
        WeakRef<Button> target;
        std::shared_ptr<ConnectionPair> connections;
    };
    struct MenuBinding {
        NodeId id{};
        WeakRef<PopupMenu> target;
        std::shared_ptr<ConnectionPair> connections;
    };
    struct UndoOwner {
        std::string actionId;
        std::uint64_t token{};
    };
    struct ActionNotify {
        std::string id;
        std::uint64_t undoToken{0};
    };
    static std::shared_ptr<ConnectionPair> claimTargetBinding(
        bool menuSlot, Widget& target, ScopedConnection connection = {});
    static PopupMenu::ManagedEntryState managedEntryState(const Action* action);
    void installActionQuiet(Action action);
    bool setEnabledQuiet(std::string_view id, bool enabled);
    void syncBoundTargets(const std::string& id, std::vector<WeakRef<Widget>>& dirty);
    void notifyActionsChanged(std::span<const ActionNotify> items);
    void notifyActionChanged(const std::string& id);
    std::vector<std::string> resolveMenuIds(const std::vector<std::string>& ids) const;
    bool syncMenuAction(PopupMenu& menu, std::string_view id) const;
    void syncManagedMenuItems(PopupMenu& menu, const std::vector<std::string>& resolved) const;
    void buildManagedMenuItems(PopupMenu& menu, const std::vector<std::string>& resolved) const;
    std::uint64_t claimUndoAction(std::string_view id);
    bool ownsUndoAction(std::string_view id, std::uint64_t token) const noexcept;
    std::vector<Action> actions_;
    std::vector<ButtonBinding> buttonBindings_;
    std::vector<MenuBinding> menuBindings_;
    std::uint64_t nextUndoToken_{0};
    std::vector<UndoOwner> undoOwners_;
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
    struct Binding {
        WeakRef<ActionRegistry> registry;
        std::string undoId, redoId;
        std::uint64_t undoToken{}, redoToken{};
        ScopedConnection connection;
    };
    static void installAction(ActionRegistry& registry, WeakRef<UndoStack> self,
                              WeakRef<ActionRegistry> regRef, const std::string& id,
                              std::uint64_t token, const char* label, bool undoing, bool enabled);
    static bool syncQuietAction(ActionRegistry& registry, const std::string& id,
                                std::uint64_t token, bool enabled,
                                std::vector<ActionRegistry::ActionNotify>& changed);
    static bool syncPair(WeakRef<UndoStack> self, WeakRef<ActionRegistry> regRef,
                         const std::string& undoId, std::uint64_t undoToken,
                         const std::string& redoId, std::uint64_t redoToken);
    static void syncAndPrune(WeakRef<UndoStack> self, WeakRef<ActionRegistry> regRef,
                             const std::string& undoId, std::uint64_t undoToken,
                             const std::string& redoId, std::uint64_t redoToken);
    static bool ownsAction(WeakRef<ActionRegistry> regRef, std::string_view id,
                           std::uint64_t token) noexcept;
    static bool bindingActive(const Binding& binding) noexcept;
    void pruneBindings();
    void execute(const std::function<void()>& fn);
    std::size_t limit_, cursor_{};
    std::uint64_t epoch_{0};
    bool executing_{};
    std::vector<Entry> entries_;
    std::vector<Binding> bindings_;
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
    void setSegmentWell(std::string_view key, bool sunken);
    bool removeSegment(std::string_view key);
    std::string_view segmentText(std::string_view key) const noexcept;

    SizeF measure(float availW, float availH) override;
    void paint(Painter& p, UiContext& c) override;

private:
    struct Segment {
        std::string key;
        bool trailing{false};
        bool sunken{false};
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
