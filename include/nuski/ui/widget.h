// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/core/signal.h>
#include <nuski/core/theme.h>
#include <nuski/gfx/painter.h>
#include <nuski/window/input.h>
#include <limits>
#include <optional>

namespace nuski { class TaskScope; }
namespace nuski::ui {
using gfx::Painter;
using gfx::RectF;
using gfx::SizeF;
using window::Key;
using window::KeyEvent;
using window::MouseButton;
using window::PointerButtonEvent;
using window::PointerMoveEvent;
using window::ScrollEvent;
class UiContext;
using NodeId = std::uint64_t;
struct A11yRangeValue;
struct A11yTextInfo;
enum class LayoutDirection : std::uint8_t { Inherit, Ltr, Rtl };

enum class FocusPolicy : std::uint8_t { None, KeyboardOnly, PointerAndKeyboard };
enum class FocusVisual : std::uint8_t { Auto, Always, Never, Custom };

enum class SemanticRole {
    Window,
    Panel,
    Label,
    Button,
    Toggle,
    CheckBox,
    Radio,
    Segmented,
    ComboBox,
    TextInput,
    TextArea,
    List,
    ListItem,
    ScrollArea,
    Menu,
    MenuItem,
    Dialog,
    NavItem,
    Slider,
    ProgressBar,
    TabList,
    Tab,
    Splitter,
    Image,
    Alert,
    Table,
    TableRow,
    TableCell,
    Tree,
    TreeItem,
    MenuBar,
    ToolBar,
    StatusBar,
    SpinBox,
    Breadcrumb,
    RichText
};

struct SemanticStates {
    bool enabled{true}, focusable{}, focused{}, checked{}, selected{}, expanded{}, pressed{};
};

bool contains(RectF box, float x, float y);
RectF inset(RectF box, float horizontal, float vertical);
std::uint32_t semanticHash(std::string_view id);

// Tree mutation and dispatch belong to the UI thread. Use destroyLater in handlers.
// Bounds, input positions and font sizes are logical pixels throughout the tree.
class Widget : public WeakAnchor {
public:
    explicit Widget(SemanticRole role = SemanticRole::Panel, std::string name = {});
    virtual ~Widget();
    TaskScope& tasks();
    void requestFrame() const;
    NodeId nodeId() const noexcept { return nodeId_; }
    std::uint32_t virtualOwnerSlot() const;
    LayoutDirection resolvedDirection() const noexcept;
    virtual std::string semanticDescription() const { return tooltip; }
    virtual std::uint32_t semanticActions() const;
    virtual std::optional<A11yRangeValue> semanticRange() const;
    virtual std::optional<A11yTextInfo> semanticTextInfo() const;
    virtual bool isPasswordProtected() const;
    Widget* parent() const { return parent_; }
    const auto& children() const { return children_; }
    Widget& add(std::unique_ptr<Widget> child);
    template <class T, class... Args> T& emplace(Args&&... args) {
        return static_cast<T&>(add(std::make_unique<T>(std::forward<Args>(args)...)));
    }
    std::unique_ptr<Widget> take(Widget& child);
    Widget* find(std::string_view id);
    bool within(const Widget& ancestor) const;
    bool interactive() const;
    bool compactMetrics() const noexcept;
    bool focusable() const noexcept { return states.focusable && focusPolicy != FocusPolicy::None; }
    void keep(ScopedConnection connection) { connections_.push_back(std::move(connection)); }

    // Legacy draw-list readers call semanticHash(widget.semanticId). Keep the
    // binding on the widget so even identical paths can resolve distinct tags.
    // Copies are just paths and never retain a reference to the source widget.
    class SemanticId final : public std::string {
    public:
        using std::string::operator=;
        SemanticId(const SemanticId& path) : std::string(path) {}
        SemanticId& operator=(const SemanticId& path) {
            std::string::operator=(path);
            return *this;
        }
        friend std::uint32_t semanticHash(const SemanticId& id) { return id.drawTag(); }

    private:
        friend class Widget;
        explicit SemanticId(const Widget& owner) : owner_(&owner) {}
        std::uint32_t drawTag() const;
        const Widget* owner_{};
    };

