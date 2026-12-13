#pragma once

#include <nuski/core/signal.h>
#include <nuski/core/theme.h>
#include <nuski/gfx/painter.h>
#include <nuski/window/input.h>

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
    NavItem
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
    void keep(ScopedConnection connection) { connections_.push_back(std::move(connection)); }

    // Supply a stable domain path independent of child order or translated text.
    std::string semanticId, accessibleName, value, tooltip;
    SemanticRole role;
    SemanticStates states;
    bool visible{true}, hovered{}, allowElide{}, textTruncated{};
    float flexGrow{}, flexShrink{1};
    SizeF preferred{};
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
    virtual bool onKey(const KeyEvent&, UiContext&) { return false; }
    virtual bool onText(const window::TextInputEvent&, UiContext&) { return false; }
    virtual bool onPreedit(const window::ImePreeditEvent&, UiContext&) { return false; }
    virtual void onCancel() { states.pressed = false; }
    virtual void onFocus(bool) {}
    virtual void onDismiss(UiContext&) {}
    virtual Widget* focusScope() { return this; }

protected:
    WeakRef<UiContext> context() const { return context_; }
    void setBounds(RectF box);
    SizeF sized(SizeF natural) const;
    float textWidth(std::string_view text, float size = 14) const;
    virtual void paintChildren(Painter&, UiContext&);
    virtual void paintForeground(Painter&, UiContext&) {}
    virtual Color focusRingColor(const UiContext&) const;

private:
    friend class UiContext;
    void bind(WeakRef<UiContext> context);
    WeakRef<UiContext> context_;
    Widget* parent_{};
    std::vector<std::unique_ptr<Widget>> children_;
    std::vector<ScopedConnection> connections_;
    std::uint64_t measureEpoch_{};
    float measureW_{-1}, measureH_{-1};
    SizeF measureResult_{};
};
} // namespace nuski::ui
