// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include <nuski/ui/button_style.h>
#include <nuski/ui/layout.h>

#include <optional>

namespace nuski::ui {
class Label : public Widget {
public:
    explicit Label(std::string text = {}, float size = 14, bool secondary = false);
    float fontSize;
    bool secondary;
    bool wordWrap{false};
    SizeF measure(float, float) override;
    void paint(Painter&, UiContext&) override;
};

class Button : public Widget {
public:
    explicit Button(std::string caption = {}, ButtonVariant variant = ButtonVariant::Tonal);
    ButtonVariant variant;
    ButtonSize buttonSize{ButtonSize::Regular};
    std::optional<ButtonStylePreset> buttonStyleOverride;
    bool isDefault{false};
    bool centered{true};
    float iconSize{14.f};
    Signal<> clicked;
    void setMask(std::string key, gfx::MaskImage image);
    void setMaskProvider(std::string baseKey, std::function<gfx::MaskImage(unsigned)> provider);
    bool hasMask() const noexcept { return iconMask_ && *iconMask_; }
    // Retain focus, the accessible name and the measured size while a command runs.
    void setLoading(bool);
    bool loading() const noexcept { return loading_; }
    std::string semanticDescription() const override;
    std::uint32_t semanticActions() const override;
    window::CursorShape cursorShape() const override;
    SizeF measure(float, float) override;
    void paint(Painter&, UiContext&) override;
    bool onPointer(const PointerButtonEvent&, UiContext&) override;
    bool onMove(const PointerMoveEvent&, UiContext&) override;
    bool onKey(const KeyEvent&, UiContext&) override;
    virtual void activate(UiContext&);

protected:
    SizeF buttonSizeHint() const noexcept;
    float buttonExtent() const noexcept;
    bool paintLoading(Painter&, UiContext&);
    bool paintLoading(Painter&, UiContext&, Color);
    ButtonAppearance paintBackground(Painter&, UiContext&) const;
    void paintBackground(Painter&, UiContext&, float radius) const;
    Color focusRingColor(const UiContext&) const override;
    Color background(UiContext&) const;
    Color foreground(UiContext&) const;
    IconMask* mask() noexcept { return iconMask_.get(); }
    const IconMask* mask() const noexcept { return iconMask_.get(); }
    IconMask& mutableMask();

private:
    friend class Widget;
    // Only a background painted during this paintTree call can shape the focus ring.
    mutable std::optional<float> paintedRadius_;
    std::unique_ptr<IconMask> iconMask_;
    bool loading_{};
    bool loadingTickPending_{};
    void requestLoadingTick(UiContext&);
};

class ToolButton : public Button {
public:
    ToolButton(std::string glyph, std::string tooltip);
    bool showTextBesideIcon{false};
    void setMask(std::string key, gfx::MaskImage image);
    void setMaskProvider(std::string baseKey, std::function<gfx::MaskImage(unsigned)> provider);
    SizeF measure(float, float) override;
    void paint(Painter&, UiContext&) override;

private:
    friend class ToolBar;
    std::string glyph_;
};

// A latching command with button chrome and a persistent checked state.
class ToggleButton : public Button {
public:
    explicit ToggleButton(std::string caption = {}, bool checked = false,
                          ButtonVariant variant = ButtonVariant::Tonal);
    Signal<bool> toggled;
    void setChecked(bool);
    void activate(UiContext&) override;
};

class PopupMenu;

// Rebuild the command list at each opening. Requires an OverlayStack ancestor.
class MenuButton : public Button {
public:
    MenuButton(std::string caption, std::function<void(PopupMenu&)> populate,
               ButtonVariant variant = ButtonVariant::Tonal);
    bool showLabel{true};
    bool showChevron{true};
    Signal<std::string> triggered;
    bool open(UiContext&);
    SizeF measure(float, float) override;
    void paint(Painter&, UiContext&) override;
    bool onPointer(const PointerButtonEvent&, UiContext&) override;
    bool onKey(const KeyEvent&, UiContext&) override;
    void activate(UiContext&) override;

private:
    std::function<void(PopupMenu&)> populate_;
    WeakRef<PopupMenu> popup_;
    void bindPopup(PopupMenu&);
    bool showPopup(UiContext&, bool keyboard);
};

// Two independent focus targets. Use primary.clicked and menu.triggered for commands.
class SplitButton : public Widget {
public:
    SplitButton(std::string caption, std::function<void(PopupMenu&)> populate,
                ButtonVariant variant = ButtonVariant::Tonal);
    Button& primary;
    MenuButton& menu;
    ButtonVariant variant;
    ButtonSize buttonSize{ButtonSize::Regular};
    std::optional<ButtonStylePreset> buttonStyleOverride;
    void setLoading(bool);
    bool loading() const noexcept { return primary.loading(); }
    SizeF measure(float, float) override;
    void arrange(RectF) override;
    bool onKey(const KeyEvent&, UiContext&) override;

protected:
    void paintForeground(Painter&, UiContext&) override;

private:
    void syncParts();
};

class ToggleSwitch : public Button {
public:
    explicit ToggleSwitch(std::string caption = {}, bool checked = false);
    bool showLabel{true};
    Signal<bool> toggled;
    void setChecked(bool);
    SizeF measure(float, float) override;
    void paint(Painter&, UiContext&) override;
    void activate(UiContext&) override;
};

class CheckBox : public ToggleSwitch {
public:
    explicit CheckBox(std::string caption = {}, bool checked = false);
};

class RadioButton : public ToggleSwitch {
public:
    explicit RadioButton(std::string caption, std::string group = {}, bool checked = false);
    std::string group;
    void activate(UiContext&) override;
};

class SegmentedControl : public Widget {
public:
    explicit SegmentedControl(std::vector<std::string> options, size_t selected = 0);
    size_t currentIndex() const { return current_; }
    void select(size_t);
    Signal<size_t> changed;
    window::CursorShape cursorShape() const override;
    SizeF measure(float, float) override;
    void paint(Painter&, UiContext&) override;
    bool onPointer(const PointerButtonEvent&, UiContext&) override;
    bool onMove(const PointerMoveEvent&, UiContext&) override;
    void onCancel() override;
    bool onKey(const KeyEvent&, UiContext&) override;

protected:
    float optionWidth() const;
    std::vector<std::string> options_;

private:
    size_t current_{};
    size_t hoveredSegment_{std::string::npos}, pressedSegment_{std::string::npos};
    size_t segmentAt(float x, float y) const;
};

class ComboBox : public SegmentedControl {
public:
    explicit ComboBox(std::vector<std::string> options, size_t selected = 0);
    SizeF measure(float, float) override;
    void paint(Painter&, UiContext&) override;
    bool open(UiContext&);
    void activate(UiContext&);
    bool onPointer(const PointerButtonEvent&, UiContext&) override;
    bool onKey(const KeyEvent&, UiContext&) override;

private:
    bool showPopup(UiContext&, bool keyboard);
};

class Divider : public Widget {
public:
    Divider() {
        preferred = {1, 1};
        flexShrink = 0;
    }
    void paint(Painter&, UiContext&) override;
};

class StatusPill : public Label {
public:
    enum class Tone { Info, Success, Warning, Danger, Neutral };
    explicit StatusPill(std::string title, Tone tone = Tone::Info);
    Tone tone;
    SizeF measure(float, float) override;
    void paint(Painter&, UiContext&) override;
};
} // namespace nuski::ui
