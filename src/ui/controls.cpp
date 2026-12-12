#include <nuski/ui/overlays.h>

namespace nuski::ui {
Label::Label(std::string text, float size, bool secondary)
    : Widget(SemanticRole::Label, std::move(text)), fontSize(size), secondary(secondary) {
}

SizeF Label::measure(float, float) {
    return sized({textWidth(accessibleName, fontSize), fontSize + 8});
}
void Label::paint(Painter& p, UiContext& c) {
    textTruncated =
        c.text(p, bounds, accessibleName, secondary ? c.theme.textSecondary : c.theme.text, fontSize);
}

Button::Button(std::string caption, ButtonVariant variant)
    : Widget(SemanticRole::Button, std::move(caption)), variant(variant) {
    states.focusable = true;
}
SizeF Button::measure(float, float) {
    return sized({textWidth(accessibleName) + 28, 34});
}

Color Button::background(UiContext& c) const {
    auto& t = c.theme;
    if (!states.enabled) return t.surfaceSunken;
    if (variant == ButtonVariant::Danger) return t.danger;
    if (variant == ButtonVariant::Primary || states.selected)
        return states.pressed ? t.accentPressed : hovered ? t.accentHover : t.accent;
    if (states.pressed) return t.surfacePressed;
    if (hovered) return t.surfaceHover;
    return variant == ButtonVariant::Ghost ? Color{0, 0, 0, 0} : t.surfaceRaised;
}

Color Button::foreground(UiContext& c) const {
    if (!states.enabled) return c.theme.textDisabled;
    if (variant == ButtonVariant::Danger) return c.theme.onDanger;
    if (variant == ButtonVariant::Primary || states.selected) return c.theme.onAccent;
    return c.theme.text;
}

void Button::paint(Painter& p, UiContext& c) {
    c.fill(p, bounds, background(c), 6);
    if (variant == ButtonVariant::Tonal) c.outline(p, bounds, c.theme.border, 6);
    textTruncated = c.text(p, inset(bounds, 9, 0), accessibleName, foreground(c), 14, true);
}

bool Button::onPointer(const PointerButtonEvent& e, UiContext& c) {
    if (e.button != MouseButton::Left) return false;
    bool fire = states.pressed && !e.pressed && contains(clippedBounds, e.x, e.y);
    states.pressed = e.pressed;
    if (fire) activate(c);
    return true;
}

bool Button::onKey(const KeyEvent& e, UiContext& c) {
    if (e.key != Key::Return && e.key != Key::Space) return false;
    if (!e.repeat) activate(c);
    return true;
}
void Button::activate(UiContext&) {
    clicked.emit();
}

ToolButton::ToolButton(std::string glyph, std::string tip)
    : Button(tip, ButtonVariant::Ghost), glyph_(std::move(glyph)) {
    tooltip = std::move(tip);
    preferred = {34, 34};
}
void ToolButton::setMask(std::string key, gfx::MaskImage image) {
    key_ = std::move(key);
    mask_ = std::move(image);
    provider_ = {};
    cachedPx_ = mask_->width;
}
void ToolButton::setMaskProvider(std::string baseKey, std::function<gfx::MaskImage(unsigned)> provider) {
    key_ = std::move(baseKey);
    provider_ = std::move(provider);
    mask_.reset();
    cachedPx_ = 0;
}
void ToolButton::paint(Painter& p, UiContext& c) {
    c.fill(p, bounds, background(c), 6);
    const RectF phys = c.physical(inset(bounds, 7, 7));
    const unsigned targetPx = std::max(8u, static_cast<unsigned>(std::lround(std::min(phys.width, phys.height))));
    if (provider_ && cachedPx_ != targetPx) {
        mask_ = provider_(targetPx);
        cachedPx_ = targetPx;
    }
    if (mask_) {
        const std::string cacheKey = provider_ ? (key_ + "@" + std::to_string(cachedPx_)) : key_;
        if (auto region = c.glyphs.mask(cacheKey, *mask_)) {
            const float x = std::floor(phys.x + (phys.width - float(mask_->width)) * 0.5f + 0.5f);
            const float y = std::floor(phys.y + (phys.height - float(mask_->height)) * 0.5f + 0.5f);
            const RectF dst{x, y, float(mask_->width), float(mask_->height)};
            p.drawGlyph(dst, *region, c.rgba(foreground(c)), 0u);
            return;
        }
    }
    c.text(p, bounds, glyph_, foreground(c), 17, true);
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

void drawChevronDown(Painter& p, UiContext& c, RectF box, Color color) {
    const auto r = c.physical(box);
    const auto col = UiContext::rgba(color);
    const float stroke = std::max(0.9f, 0.95f * c.scale);
    const float cx = r.x + r.width * 0.5f;
    const float cy = r.y + r.height * 0.52f;
    const float dx = 3.8f * c.scale;
    const float dy = 2.4f * c.scale;
    p.drawCapsule({cx - dx, cy - dy}, {cx, cy + dy}, stroke, col);
    p.drawCapsule({cx, cy + dy}, {cx + dx, cy - dy}, stroke, col);
}
} // namespace

void ToggleSwitch::paint(Painter& p, UiContext& c) {
    auto& t = c.theme;
    bool toggle = role == SemanticRole::Toggle;
    float width = toggle ? 36 : 18, radius = role == SemanticRole::CheckBox ? 4 : 10;
    RectF box{bounds.x + 4, bounds.y + bounds.height / 2 - 9, width, 18};
    c.fill(p, box, states.checked ? t.accent : t.surfaceSunken, radius);
    c.outline(p, box, t.borderStrong, radius);
    if (toggle) {
        c.fill(p, {box.x + (states.checked ? 20 : 2), box.y + 2, 14, 14},
               states.checked ? t.onAccent : t.text, 7);
    } else if (states.checked) {
        if (role == SemanticRole::Radio)
            c.fill(p, inset(box, 5, 5), t.onAccent, 4);
        else
            drawCheckmark(p, c, box, t.onAccent);
    }
    float left = width + 12;
    textTruncated = c.text(p, {bounds.x + left, bounds.y, bounds.width - left, bounds.height}, accessibleName,
                           foreground(c));
}

void ToggleSwitch::setChecked(bool checked) {
    if (states.checked == checked) return;
    states.checked = checked;
    toggled.emit(checked);
}
void ToggleSwitch::activate(UiContext& c) {
    setChecked(!states.checked);
    Button::activate(c);
}

void RadioButton::activate(UiContext& c) {
    if (parent()) {
        for (auto& child : parent()->children()) {
            auto* radio = dynamic_cast<RadioButton*>(child.get());
            if (radio && radio != this && radio->group == group) radio->setChecked(false);
        }
    }
    setChecked(true);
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
    return sized({(optionWidth() + 22) * options_.size(), 34});
}

float SegmentedControl::optionWidth() const {
    float w = 0;
    for (auto& s : options_)
        w = std::max(w, textWidth(s));
    return w;
}

void SegmentedControl::paint(Painter& p, UiContext& c) {
    c.fill(p, bounds, c.theme.surfaceSunken, 7);
    if (options_.empty()) return;
    float w = bounds.width / options_.size();
    for (size_t i = 0; i < options_.size(); ++i) {
        RectF box{bounds.x + i * w, bounds.y, w, bounds.height};
        if (i == current_) c.fill(p, inset(box, 2, 2), c.theme.accent, 5);
        Color color = i == current_ ? c.theme.onAccent : c.theme.text;
        textTruncated |= c.text(p, inset(box, 6, 0), options_[i], color, 14, true);
    }
}

bool SegmentedControl::onPointer(const PointerButtonEvent& e, UiContext&) {
    if (e.button != MouseButton::Left || options_.empty()) return false;
    if (e.pressed && contains(bounds, e.x, e.y))
        select(size_t((e.x - bounds.x) / bounds.width * options_.size()));
    return true;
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
    return sized({std::max(96.f, optionWidth() + 42), 34});
}

void ComboBox::paint(Painter& p, UiContext& c) {
    c.fill(p, bounds, hovered ? c.theme.surfaceHover : c.theme.surfaceRaised, 6);
    c.outline(p, bounds, c.theme.border, 6);
    auto label = inset(bounds, 10, 0);
    label.width -= 20;
    textTruncated = c.text(p, label, value, c.theme.text);
    drawChevronDown(p, c, {bounds.right() - 26, bounds.y, 20, bounds.height}, c.theme.text);
}

bool ComboBox::open(UiContext& c) {
    auto* stack = OverlayStack::ancestor(*this);
    if (!stack || states.expanded || options_.empty()) return false;
    auto popup = std::make_unique<PopupMenu>();
    popup->semanticId = semanticId + "/options";
    popup->minimumWidth = bounds.width;
    for (size_t i = 0; i < options_.size(); ++i)
        popup->addItem(std::to_string(i), options_[i], true, i == currentIndex());
    popup->highlight(currentIndex());
    popup->keep(popup->triggered.connect(
        WeakRef<ComboBox>(*this), [](ComboBox& box, std::string key) { box.select(std::stoull(key)); }));
    popup->keep(popup->dismissed.connect(WeakRef<ComboBox>(*this),
                                         [](ComboBox& box) { box.states.expanded = false; }));
    states.expanded = true;
    stack->push(std::move(popup), c, bounds);
    return true;
}
bool ComboBox::onPointer(const PointerButtonEvent& e, UiContext& c) {
    if (e.button != MouseButton::Left) return false;
    bool pressed = std::exchange(states.pressed, e.pressed);
    return e.pressed || (pressed && contains(clippedBounds, e.x, e.y) && open(c));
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
    Color bg[]{t.info, t.success, t.warning, t.danger};
    Color fg[]{t.onInfo, t.onSuccess, t.onWarning, t.onDanger};
    auto i = static_cast<size_t>(tone);
    c.fill(p, bounds, bg[i], bounds.height / 2);
    textTruncated = c.text(p, inset(bounds, 6, 0), accessibleName, fg[i], 12, true);
}
} // namespace nuski::ui
