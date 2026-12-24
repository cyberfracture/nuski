// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/ui/overlays.h>
#include "chrome.h"

#include <algorithm>
#include <cmath>

namespace nuski::ui {
namespace {
bool canActivate(const Button& button) {
    return !button.loading() && button.interactive();
}

void paintWrappedLabel(Painter& p, UiContext& c, RectF bounds, std::string_view text,
                       float fontSize, Color color, bool& truncated) {
    auto b = c.physical(bounds);
    if (b.empty()) {
        truncated = !text.empty();
        return;
    }
    auto layout = c.wrapText(text, fontSize, bounds.width);
    truncated = layout.width > double(b.width) + 0.5 || layout.height > double(b.height) + 0.5;
    if (truncated) p.pushClip(b);
    double y = b.y;
    for (const auto& line : layout.lines) {
        if (y >= double(b.bottom())) break;
        c.glyphs.draw(p, line.run, b.x, float(y + line.ascent), fontSize * c.scale, color);
        y += line.ascent + line.descent + std::max(0.0, line.lineGap);
    }
    if (truncated) p.popClip();
}
float clampWidth(float value, float low, float high) {
    float lo = low > 0.f ? low : 0.f;
    float hi = high >= lo ? high : lo;
    return std::min(hi, std::max(lo, value));
}

float labelWrapWidth(float availW, float preferredW, float minW, float maxW) {
    float base = 0.f;
    if (availW > 0.f && std::isfinite(availW)) base = availW;
    if (preferredW > 0.f && std::isfinite(preferredW))
        base = base > 0.f ? std::min(preferredW, base) : preferredW;
    if (!(base > 0.f)) return 0.f;
    return clampWidth(base, minW, maxW);
}
} // namespace

Label::Label(std::string text, float size, bool secondary)
    : Widget(SemanticRole::Label, std::move(text)), fontSize(size), secondary(secondary) {
}

SizeF Label::measure(float availW, float) {
    float maxW = wordWrap ? labelWrapWidth(availW, preferred.width, minSize.width, maxSize.width) : 0.f;
    if (!(maxW > 0.f && std::isfinite(maxW)))
        return sized({textWidth(accessibleName, fontSize), fontSize + 8});
    if (auto* c = contextPtr()) {
        auto layout = c->wrapText(accessibleName, fontSize, maxW);
        float w = std::ceil(float(layout.width / c->scale));
        float h = std::max(fontSize + 8.f, std::ceil(float(layout.height / c->scale)));
        return sized({w, h});
    }
    float w = textWidth(accessibleName, fontSize);
    float lines = std::max(1.f, std::ceil(w / maxW));
    return sized({std::min(maxW, w), lines * (fontSize + 8.f)});
}
void Label::paint(Painter& p, UiContext& c) {
    Color color = secondary ? c.theme.textSecondary : c.theme.text;
    if (wordWrap) {
        paintWrappedLabel(p, c, bounds, accessibleName, fontSize, color, textTruncated);
        return;
    }
    textTruncated = c.text(p, bounds, accessibleName, color, fontSize);
}

Button::Button(std::string caption, ButtonVariant variant)
    : Widget(SemanticRole::Button, std::move(caption)), variant(variant) {
    states.focusable = true;
}

IconMask& Button::mutableMask() {
    if (!iconMask_) iconMask_ = std::make_unique<IconMask>();
    return *iconMask_;
}

void Button::setMask(std::string key, gfx::MaskImage image) {
    mutableMask().set(std::move(key), std::move(image));
    if (auto* c = contextPtr(); c && c->window) c->window->requestFrame();
}

void Button::setMaskProvider(std::string baseKey, std::function<gfx::MaskImage(unsigned)> provider) {
    mutableMask().setProvider(std::move(baseKey), std::move(provider));
    if (auto* c = contextPtr(); c && c->window) c->window->requestFrame();
}

SizeF Button::buttonSizeHint() const noexcept {
    if (compactMetrics()) return {18, 25};
    const auto* ctx = contextPtr();
    const auto style = chrome::buttonStyle(*this, ctx ? ctx->style : ThemeStyle{});
    const auto metrics = resolveButtonMetrics(style.buttonStyle, style);
    const bool compact = buttonSize == ButtonSize::Compact;
    float height = compact ? metrics.compactHeight : metrics.height;
    float width = 2 * (compact ? metrics.compactPadding : metrics.padding);
    if (ctx && style.buttonStyle == ButtonStylePreset::Classic) {
        const auto& font = ctx->font().metrics();
        const float fontH = font.units_per_em ? 14.f * (font.ascent - font.descent) / font.units_per_em : 14.f;
        height = std::max(height, std::ceil(fontH) + 10);
        width += std::clamp(fontH / 2, 12.f, 20.f) - 12;
    }
    return {width, height};
}

float Button::buttonExtent() const noexcept {
    return buttonSizeHint().height;
}

SizeF Button::measure(float, float) {
    const auto* ctx = contextPtr();
    const float fontSize = ctx ? ctx->uiFontSize() : 14.f;
    const float iconWidth = hasMask() ? iconSize + (accessibleName.empty() ? 0.f : 5.f) : 0.f;
    if (compactMetrics())
        return sized({std::ceil(textWidth(accessibleName, fontSize)) + 18 + iconWidth, 25});
    const auto hint = buttonSizeHint();
    return sized({textWidth(accessibleName, fontSize) + hint.width + iconWidth, hint.height});
}

window::CursorShape Button::cursorShape() const {
    return canActivate(*this) ? window::CursorShape::Pointer : window::CursorShape::Default;
}

std::uint32_t Button::semanticActions() const {
    auto actions = Widget::semanticActions();
    if (loading()) return actions;
    actions |= actionBit(SemanticAction::Click);
    if (dynamic_cast<const RadioButton*>(this)) actions |= actionBit(SemanticAction::Select);
    else if (dynamic_cast<const ToggleSwitch*>(this) || dynamic_cast<const ToggleButton*>(this))
        actions |= actionBit(SemanticAction::Toggle);
    return actions;
}

std::string Button::semanticDescription() const {
    return loading() ? "Loading" : Widget::semanticDescription();
}

void Button::setLoading(bool busy) {
    if (loading_ == busy) return;
    loading_ = busy;
    if (loading_) states.pressed = false;
    if (auto* c = contextPtr()) {
        if (c->captured() == this) c->cancelCapture();
        if (c->window) c->window->requestFrame();
    }
}

// Schedule only from paint. Hidden or detached buttons never run a repeating timer.
void Button::requestLoadingTick(UiContext& c) {
    if (loadingTickPending_ || !c.window) return;
    loadingTickPending_ = true;
    c.loop->addTimer(160, false, [self = WeakRef<Button>(*this)] {
        self.invoke([](Button& button) {
            button.loadingTickPending_ = false;
            auto* ctx = button.contextPtr();
            if (button.loading() && ctx && ctx->window) ctx->window->requestFrame();
        });
    });
}

bool Button::paintLoading(Painter& p, UiContext& c) {
    return loading() && paintLoading(p, c, foreground(c));
}

bool Button::paintLoading(Painter& p, UiContext& c, Color color) {
    if (!loading()) return false;
    int active = -1;
    if (c.loop && !c.reducedMotion) {
        active = int((c.loop->now().count() / 160) % 3);
        requestLoadingTick(c);
    }
    const float center = bounds.x + bounds.width * 0.5f;
    const float y = bounds.y + bounds.height * 0.5f;
    for (int i = 0; i < 3; ++i) {
        const float x = center + (i - 1) * 7.f;
        const float r = i == active ? 2.75f : 2.f;
        c.fill(p, {x - r, y - r, 2 * r, 2 * r}, color, c.pillRadius(2 * r));
    }
    return true;
}

Color Button::focusRingColor(const UiContext& c) const {
    if (!paintedRadius_ || !chrome::isPushButton(*this)) return Widget::focusRingColor(c);
    return chrome::button(*this, c).focusRing;
}

Color Button::background(UiContext& c) const {
    return chrome::button(*this, c).fill;
}

Color Button::foreground(UiContext& c) const {
    return chrome::button(*this, c).text;
}

ButtonAppearance Button::paintBackground(Painter& p, UiContext& c) const {
    const auto appearance = chrome::button(*this, c);
    paintedRadius_ = appearance.radius;
    chrome::paintButton(p, c, *this, appearance);
    return appearance;
}

void Button::paintBackground(Painter& p, UiContext& c, float radius) const {
    auto appearance = chrome::button(*this, c);
    // Existing push-button subclasses pass 6 for the default corner radius.
    if (radius != 6 || !chrome::isPushButton(*this)) appearance.radius = c.itemRadius(radius);
    paintedRadius_ = appearance.radius;
    chrome::paintButton(p, c, *this, appearance);
}

namespace {
struct IconTextLayout {
    RectF icon;
    RectF text;
};

IconTextLayout iconTextLayout(RectF bounds, float padding, float iconSize, float textWidth,
                              bool centered, bool rtl, bool hasText) {
    const auto content = inset(bounds, padding, 0);
    const float iconW = std::min(iconSize, content.width);
    const float gap = hasText ? 5.f : 0.f;
    const float textW = hasText ? std::min(textWidth, std::max(0.f, content.width - iconW - gap)) : 0.f;
    const float group = iconW + gap + textW;
    float start = centered ? content.x + (content.width - group) * 0.5f
                           : rtl ? content.right() - group : content.x;
    start = std::clamp(start, content.x, std::max(content.x, content.right() - group));
    const float iconX = rtl ? start + group - iconW : start;
    const float textX = rtl ? start : start + iconW + gap;
    const float side = std::min(iconSize, bounds.height);
    return {{iconX, bounds.y + (bounds.height - side) * 0.5f, iconW, side},
            {textX, bounds.y, textW, bounds.height}};
}
} // namespace

void Button::paint(Painter& p, UiContext& c) {
    const auto appearance = paintBackground(p, c);
    if (paintLoading(p, c, appearance.text)) return;
    const float padding = c.compactMetrics() ? 6.f : chrome::buttonPadding(*this, c.style);
    if (!hasMask()) {
        const auto text = inset(bounds, padding, 0);
        textTruncated = chrome::buttonText(p, c, text, accessibleName, appearance.text, centered);
        return;
    }
    const bool hasText = !accessibleName.empty();
    const auto layout = iconTextLayout(bounds, padding, iconSize, c.width(accessibleName, c.uiFontSize()),
                                       centered, resolvedDirection() == LayoutDirection::Rtl, hasText);
    if (auto* icon = mask()) icon->draw(p, c, layout.icon, appearance.text);
    textTruncated = hasText && chrome::buttonText(p, c, layout.text, accessibleName, appearance.text, false);
}

bool Button::onPointer(const PointerButtonEvent& e, UiContext& c) {
    if (e.button != MouseButton::Left) return false;
    if (loading()) return true;
    bool fire = states.pressed && !e.pressed && contains(clippedBounds, e.x, e.y);
    states.pressed = e.pressed;
    if (fire) activate(c);
    return true;
}

bool Button::onMove(const PointerMoveEvent& e, UiContext& c) {
    if (loading() || c.captured() != this) return false;
    states.pressed = contains(clippedBounds, e.x, e.y);
    return true;
}

bool Button::onKey(const KeyEvent& e, UiContext& c) {
    if (e.key != Key::Return && e.key != Key::Space) return false;
    if (!loading() && !e.repeat) activate(c);
    return true;
}
void Button::activate(UiContext&) {
    if (canActivate(*this)) clicked.emit();
}

namespace {
constexpr float toolPadding = 7.f;
} // namespace

ToolButton::ToolButton(std::string glyph, std::string tip)
    : Button(tip, ButtonVariant::Ghost), glyph_(std::move(glyph)) {
    tooltip = std::move(tip);
}
void ToolButton::setMask(std::string key, gfx::MaskImage image) {
    Button::setMask(std::move(key), std::move(image));
}
void ToolButton::setMaskProvider(std::string baseKey, std::function<gfx::MaskImage(unsigned)> provider) {
    Button::setMaskProvider(std::move(baseKey), std::move(provider));
}
SizeF ToolButton::measure(float, float) {
    const float extent = buttonExtent();
    auto size = sized({extent, extent});
    if (showTextBesideIcon && !accessibleName.empty()) {
        const float width = extent + std::ceil(textWidth(accessibleName)) + toolPadding;
        size.width = clampWidth(std::max(size.width, width), minSize.width, maxSize.width);
    }
    return size;
}
void ToolButton::paint(Painter& p, UiContext& c) {
    const auto color = paintBackground(p, c).text;
    if (paintLoading(p, c, color)) return;
    const bool caption = showTextBesideIcon && !accessibleName.empty();
    const bool rtl = resolvedDirection() == LayoutDirection::Rtl;
    auto icon = bounds;
    if (caption) {
        icon.width = std::min(bounds.width, buttonExtent());
        if (rtl) icon.x = bounds.right() - icon.width;
    }
    auto* iconMask = mask();
    if (!iconMask || !iconMask->draw(p, c, inset(icon, toolPadding, toolPadding), color))
        c.text(p, icon, glyph_, color, 17, true);
    const RectF label{rtl ? bounds.x + toolPadding : icon.right(), bounds.y,
                      std::max(0.f, bounds.width - icon.width - toolPadding), bounds.height};
    textTruncated = caption && chrome::buttonText(p, c, label, accessibleName, color);
}

ToggleButton::ToggleButton(std::string caption, bool checked, ButtonVariant variant)
    : Button(std::move(caption), variant) {
    role = SemanticRole::Toggle;
    states.checked = checked;
}

ToggleSwitch::ToggleSwitch(std::string caption, bool checked)
    : Button(std::move(caption), ButtonVariant::Ghost) {
    role = SemanticRole::Toggle;
    states.checked = checked;
}
CheckBox::CheckBox(std::string caption, bool checked) : ToggleSwitch(std::move(caption), checked) {
    role = SemanticRole::CheckBox;
}
RadioButton::RadioButton(std::string caption, std::string group, bool checked)
    : ToggleSwitch(std::move(caption), checked), group(std::move(group)) {
    role = SemanticRole::Radio;
}

SizeF ToggleSwitch::measure(float, float) {
    if (compactMetrics() && role == SemanticRole::CheckBox)
        return sized({showLabel ? std::ceil(textWidth(accessibleName, 12.5f)) + 28 : 18.f, 25});
    if (compactMetrics()) return sized({showLabel ? textWidth(accessibleName, 12.5f) + 50.f : 44.f, 25});
    if (!showLabel) return sized({role == SemanticRole::Toggle ? 44.f : 26.f, 28});
    return sized({textWidth(accessibleName) + (role == SemanticRole::Toggle ? 50.f : 30.f), 32});
}

namespace {
void drawCheckmark(Painter& p, UiContext& c, RectF box, Color color) {
    const auto r = c.physical(box);
    const auto col = UiContext::rgba(color);
    const float stroke = std::max(1.0f, 1.15f * c.scale);
    const gfx::Vec2 a{r.x + r.width * 0.24f, r.y + r.height * 0.54f};
    const gfx::Vec2 mid{r.x + r.width * 0.43f, r.y + r.height * 0.72f};
    const gfx::Vec2 b{r.x + r.width * 0.76f, r.y + r.height * 0.30f};
    p.drawCapsule(a, mid, stroke, col);
    p.drawCapsule(mid, b, stroke, col);
}

void drawToggleIndicator(Painter& p, UiContext& c, RectF box, SemanticRole role, bool checked) {
    auto& t = c.theme;
    if (role == SemanticRole::Toggle) {
        c.fill(p, {box.x + (checked ? 20 : 2), box.y + 2, 14, 14}, checked ? t.onAccent : t.text, c.pillRadius(14));
    } else if (checked) {
        if (role == SemanticRole::Radio)
            c.fill(p, inset(box, 5, 5), t.onAccent, c.itemRadius(4));
        else
            drawCheckmark(p, c, box, t.onAccent);
    }
}
void drawToggleTrack(Painter& p, UiContext& c, RectF box, SemanticRole role, bool checked, bool hot) {
    auto& t = c.theme;
    const float radius = c.itemRadius(role == SemanticRole::CheckBox ? 4.f : 10.f);
    c.fill(p, box, checked ? t.accent : t.surfaceSunken, radius);
    c.outline(p, box, hot && !checked ? t.accent : t.borderStrong, radius);
    drawToggleIndicator(p, c, box, role, checked);
}
bool usesDesktopChrome(const UiContext& c) noexcept {
    return c.compactDesktop() || c.style.interfaceStyle == InterfaceStyle::Desktop;
}
} // namespace

void ToggleSwitch::paint(Painter& p, UiContext& c) {
    if (paintLoading(p, c)) return;
    auto& t = c.theme;
    if (usesDesktopChrome(c) && role == SemanticRole::CheckBox) return chrome::desktopCheck(p, c, *this);
    bool hot = hovered && states.enabled;
    if (hot || states.pressed) c.fill(p, bounds, states.pressed ? t.surfacePressed : t.surfaceHover, c.itemRadius(6));
    float width = role == SemanticRole::Toggle ? 36.f : 18.f;
    RectF box{bounds.x + 4, bounds.y + bounds.height / 2 - 9, width, 18};
    drawToggleTrack(p, c, box, role, states.checked, hot);
    if (!showLabel) {
        textTruncated = false;
        return;
    }
    float left = width + 12;
    textTruncated = c.text(p, {bounds.x + left, bounds.y, std::max(0.f, bounds.width - left), bounds.height},
                           accessibleName, foreground(c), c.uiFontSize());
}

namespace {
template <class Toggle>
void updateChecked(Toggle& control, bool checked) {
    if (control.states.checked == checked) return;
    control.states.checked = checked;
    control.toggled.emit(checked);
}

template <class Toggle>
void activateToggle(Toggle& control, UiContext& c) {
    if (!canActivate(control)) return;
    WeakRef<Toggle> self(control);
    control.setChecked(!control.states.checked);
    if (self.alive()) control.Button::activate(c);
}
} // namespace

void ToggleButton::setChecked(bool checked) { updateChecked(*this, checked); }
void ToggleButton::activate(UiContext& c) { activateToggle(*this, c); }
void ToggleSwitch::setChecked(bool checked) { updateChecked(*this, checked); }
void ToggleSwitch::activate(UiContext& c) { activateToggle(*this, c); }

void RadioButton::activate(UiContext& c) {
    if (!canActivate(*this)) return;
    WeakRef<RadioButton> self(*this);
    if (auto* p = parent()) {
        std::vector<WeakRef<RadioButton>> siblings;
        siblings.reserve(p->children().size());
        for (auto& child : p->children()) {
            auto* radio = dynamic_cast<RadioButton*>(child.get());
            if (radio && radio != this && radio->group == group)
                siblings.emplace_back(*radio);
        }
        for (auto& sibling : siblings) {
            sibling.invoke([](RadioButton& radio) { radio.setChecked(false); });
        }
    }
    if (!self.alive()) return;
    setChecked(true);
    if (!self.alive()) return;
    Button::activate(c);
}

SegmentedControl::SegmentedControl(std::vector<std::string> options, size_t selected)
    : Widget(SemanticRole::Segmented), options_(std::move(options)) {
    states.focusable = true;
    if (options_.empty()) return;
    current_ = std::min(selected, options_.size() - 1);
    value = options_[current_];
}

void SegmentedControl::select(size_t i) {
    if (i >= options_.size() || i == current_) return;
    current_ = i;
    value = options_[i];
    changed.emit(i);
}

SizeF SegmentedControl::measure(float, float) {
    return sized({(optionWidth() + 22) * options_.size(), compactMetrics() ? 25.f : 34.f});
}

float SegmentedControl::optionWidth() const {
    float w = 0;
    for (auto& s : options_)
        w = std::max(w, textWidth(s));
    return w;
}

window::CursorShape SegmentedControl::cursorShape() const {
    return interactive() ? window::CursorShape::Pointer : window::CursorShape::Default;
}

size_t SegmentedControl::segmentAt(float x, float y) const {
    if (!contains(clippedBounds, x, y) || options_.empty()) return std::string::npos;
    return std::min(options_.size() - 1, size_t((x - bounds.x) / bounds.width * options_.size()));
}

void SegmentedControl::paint(Painter& p, UiContext& c) {
    c.fill(p, bounds, c.theme.surfaceSunken, c.surfaceRadius(7));
    if (options_.empty()) return;
    float w = bounds.width / options_.size();
    for (size_t i = 0; i < options_.size(); ++i) {
        RectF box{bounds.x + i * w, bounds.y, w, bounds.height};
        auto pill = inset(box, 2, 2);
        bool hot = hovered && i == hoveredSegment_;
        bool pressed = hot && i == pressedSegment_;
        Color color = c.theme.text;
        if (i == current_) {
            auto fill = pressed ? c.theme.surfacePressed : c.theme.selection;
            c.fill(p, pill, fill, c.itemRadius());
            color = ensureContrast(c.theme.link, fill);
        } else if (pressed) {
            c.fill(p, pill, c.theme.surfacePressed, c.itemRadius());
        } else if (hot) {
            c.fill(p, pill, c.theme.surfaceHover, c.itemRadius());
        }
        textTruncated |= c.text(p, inset(box, 6, 0), options_[i], color, c.uiFontSize(), true);
    }
}

bool SegmentedControl::onPointer(const PointerButtonEvent& e, UiContext&) {
    if (e.button != MouseButton::Left || options_.empty()) return false;
    hoveredSegment_ = segmentAt(e.x, e.y);
    pressedSegment_ = e.pressed ? hoveredSegment_ : std::string::npos;
    states.pressed = e.pressed;
    if (e.pressed) select(pressedSegment_);
    return true;
}

bool SegmentedControl::onMove(const PointerMoveEvent& e, UiContext&) {
    if (role == SemanticRole::ComboBox) return false;
    auto next = segmentAt(e.x, e.y);
    return std::exchange(hoveredSegment_, next) != next;
}

void SegmentedControl::onCancel() {
    Widget::onCancel();
    hoveredSegment_ = pressedSegment_ = std::string::npos;
}

bool SegmentedControl::onKey(const KeyEvent& e, UiContext&) {
    if (options_.empty()) return false;
    if (e.key == Key::Left || e.key == Key::Up)
        select(current_ ? current_ - 1 : options_.size() - 1);
    else if (e.key == Key::Right || e.key == Key::Down)
        select((current_ + 1) % options_.size());
    else
        return false;
    return true;
}

ComboBox::ComboBox(std::vector<std::string> options, size_t selected)
    : SegmentedControl(std::move(options), selected) {
    role = SemanticRole::ComboBox;
}

SizeF ComboBox::measure(float, float) {
    if (compactMetrics()) return sized({std::max(100.f, optionWidth() + 30), 25});
    return sized({std::max(96.f, optionWidth() + 42), 34});
}

void ComboBox::paint(Painter& p, UiContext& c) {
    if (usesDesktopChrome(c)) return chrome::desktopCombo(p, c, *this);
    chrome::tonal(*this, c.theme, c.style).paint(p, c, bounds, c.fieldRadius(6.f, bounds.height));
    const auto color = states.enabled ? c.theme.text : c.theme.textDisabled;
    auto label = inset(bounds, 10, 0);
    label.width = std::max(0.f, label.width - 20.f);
    textTruncated = c.text(p, label, value, color);
    chrome::chevronDown(p, c, {bounds.right() - 26, bounds.y, 20, bounds.height}, color);
}

bool ComboBox::open(UiContext& c) {
    return showPopup(c, true);
}

void ComboBox::activate(UiContext& c) {
    open(c);
}

bool ComboBox::showPopup(UiContext& c, bool keyboard) {
    auto* stack = OverlayStack::ancestor(*this);
    if (!stack || states.expanded || options_.empty()) return false;
    auto popup = std::make_unique<PopupMenu>();
    popup->semanticId = semanticId + "/options";
    popup->minimumWidth = bounds.width;
    for (size_t i = 0; i < options_.size(); ++i)
        popup->addItem(std::to_string(i), options_[i], true, i == currentIndex());
    if (keyboard) popup->highlight(currentIndex());
    popup->keep(popup->triggered.connect(
        WeakRef<ComboBox>(*this), [](ComboBox& box, std::string key) { box.select(std::stoull(key)); }));
    popup->keep(popup->dismissed.connect(WeakRef<ComboBox>(*this),
                                         [](ComboBox& box) { box.states.expanded = false; }));
    states.expanded = true;
    stack->push(std::move(popup), c, bounds, WeakRef<Widget>(*this));
    return true;
}
bool ComboBox::onPointer(const PointerButtonEvent& e, UiContext& c) {
    if (e.button != MouseButton::Left) return false;
    if (!e.pressed) return true;
    if (!states.expanded) return showPopup(c, false);
    auto* stack = OverlayStack::ancestor(*this);
    return stack && stack->close(c);
}
bool ComboBox::onKey(const KeyEvent& e, UiContext& c) {
    if (e.key == Key::Return || e.key == Key::Space || e.key == Key::F4) return open(c);
    return SegmentedControl::onKey(e, c);
}

void Divider::paint(Painter& p, UiContext& c) {
    c.fill(p, bounds, c.theme.divider);
}
StatusPill::StatusPill(std::string title, Tone tone) : Label(std::move(title), 12), tone(tone) {
}
SizeF StatusPill::measure(float, float) {
    return sized({textWidth(accessibleName, 12) + 18, 24});
}
void StatusPill::paint(Painter& p, UiContext& c) {
    auto& t = c.theme;
    Color bg[]{t.info, t.success, t.warning, t.danger, t.surfaceSunken};
    Color fg[]{t.onInfo, t.onSuccess, t.onWarning, t.onDanger, t.textSecondary};
    auto i = static_cast<size_t>(tone);
    c.fill(p, bounds, bg[i], c.pillRadius(bounds.height));
    if (tone == Tone::Neutral) c.outline(p, bounds, t.border, c.pillRadius(bounds.height));
    textTruncated = c.text(p, inset(bounds, 6, 0), accessibleName, fg[i], 12, true);
}
} // namespace nuski::ui
