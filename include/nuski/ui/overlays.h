// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include <nuski/ui/controls.h>

#include <functional>

namespace nuski::ui {
class PopupMenu : public Widget {
public:
    PopupMenu();
    Button& addItem(std::string key, std::string title, bool checkable = false, bool checked = false,
                    std::string shortcutHint = {});
    Button& addSubmenu(std::string key, std::string title, std::function<void(PopupMenu&)> populate);
    void addSeparator();
    static constexpr size_t kNoHighlight = std::string::npos;
    void highlight(size_t index);
    void highlightFirst();
    Signal<int> crossed;
    Signal<std::string> triggered;
    Signal<> dismissed;
    float minimumWidth{140};
    SizeF measure(float, float) override;
    void arrange(RectF) override;
    void paint(Painter&, UiContext&) override;
    bool onMove(const PointerMoveEvent&, UiContext&) override;
    bool onPointer(const PointerButtonEvent&, UiContext&) override;
    bool onScroll(const ScrollEvent&, UiContext&) override;
    bool onKey(const KeyEvent&, UiContext&) override;
    void onCancel() override;
    void onDismiss(UiContext&) override;

private:
    friend class MenuBar;
    friend class ActionRegistry;
    struct ManagedEntryState {
        bool enabled{};
        std::string label;
        bool checkable{};
        bool checked{};
        std::string shortcut;
    };
    struct RowMeta {
        NodeId id{};
        std::string key;
        bool checkable{};
        bool managed{};
        std::function<void(PopupMenu&)> submenu;
    };
    struct RetireGuard;
    struct BucketScope;
    static void retireWidget(UiContext& c, std::unique_ptr<Widget> w);
    void deferRemoval(UiContext* c, std::unique_ptr<Widget> removed);
    size_t resolveSubmenuRow(NodeId rowId);
    OverlayStack* activeOverlayStack();
    std::function<void(std::string_view)> managedTrigger_;
    Button& addManagedItem(std::string key, std::string title, bool checkable, bool checked,
                           std::string shortcutHint);
    void addManagedSeparator();
    bool submenuStillMounted() const noexcept;
    void dismissOpenSubmenus();
    void syncRowsWithChildren();
    bool isCheckable(size_t index) const noexcept;
    bool isWidgetManaged(const Widget& w) const noexcept;
    void cancelManagedPresses();
    void setManagedTrigger(std::function<void(std::string_view)> trigger);
    bool matchesManagedLayout(const std::vector<std::string>& resolved);
    void clearManagedItems();
    bool syncManagedEntry(std::string_view key, const ManagedEntryState& state);
    void chooseEntry(const Widget& entry, UiContext& c);
    class MenuEntry;
    size_t itemAt(float x, float y) const;
    bool selectable(size_t index) const;
    bool hasSubmenu(size_t index) const;
    bool isLeafItem(size_t index) const;
    void setHighlight(size_t index);
    void step(int direction);
    bool navigate(Key key);
    void cross(int direction, UiContext&);
    void hoverItem(size_t index, UiContext&);
    void cancelHover(EventLoop*);
    void cancelAncestorHover(UiContext&);
    void deferHover(size_t index, UiContext&);
    void fireDeferredHover(std::uint64_t generation, WeakRef<UiContext> ctx);
    bool ownsSubmenu(const Widget* target) const;
    bool towardChild(const PointerMoveEvent&) const;
    std::vector<WeakRef<PopupMenu>> ancestorChain();
    void chooseLeaf(size_t index, UiContext& c);
    void reopenSubmenuRow(size_t index, UiContext& c);
    void choose(size_t index, UiContext&, bool keyboard = false);
    void layoutItems();
    std::unique_ptr<PopupMenu> makeSubmenu(size_t index, bool keyboard);
    void openSubmenu(size_t index, UiContext&, bool keyboard = false);
    void closeSubmenus(UiContext&);
    void closeMenuChain(UiContext&);
    std::vector<RowMeta> rows_;
    std::uint64_t syncedStructureVersion_{0};
    std::uint64_t managedEpoch_{0};
    std::vector<std::unique_ptr<Widget>>* retireBucket_{nullptr};
    WeakRef<PopupMenu> openSubmenu_;
    size_t openIndex_{kNoHighlight};
    WeakRef<PopupMenu> parentMenu_;
    size_t current_{kNoHighlight};
    bool keyboardCue_{};
    std::optional<PointerMoveEvent> lastMove_;
    EventLoop::TimerId hoverTimer_{};
    std::uint64_t hoverGeneration_{};
    size_t pendingIndex_{kNoHighlight};
    NodeId pendingRowId_{0};
    float offset_{}, contentHeight_{};
    float scrollGrab_{-1};
    bool handleScrollPointer(const PointerButtonEvent& e, UiContext& c);
    void scrollFromPointer(float y);
};

class ModalDialog : public FlexBox {
    FlexBox& header_;
    ToolButton* closeButton_{};
    Divider* headerDivider_{};
    Divider* footerDivider_{};
    FlexBox& addBody();
    FlexBox& addFooter();

public:
    explicit ModalDialog(std::string title);
    Label& heading;
    FlexBox& body;
    FlexBox& buttonBar;
    WeakRef<Widget> initialFocus;
    bool closable{true};
    Signal<bool> finished;
    void accept();
    void reject();
    SizeF measure(float, float) override;
    void arrange(RectF) override;
    void paint(Painter&, UiContext&) override;
    bool onKey(const KeyEvent&, UiContext&) override;
    void onDismiss(UiContext&) override;

protected:
    void paintChildren(Painter&, UiContext&) override;
    void paintForeground(Painter&, UiContext&) override;

private:
    std::optional<window::WindowDecorationMode> hostFrameMode() const;
    void syncChrome();
    void finish(bool result);
    bool accepted_{}, done_{};
};

enum class ConfirmationKind { Standard, Destructive };

class ConfirmDialog : public ModalDialog {
public:
    ConfirmDialog(std::string title, std::string message, std::string confirm = "Confirm");
    // Destructive confirmations focus Cancel and require explicit activation of the danger button.
    ConfirmDialog(std::string title, std::string message, std::string confirm, ConfirmationKind kind);
    bool onKey(const KeyEvent&, UiContext&) override;

private:
    ConfirmationKind kind_;
};
} // namespace nuski::ui