    // Supply a stable domain path independent of child order or translated text.
    SemanticId semanticId{*this};
    std::string accessibleName, value, tooltip;
    SemanticRole role;
    SemanticStates states;
    FocusPolicy focusPolicy{FocusPolicy::PointerAndKeyboard};
    FocusVisual focusVisual{FocusVisual::Auto};
    std::uint8_t focusCornerRadius{6};
    bool isDevToolsOverlay{false};
    bool sensitiveData{false};
    LayoutDirection layoutDirection{LayoutDirection::Inherit};
    bool visible{true}, hovered{}, allowElide{}, textTruncated{};
    float flexGrow{}, flexShrink{1};
    SizeF preferred{};
    SizeF minSize{};
    SizeF maxSize{std::numeric_limits<float>::infinity(), std::numeric_limits<float>::infinity()};
    RectF bounds{}, clippedBounds{};

    virtual SizeF measure(float availW, float availH);
    SizeF measureCached(float availW, float availH);
    virtual void arrange(RectF box);
    virtual Widget* hitTest(float x, float y);
    virtual window::CursorShape cursorShape() const { return window::CursorShape::Default; }
    virtual void paint(Painter&, UiContext&) {}
    void paintTree(Painter&, UiContext&);
    virtual bool onPointer(const PointerButtonEvent&, UiContext&) { return false; }
    virtual bool onMove(const PointerMoveEvent&, UiContext&) { return false; }
    virtual bool onScroll(const ScrollEvent&, UiContext&) { return false; }
    virtual bool canConsumeScroll(float dx, float dy) const {
        (void)dx;
        (void)dy;
        return false;
    }
    virtual bool onKey(const KeyEvent&, UiContext&) { return false; }
    virtual bool onText(const window::TextInputEvent&, UiContext&) { return false; }
    virtual bool onPreedit(const window::ImePreeditEvent&, UiContext&) { return false; }
    virtual bool onFileDrop(const window::FileDropEvent&, UiContext&) { return false; }
    virtual window::DragAction onDragEnter(const window::DragEnterEvent&, UiContext&) {
        return window::DragAction::None;
    }
    virtual window::DragAction onDragMove(const window::DragMoveEvent&, UiContext&) {
        return window::DragAction::None;
    }
    virtual window::DragAction onDragLeave(UiContext&) { return window::DragAction::None; }
    virtual window::DragAction onDragDrop(const window::DragDropEvent&, UiContext&) {
        return window::DragAction::None;
    }
    virtual void onCancel() { states.pressed = false; }
    virtual void onFocus(bool) {}
    virtual void onDismiss(UiContext&) {}
    virtual Widget* focusScope() { return this; }

protected:
    // Route legacy row painting through the current frame's ID table.
    std::uint32_t semanticHash(std::string_view id) const;
    WeakRef<UiContext> context() const;
    UiContext* contextPtr() const noexcept { return contextCell_ ? *contextCell_ : nullptr; }
    std::uint64_t structureVersion() const noexcept { return structureVersion_; }
    void setBounds(RectF box);
    SizeF sized(SizeF natural) const;
    bool compactDesktop() const noexcept;
    float textWidth(std::string_view text, float size = 14) const;
    virtual void paintChildren(Painter&, UiContext&);
    virtual void paintForeground(Painter&, UiContext&) {}
    virtual Color focusRingColor(const UiContext&) const;
    virtual bool showFocusRing(const UiContext&) const;

private:
    friend class UiContext;
    void paintContents(Painter&, UiContext&);
    bool shouldPaintFocusRing(const UiContext&) const;
    void bind(std::shared_ptr<UiContext*> contextCell);
    std::shared_ptr<UiContext*> contextCell_;
    const NodeId nodeId_;
    mutable std::uint32_t ownerSlot_{};
    Widget* parent_{};
    std::vector<std::unique_ptr<Widget>> children_;
    std::vector<ScopedConnection> connections_;
    std::unique_ptr<TaskScope> tasks_;
    std::uint64_t structureVersion_{};
    std::uint64_t measureEpoch_{};
    float measureW_{-1}, measureH_{-1};
    SizeF measureResult_{};
};
} // namespace nuski::ui
