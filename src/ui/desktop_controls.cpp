// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/ui/desktop_controls.h>
#include "chrome.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <functional>
#include <utility>

namespace nuski::ui {
namespace {

constexpr float kSliderThumbRadius = 8.f;
constexpr float kSliderTrackHeight = 6.f;
constexpr float kSliderPadX = 10.f;
constexpr int kProgressCycleMs = 1200;
constexpr int kToastEntranceMs = 220;
constexpr float kToastMargin = 16.f;
constexpr float kToastGap = 8.f;
constexpr float kToastMaxWidth = 320.f;
constexpr float kToastSlidePx = 16.f;

std::uint64_t allocateTrackKey() noexcept {
    static std::atomic<std::uint64_t> counter{0x70000000ull};
    return counter.fetch_add(1, std::memory_order_relaxed) + 1;
}

std::string trimNumberZeros(std::string out) {
    if (out.find('.') != std::string::npos) {
        while (!out.empty() && out.back() == '0') out.pop_back();
        if (!out.empty() && out.back() == '.') out.pop_back();
    }
    return out == "-0" ? std::string("0") : out;
}

std::string formatNumber(float value) {
    if (!std::isfinite(value)) return "0";
    if (std::abs(value) < 1e-6f) value = 0.f;
    char buf[32];
    int len = std::snprintf(buf, sizeof(buf), "%.4f", double(value));
    if (len <= 0) return "0";
    std::string out(buf, static_cast<std::size_t>(std::min<int>(len, int(sizeof(buf) - 1))));
    return trimNumberZeros(std::move(out));
}

bool indeterminateAnimationSuppressed(bool widgetReducedMotion, const UiContext& c,
                                      const Animator* anim) noexcept {
    return widgetReducedMotion || c.reducedMotion || !anim;
}

Color severityAccent(const ThemeTokens& t, ToastSeverity severity) {
    switch (severity) {
    case ToastSeverity::Info:
        return t.info;
    case ToastSeverity::Success:
        return t.success;
    case ToastSeverity::Warning:
        return t.warning;
    case ToastSeverity::Error:
        return t.danger;
    }
    return t.info;
}

Color tabBackground(const ThemeTokens& t, const SemanticStates& states, bool hovered) {
    if (states.enabled && states.pressed) return t.surfacePressed;
    if (states.enabled && hovered) return t.surfaceHover;
    return states.selected ? t.surface : Color{0, 0, 0, 0};
}

Color tabForeground(const ThemeTokens& t, const SemanticStates& states, bool hovered) {
    if (!states.enabled) return t.textDisabled;
    return (states.selected || hovered) ? t.text : t.textSecondary;
}

class TabItem final : public Button {
public:
    TabItem(std::string key, std::string label, TabOptions opts, std::function<void()> close)
        : Button(std::move(label), ButtonVariant::Ghost), close_(std::move(close)),
          closable_(opts.closable && !(opts.pinned && opts.iconOnly)),
          pinned_(opts.pinned), iconOnly_(opts.iconOnly) {
        role = SemanticRole::Tab;
        value = std::move(key);
        tooltip = std::move(opts.tooltip);
        flexShrink = 0;
    }

    bool compactMode() const noexcept {
        const auto* bar = dynamic_cast<const TabBar*>(parent());
        return (bar && bar->compact) || compactMetrics();
    }

    bool documentMode() const noexcept {
        const auto* bar = dynamic_cast<const TabBar*>(parent());
        return bar && bar->style == TabStyle::Document;
    }

    RectF closeBounds() const {
        if (documentMode() || compactMode())
            return {bounds.right() - 20.f, bounds.y + (bounds.height - 16.f) * 0.5f, 16.f, 16.f};
        return {bounds.right() - 24.f, bounds.y + (bounds.height - 20.f) * 0.5f, 20.f, 20.f};
    }

    SizeF measure(float, float) override {
        const float height = compactMode() ? 28.f : 34.f;
        if (iconOnly_) return sized({34.f, height});
        const float iconExtra = hasMask() ? 20.f : 0.f;
        if (compactMode()) {
            const float extra = (closable_ ? 16.f : 0.f) + iconExtra;
            return sized({std::max(40.f, textWidth(accessibleName, 12.5f) + 16.f + extra), height});
        }
        const float extra = (closable_ ? 20.f : 0.f) + iconExtra;
        return sized({std::max(48.f, textWidth(accessibleName) + 28.f + extra), height});
    }

    void paintClose(Painter& p, UiContext& c) {
        const auto box = closeBounds();
        if (documentMode()) return paintCloseBadge(p, c, box);
        if (closePressed_ || closeHovered_)
            c.fill(p, inset(box, 1.f, 1.f), closePressed_ ? c.theme.surfacePressed : c.theme.surfaceHover, c.controlRadius(8));
        paintCloseMark(p, c, box, compactMode() ? 4.f : 6.f);
    }

    void paintSelectionBar(Painter& p, UiContext& c, bool compact) const {
        if (!states.selected) return;
        const float insetX = compact ? 4.f : 6.f;
        const float height = compact ? 2.f : 3.f;
        const float barW = std::max(0.f, bounds.width - 2.f * insetX);
        c.fill(p, {bounds.x + insetX, bounds.bottom() - height, barW, height}, c.theme.accent,
               c.controlRadius(height * 0.5f));
    }

    void paint(Painter& p, UiContext& c) override {
        const bool compact = compactMode();
        if (documentMode()) return paintDocument(p, c, compact);
        const auto& t = c.theme;
        Color bg = tabBackground(t, states, hovered);
        if (bg.a > 0) c.fill(p, bounds, bg, c.controlRadius(compact ? 4.f : 6.f));
        paintContent(p, c, compact, tabForeground(t, states, hovered));
        if (closable_) paintClose(p, c);
        paintSelectionBar(p, c, compact);
    }

    bool onPointer(const PointerButtonEvent& e, UiContext& c) override {
        if (e.button != MouseButton::Left || !closable_) return Button::onPointer(e, c);
        const bool over = contains(closeBounds(), e.x, e.y);
        if (e.pressed) {
            closePressed_ = over;
            if (over) return true;
            return Button::onPointer(e, c);
        }
        if (!std::exchange(closePressed_, false)) return Button::onPointer(e, c);
        if (over && close_) close_();
        return true;
    }

    bool onMove(const PointerMoveEvent& e, UiContext& c) override {
        const bool over = closable_ && contains(closeBounds(), e.x, e.y);
        const bool hoverChanged = std::exchange(closeHovered_, over) != over;
        return Button::onMove(e, c) || hoverChanged;
    }

    void onCancel() override {
        closePressed_ = closeHovered_ = false;
        Button::onCancel();
    }

private:
    static constexpr Color clear{0, 0, 0, 0};

    float documentRadius(const UiContext& c, bool compact) const {
        return c.controlRadius(compact ? 4.f : 6.f);
    }

    Color documentBackground(const ThemeTokens& t) const {
        if (states.selected) return t.surface;
        if (states.enabled && states.pressed) return t.surfacePressed;
        if (states.enabled && hovered) return t.surfaceHover;
        return clear;
    }

    std::size_t siblingIndex() const {
        const auto* owner = parent();
        if (!owner) return std::string::npos;
        const auto& siblings = owner->children();
        for (std::size_t i = 0; i < siblings.size(); ++i)
            if (siblings[i].get() == this) return i;
        return std::string::npos;
    }

    bool beforeSelectedTab() const {
        const auto* owner = parent();
        const std::size_t index = siblingIndex();
        if (!owner || index == std::string::npos || index + 1 >= owner->children().size()) return false;
        return owner->children()[index + 1]->states.selected;
    }

    void paintDocumentSurface(Painter& p, UiContext& c, Color bg, float radius) const {
        if (!bg.a) return;
        const float r = radius * c.scale;
        p.fillRoundedRect(c.physical(bounds), {r, r, 0.f, 0.f}, UiContext::rgba(bg));
    }

    void paintDocumentStroke(Painter& p, UiContext& c, float radius) const {
        const auto physical = c.physical(bounds);
        const float width = std::max(1.f, c.scale);
        const float r = radius * c.scale;
        p.pushClip(physical);
        p.strokeRoundedRect({physical.x, physical.y, physical.width, physical.height + width},
                            {r, r, 0.f, 0.f}, width, UiContext::rgba(c.theme.border));
        p.popClip();
        const float horizontal = std::max(width, r * 0.7f);
        const float capWidth = physical.width - 2 * horizontal;
        if (capWidth > 0.f)
            p.fillRoundedRect({physical.x + horizontal, physical.y, capWidth, 2 * c.scale}, {},
                              UiContext::rgba(c.theme.accent));
    }

    void paintDocumentSeparator(Painter& p, UiContext& c) const {
        if (!pinned_ && states.selected) return;
        if (!pinned_ && beforeSelectedTab()) return;
        const auto physical = c.physical(bounds);
        const float width = std::max(1.f, c.scale);
        float y = physical.y;
        float height = physical.height;
        if (!pinned_) {
            const float insetY = (compactMode() ? 6.f : 8.f) * c.scale;
            y += insetY;
            height = std::max(0.f, height - 2 * insetY);
        }
        if (height > 0.f)
            p.fillRoundedRect({physical.right() - width, y, width, height}, {}, UiContext::rgba(c.theme.divider));
    }

    void paintDocument(Painter& p, UiContext& c, bool compact) {
        const auto& t = c.theme;
        const float radius = documentRadius(c, compact);
        paintDocumentSurface(p, c, documentBackground(t), radius);
        if (states.selected) paintDocumentStroke(p, c, radius);
        paintDocumentSeparator(p, c);
        paintContent(p, c, compact, tabForeground(t, states, hovered));
        if (closable_) paintClose(p, c);
    }

    RectF contentBounds(bool compact) const {
        auto textBox = inset(bounds, compact ? 8.f : 10.f, 0);
        if (closable_) textBox.width = std::max(0.f, textBox.width - (compact ? 16.f : 18.f));
        return textBox;
    }

    void paintIconOnly(Painter& p, UiContext& c, RectF box, Color fg, float fontSize) {
        constexpr float side = 15.f;
        if (auto* icon = mask()) {
            const RectF image{bounds.x + (bounds.width - side) * 0.5f,
                              bounds.y + (bounds.height - side) * 0.5f, side, side};
            if (icon->draw(p, c, image, fg)) {
                textTruncated = false;
                return;
            }
        }
        textTruncated = c.text(p, box, accessibleName, fg, fontSize, true);
    }

    void paintIconText(Painter& p, UiContext& c, RectF box, Color fg, float fontSize) {
        const bool hasText = !accessibleName.empty();
        const float iconW = std::min(iconSize, box.width);
        const float gap = hasText && iconW > 0.f ? 5.f : 0.f;
        const float textW = hasText ? std::min(c.width(accessibleName, fontSize),
                                               std::max(0.f, box.width - iconW - gap)) : 0.f;
        const float group = iconW + gap + textW;
        const float start = box.x + std::max(0.f, (box.width - group) * 0.5f);
        const float side = std::min(iconW, bounds.height);
        if (auto* icon = mask())
            icon->draw(p, c, {start, bounds.y + (bounds.height - side) * 0.5f, iconW, side}, fg);
        const RectF textBox{start + iconW + gap, box.y, textW, box.height};
        textTruncated = hasText && c.text(p, textBox, accessibleName, fg, fontSize, false);
    }

    void paintContent(Painter& p, UiContext& c, bool compact, Color fg) {
        const float fontSize = compact ? 12.5f : 14.f;
        const auto box = contentBounds(compact);
        if (iconOnly_) return paintIconOnly(p, c, box, fg, fontSize);
        if (!hasMask()) {
            textTruncated = c.text(p, box, accessibleName, fg, fontSize, true);
            return;
        }
        paintIconText(p, c, box, fg, fontSize);
    }

    void paintCloseMark(Painter& p, UiContext& c, RectF box, float markInset, Color markColor) const {
        const auto r = c.physical(inset(box, markInset, markInset));
        const auto color = UiContext::rgba(markColor);
        p.drawCapsule({r.x, r.y}, {r.right(), r.bottom()}, c.scale, color);
        p.drawCapsule({r.right(), r.y}, {r.x, r.bottom()}, c.scale, color);
    }

    void paintCloseMark(Painter& p, UiContext& c, RectF box, float markInset) const {
        paintCloseMark(p, c, box, markInset, closeHovered_ ? c.theme.text : c.theme.textSecondary);
    }

    Color closeBadgeFill(const ThemeTokens& t) const {
        if (closePressed_) return blend(Color{0, 0, 0, 36}, t.danger);
        if (closeHovered_) return t.danger;
        if (states.selected) return blend(Color{t.danger.r, t.danger.g, t.danger.b, 210}, t.surface);
        return t.surfaceRaised;
    }

    void paintCloseBadge(Painter& p, UiContext& c, RectF box) const {
        const RectF badge{box.x + 1.f, box.y + 1.f, 14.f, 14.f};
        const bool emphasized = states.selected || closeHovered_ || closePressed_;
        const Color fill = closeBadgeFill(c.theme);
        const Color rim = emphasized ? blend(Color{0, 0, 0, 30}, fill) : c.theme.border;
        const Color mark = emphasized ? ensureContrast(c.theme.onDanger, fill, 4.5)
                                      : ensureContrast(c.theme.textSecondary, fill, 3.0);
        c.surface(p, badge, fill, 2.5f, rim, 1.f);
        paintCloseMark(p, c, badge, 4.f, mark);
    }

    std::function<void()> close_;
    bool closable_{};
    bool pinned_{};
    bool iconOnly_{};
    bool closePressed_{}, closeHovered_{};
};

class ToastCard final : public Widget {
public:
    ToastCard(std::string title, std::string body, ToastSeverity severity)
        : Widget(SemanticRole::Alert, std::move(title)), severity_(severity) {
        value = std::move(body);
    }

    void setProgress(float p) noexcept { progress_ = std::clamp(p, 0.f, 1.f); }
    float progress() const noexcept { return progress_; }

    SizeF measure(float availW, float) override {
        float width = std::min(kToastMaxWidth, std::max(160.f, availW));
        float height = value.empty() ? 42.f : 62.f;
        return sized({width, height});
    }

    void paint(Painter& p, UiContext& c) override {
        const auto& t = c.theme;
        c.fill(p, bounds, t.surfaceRaised, c.controlRadius(8));
        c.outline(p, bounds, t.border, c.controlRadius(8));
        c.fill(p, {bounds.x + 1.f, bounds.y + 6.f, 4.f, std::max(0.f, bounds.height - 12.f)},
               severityAccent(t, severity_), c.controlRadius(2));
        auto content = RectF{bounds.x + 14.f, bounds.y + 8.f, std::max(0.f, bounds.width - 24.f),
                             std::max(0.f, bounds.height - 16.f)};
        if (value.empty()) {
            textTruncated = c.text(p, content, accessibleName, t.text, 14);
            return;
        }
        bool titleClip = c.text(p, {content.x, content.y, content.width, 22.f}, accessibleName, t.text, 14);
        bool bodyClip =
            c.text(p, {content.x, content.y + 24.f, content.width, 20.f}, value, t.textSecondary, 12);
        textTruncated = titleClip || bodyClip;
    }

private:
    ToastSeverity severity_;
    float progress_{0.f};
};

RectF imageDestPhysical(RectF physBounds, unsigned iw, unsigned ih, ScaleMode mode) {
    float fw = float(iw), fh = float(ih);
    if (mode == ScaleMode::Stretch) return physBounds;
    if (mode == ScaleMode::PixelExact) {
        float x = std::floor(physBounds.x + (physBounds.width - fw) * 0.5f);
        float y = std::floor(physBounds.y + (physBounds.height - fh) * 0.5f);
        return {x, y, fw, fh};
    }
    float sx = physBounds.width / fw;
    float sy = physBounds.height / fh;
    float scale = mode == ScaleMode::Cover ? std::max(sx, sy) : std::min(sx, sy);
    float w = fw * scale;
    float h = fh * scale;
    return {physBounds.x + (physBounds.width - w) * 0.5f,
            physBounds.y + (physBounds.height - h) * 0.5f, w, h};
}

} // namespace

// --- Slider ---

Slider::Slider(float minVal, float maxVal, float initial, float stepVal)
    : Widget(SemanticRole::Slider), min(minVal), max(std::max(minVal, maxVal)),
      step(std::max(0.f, stepVal)) {
    states.focusable = true;
    value_ = clampAndSnap(initial);
    syncValueString();
}

float Slider::clampAndSnap(float v) const {
    float lo = min;
    float hi = std::max(min, max);
    if (!std::isfinite(v)) return lo;
    if (step > 0.f && std::isfinite(step)) v = lo + std::round((v - lo) / step) * step;
    return std::clamp(v, lo, hi);
}

float Slider::fraction() const {
    float span = max - min;
    return span > 0.f ? std::clamp((value_ - min) / span, 0.f, 1.f) : 0.f;
}

float Slider::valueFromX(float x) const {
    float trackW = std::max(1.f, bounds.width - 2.f * kSliderPadX);
    float frac = std::clamp((x - (bounds.x + kSliderPadX)) / trackW, 0.f, 1.f);
    return min + frac * std::max(0.f, max - min);
}

float Slider::smallStep() const {
    if (step > 0.f && std::isfinite(step)) return step;
    return std::max(0.f, max - min) * 0.05f;
}

float Slider::pageStep() const {
    float span = std::max(0.f, max - min);
    return std::min(span, std::max(smallStep() * 2.f, span * 0.1f));
}

void Slider::syncValueString() {
    Widget::value = formatNumber(value_);
}

void Slider::setValue(float v) {
    float next = clampAndSnap(v);
    if (next == value_) return;
    value_ = next;
    syncValueString();
    valueChanged.emit(value_);
}

void Slider::setRange(float minVal, float maxVal) {
    min = minVal;
    max = std::max(minVal, maxVal);
    float next = clampAndSnap(value_);
    bool changed = next != value_;
    value_ = next;
    syncValueString();
    if (changed) valueChanged.emit(value_);
}

window::CursorShape Slider::cursorShape() const {
    if (!interactive()) return window::CursorShape::Default;
    return states.pressed ? window::CursorShape::Grabbing : window::CursorShape::Pointer;
}

SizeF Slider::measure(float, float) {
    return sized({180.f, 28.f});
}

void Slider::paint(Painter& p, UiContext& c) {
    const auto& t = c.theme;
    float trackW = std::max(0.f, bounds.width - 2.f * kSliderPadX);
    float trackY = bounds.y + (bounds.height - kSliderTrackHeight) * 0.5f;
    RectF track{bounds.x + kSliderPadX, trackY, trackW, kSliderTrackHeight};
    c.fill(p, track, t.surfaceSunken, c.controlRadius(kSliderTrackHeight * 0.5f));
    c.outline(p, track, t.borderStrong, c.controlRadius(kSliderTrackHeight * 0.5f));
    float frac = fraction();
    float fillW = trackW * frac;
    Color accent = !states.enabled ? t.textDisabled
                   : states.pressed ? t.accentPressed
                   : hovered        ? t.accentHover
                                    : t.accent;
    if (fillW > 0.f) c.fill(p, {track.x, track.y, fillW, track.height}, accent, c.controlRadius(kSliderTrackHeight * 0.5f));
    float cx = track.x + fillW;
    float cy = bounds.y + bounds.height * 0.5f;
    RectF thumb{cx - kSliderThumbRadius, cy - kSliderThumbRadius, kSliderThumbRadius * 2.f,
                kSliderThumbRadius * 2.f};
    c.fill(p, thumb, states.enabled ? t.surfaceRaised : t.surfaceSunken, c.controlRadius(kSliderThumbRadius));
    c.outline(p, thumb, accent, c.controlRadius(kSliderThumbRadius), 2.f);
}

bool Slider::onPointer(const PointerButtonEvent& e, UiContext&) {
    if (e.button != MouseButton::Left) return false;
    states.pressed = e.pressed;
    if (e.pressed) setValue(valueFromX(e.x));
    return true;
}

bool Slider::onMove(const PointerMoveEvent& e, UiContext& c) {
    if (!states.pressed && c.captured() != this) return false;
    setValue(valueFromX(e.x));
    return true;
}

void Slider::onCancel() {
    Widget::onCancel();
}

bool Slider::onKey(const KeyEvent& e, UiContext&) {
    switch (e.key) {
    case Key::Left:
    case Key::Down:
        setValue(value_ - smallStep());
        return true;
    case Key::Right:
    case Key::Up:
        setValue(value_ + smallStep());
        return true;
    case Key::PageDown:
        setValue(value_ - pageStep());
        return true;
    case Key::PageUp:
        setValue(value_ + pageStep());
        return true;
    case Key::Home:
        setValue(min);
        return true;
    case Key::End:
        setValue(max);
        return true;
    default:
        return false;
    }
}

// --- ProgressBar ---

ProgressBar::ProgressBar(float initial)
    : Widget(SemanticRole::ProgressBar), trackKey_(allocateTrackKey()) {
    progress_ = std::isfinite(initial) ? std::clamp(initial, 0.f, 1.f) : 0.f;
    syncValueString();
}

ProgressBar::~ProgressBar() {
    stopAnimation(contextPtr());
}

void ProgressBar::syncValueString() {
    if (indeterminate_) {
        Widget::value = "indeterminate";
        return;
    }
    Widget::value = std::to_string(std::lround(progress_ * 100.f)) + "%";
}

void ProgressBar::stopAnimation(UiContext* c) {
    if (!animating_) return;
    animating_ = false;
    if (c) {
        if (auto* anim = c->animator()) anim->cancel(trackKey_);
    }
}

void ProgressBar::setProgress(float fraction) {
    progress_ = std::isfinite(fraction) ? std::clamp(fraction, 0.f, 1.f) : 0.f;
    syncValueString();
}

void ProgressBar::setIndeterminate(bool enabled) {
    if (indeterminate_ == enabled) return;
    indeterminate_ = enabled;
    syncValueString();
    auto* c = contextPtr();
    if (!enabled) {
        stopAnimation(c);
        return;
    }
    if (c) syncIndeterminate(*c);
}

void ProgressBar::syncIndeterminate(UiContext& c) {
    if (!indeterminate_) {
        stopAnimation(&c);
        return;
    }
    auto* anim = c.animator();
    if (indeterminateAnimationSuppressed(reducedMotion, c, anim)) {
        stopAnimation(&c);
        phase_ = 0.5f;
        return;
    }
    if (animating_) return;
    animating_ = true;
    phase_ = 0.f;
    WeakRef<ProgressBar> self(*this);
    anim->tween(
        WeakRef<Widget>(*this), trackKey_, 0.f, 1.f, kProgressCycleMs, Easing::Linear,
        [self](float v) {
            self.invoke([v](ProgressBar& bar) {
                bar.phase_ = v;
                if (auto* ctx = bar.contextPtr(); ctx && ctx->window) ctx->window->requestFrame();
            });
        },
        [self] {
            self.invoke([](ProgressBar& bar) {
                bar.animating_ = false;
                if (auto* ctx = bar.contextPtr(); ctx && bar.indeterminate_) bar.syncIndeterminate(*ctx);
            });
        });
}

SizeF ProgressBar::measure(float, float) {
    return sized({180.f, 10.f});
}

void ProgressBar::paint(Painter& p, UiContext& c) {
    const auto& t = c.theme;
    float h = std::min(bounds.height, 8.f);
    float r = c.controlRadius(h * 0.5f);
    RectF track{bounds.x, bounds.y + (bounds.height - h) * 0.5f, bounds.width, h};
    c.fill(p, track, t.surfaceSunken, r);
    c.outline(p, track, t.border, r);
    if (!indeterminate_) {
        float fillW = track.width * progress_;
        if (fillW > 0.f) c.fill(p, {track.x, track.y, fillW, h}, t.accent, r);
        return;
    }
    syncIndeterminate(c);
    float barW = track.width * 0.35f;
    float x0 = (reducedMotion || c.reducedMotion)
                   ? track.x + (track.width - barW) * 0.5f
                   : track.x - barW + (track.width + barW) * phase_;
    float left = std::clamp(x0, track.x, track.right());
    float right = std::clamp(x0 + barW, track.x, track.right());
    if (right > left) c.fill(p, {left, track.y, right - left, h}, t.accent, r);
}

// --- TabBar ---

TabBar::TabBar() : FlexBox(Direction::Row, 4.f, 0.f) {
    role = SemanticRole::TabList;
}

Button& TabBar::addTab(std::string key, std::string label, bool closable) {
    TabOptions opts;
    opts.closable = closable;
    return addTab(std::move(key), std::move(label), std::move(opts));
}

Button& TabBar::addTab(std::string key, std::string label, TabOptions opts) {
    auto close = [owner = WeakRef<TabBar>(*this), key] {
        owner.invoke([&](TabBar& bar) { bar.closeRequested.emit(key); });
    };
    auto& item = emplace<TabItem>(key, std::move(label), opts, std::move(close));
    item.semanticId = semanticId.empty() ? key : semanticId + "/" + key;
    item.keep(item.clicked.connect(WeakRef<TabBar>(*this), [key](TabBar& bar) { bar.selectKey(key); }));
    keys_.push_back(std::move(key));
    options_.push_back(std::move(opts));
    tabs_.push_back(WeakRef<Button>(item));
    if (current_ == kNone) {
        current_ = 0;
        syncSelectedStates();
    }
    return item;
}

namespace {
Button* resolveTabButton(const WeakRef<Button>& ref) {
    Button* result = nullptr;
    ref.invoke([&](Button& button) { result = &button; });
    return result;
}

} // namespace

void TabBar::retireTabButton(Button* button) {
    if (!button) return;
    if (auto* c = contextPtr()) {
        c->destroyLater(*button);
        return;
    }
    if (button->parent() == this) take(*button);
}

bool TabBar::removeTab(std::string_view key) {
    const auto it = std::ranges::find(keys_, key);
    if (it == keys_.end()) return false;
    const std::size_t index = std::size_t(it - keys_.begin());
    if (options_[index].pinned) return false;
    Button* button = resolveTabButton(tabs_[index]);
    const bool wasCurrent = index == current_;
    keys_.erase(it);
    options_.erase(options_.begin() + static_cast<std::ptrdiff_t>(index));
    tabs_.erase(tabs_.begin() + static_cast<std::ptrdiff_t>(index));
    if (keys_.empty()) {
        current_ = kNone;
    } else if (index < current_) {
        --current_;
    } else if (wasCurrent) {
        current_ = std::min(index, keys_.size() - 1);
    }
    syncSelectedStates();
    retireTabButton(button);
    if (wasCurrent && current_ != kNone) changed.emit(keys_[current_]);
    return true;
}

void TabBar::clearTabs() {
    std::vector<Button*> buttons;
    for (const auto& ref : tabs_) buttons.push_back(resolveTabButton(ref));
    keys_.clear();
    options_.clear();
    tabs_.clear();
    current_ = kNone;
    Widget::value.clear();
    for (auto* button : buttons) retireTabButton(button);
}

void TabBar::syncSelectedStates() {
    for (std::size_t i = 0; i < tabs_.size(); ++i) {
        if (auto* button = resolveTabButton(tabs_[i])) button->states.selected = (i == current_);
    }
    Widget::value = current_ < keys_.size() ? keys_[current_] : std::string{};
}

void TabBar::select(std::size_t index) {
    if (index >= keys_.size()) return;
    bool didChange = current_ != index;
    current_ = index;
    syncSelectedStates();
    if (didChange) changed.emit(keys_[current_]);
}

bool TabBar::selectKey(std::string_view key) {
    for (std::size_t i = 0; i < keys_.size(); ++i) {
        if (keys_[i] == key) {
            select(i);
            return true;
        }
    }
    return false;
}

std::string_view TabBar::currentKey() const noexcept {
    return current_ < keys_.size() ? std::string_view(keys_[current_]) : std::string_view{};
}

std::size_t TabBar::focusedTabIndex(const UiContext& c) const {
    auto* focused = c.focused();
    for (std::size_t i = 0; i < tabs_.size(); ++i)
        if (resolveTabButton(tabs_[i]) == focused) return i;
    return current_ < keys_.size() ? current_ : 0;
}

Widget* TabBar::tabWidget(std::size_t index) const {
    return index < tabs_.size() ? resolveTabButton(tabs_[index]) : nullptr;
}

SizeF TabBar::measure(float availW, float availH) {
    const float savedGap = gap;
    const Align savedAlign = align;
    if (style == TabStyle::Document) {
        gap = 0.f;
        align = Align::Stretch;
    }
    const auto result = FlexBox::measure(availW, availH);
    gap = savedGap;
    align = savedAlign;
    return result;
}

void TabBar::arrange(RectF box) {
    const float savedGap = gap;
    const Align savedAlign = align;
    if (style == TabStyle::Document) {
        gap = 0.f;
        align = Align::Stretch;
    }
    FlexBox::arrange(box);
    gap = savedGap;
    align = savedAlign;
}

void TabBar::paint(Painter& p, UiContext& c) {
    c.fill(p, {bounds.x, bounds.bottom() - 1.f, bounds.width, 1.f}, c.theme.divider);
}

namespace {
std::optional<std::size_t> nextTabIndex(Key key, std::size_t base, std::size_t count) {
    if (key == Key::Left) return base > 0 ? base - 1 : count - 1;
    if (key == Key::Right) return (base + 1) % count;
    if (key == Key::Home) return 0;
    if (key == Key::End) return count - 1;
    if (key == Key::Return || key == Key::Space) return base;
    return std::nullopt;
}
} // namespace

bool TabBar::onKey(const KeyEvent& e, UiContext& c) {
    if (keys_.empty()) return false;
    auto target = nextTabIndex(e.key, focusedTabIndex(c), keys_.size());
    if (!target) return false;
    select(*target);
    if (auto* w = tabWidget(*target)) c.focus(w);
    return true;
}

// --- Splitter ---

Splitter::Splitter(Direction dir, float initialRatio)
    : Widget(SemanticRole::Splitter), direction(dir), ratio_(std::clamp(initialRatio, 0.1f, 0.9f)) {
    states.focusable = true;
    focusVisual = FocusVisual::Custom;
    syncValueString();
}

Splitter::Splitter(std::unique_ptr<Widget> firstPane, std::unique_ptr<Widget> secondPane,
                   Direction dir, float initialRatio)
    : Splitter(dir, initialRatio) {
    if (firstPane) add(std::move(firstPane));
    if (secondPane) add(std::move(secondPane));
}

Widget* Splitter::first() const noexcept {
    return children().size() >= 1 ? children()[0].get() : nullptr;
}

Widget* Splitter::second() const noexcept {
    return children().size() >= 2 ? children()[1].get() : nullptr;
}

float Splitter::firstPaneSize(float usable, float ratio) const {
    const float lower = std::max(0.f, minFirst.value_or(minPaneSize));
    const float upper = usable - std::max(0.f, minSecond.value_or(minPaneSize));
    if (firstCollapsible && (ratio <= 0.f || usable * ratio < lower * 0.5f)) return 0.f;
    if (lower > upper) return usable * 0.5f;
    return std::clamp(usable * ratio, lower, upper);
}

Splitter::Layout Splitter::computeLayout(RectF box) const {
    if (!secondVisible) {
        RectF empty{box.right(), box.bottom(), 0.f, 0.f};
        return {box, empty, empty};
    }
    if (direction == Direction::Row) {
        float usable = std::max(0.f, box.width - thickness);
        float firstW = firstPaneSize(usable, ratio_);
        float divW = std::min(thickness, std::max(0.f, box.width - firstW));
        RectF r1{box.x, box.y, firstW, box.height};
        RectF div{box.x + firstW, box.y, divW, box.height};
        RectF r2{div.right(), box.y, usable - firstW, box.height};
        return {r1, div, r2};
    }
    float usable = std::max(0.f, box.height - thickness);
    float firstH = firstPaneSize(usable, ratio_);
    float divH = std::min(thickness, std::max(0.f, box.height - firstH));
    RectF r1{box.x, box.y, box.width, firstH};
    RectF div{box.x, box.y + firstH, box.width, divH};
    RectF r2{box.x, div.bottom(), box.width, usable - firstH};
    return {r1, div, r2};
}

void Splitter::syncValueString() {
    Widget::value = std::to_string(std::lround(ratio_ * 100.f)) + "%";
}

void Splitter::setSecondVisible(bool show) {
    if (secondVisible == show) return;
    secondVisible = show;
    if (auto* pane = second()) pane->visible = show;
    if (!show) {
        if (auto* c = contextPtr(); c && c->captured() == this)
            c->cancelCapture();
        else
            onCancel();
    }
    if (!bounds.empty()) arrange(bounds);
}

namespace {
bool sameRect(RectF a, RectF b) noexcept {
    return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
}

bool paneBoundsMatch(const Widget* pane, RectF expected, bool requireArrange) noexcept {
    return !pane || !requireArrange || sameRect(pane->bounds, expected);
}

bool splitterLayoutUnchanged(const Splitter& s, RectF firstBox, RectF secondBox) {
    const auto* a = s.first();
    const auto* b = s.second();
    if (a && s.firstCollapsible && a->visible != (!s.secondVisible || !firstBox.empty()))
        return false;
    return paneBoundsMatch(a, firstBox, a && a->visible) &&
           paneBoundsMatch(b, secondBox, b && (b->visible || !s.secondVisible));
}
} // namespace

void Splitter::setRatio(float nextRatio) {
    if (!std::isfinite(nextRatio)) return;
    const float usable = (direction == Direction::Row ? bounds.width : bounds.height) - thickness;
    float clamped = std::clamp(nextRatio, firstCollapsible ? 0.f : 0.1f, 0.9f);
    if (usable > 0.f) clamped = firstPaneSize(usable, clamped) / usable;
    const bool changed = clamped != ratio_;
    ratio_ = clamped;
    if (!bounds.empty()) {
        const auto layout = computeLayout(bounds);
        if (changed || !splitterLayoutUnchanged(*this, layout.first, layout.second)) arrange(bounds);
    }
    if (!changed) return;
    syncValueString();
    ratioChanged.emit(ratio_);
}

RectF Splitter::dividerBounds() const {
    return secondVisible ? computeLayout(bounds).divider : RectF{};
}

SizeF Splitter::measure(float availW, float availH) {
    SizeF a = first() && first()->visible ? first()->measureCached(availW, availH) : SizeF{};
    SizeF b = secondVisible && second() && second()->visible ? second()->measureCached(availW, availH) : SizeF{};
    if (!secondVisible) return sized({a.width, a.height});
    if (direction == Direction::Row)
        return sized({a.width + b.width + thickness, std::max(a.height, b.height)});
    return sized({std::max(a.width, b.width), a.height + b.height + thickness});
}

void Splitter::arrange(RectF box) {
    setBounds(box);
    auto layout = computeLayout(box);
    if (auto* a = first(); a && firstCollapsible)
        a->visible = !secondVisible || !layout.first.empty();
    if (auto* a = first(); a && a->visible) a->arrange(layout.first);
    if (auto* b = second(); b && (b->visible || !secondVisible)) b->arrange(layout.second);
}

Widget* Splitter::hitTest(float x, float y) {
    if (!visible || !contains(clippedBounds, x, y)) return nullptr;
    if (contains(dividerBounds(), x, y)) return this;
    return Widget::hitTest(x, y);
}

window::CursorShape Splitter::cursorShape() const {
    if (!interactive()) return window::CursorShape::Default;
    if (!dragging_ && !(hovered && overDivider_)) return window::CursorShape::Default;
    return direction == Direction::Row ? window::CursorShape::ResizeEW : window::CursorShape::ResizeNS;
}

namespace {
void paintDividerFocus(Painter& p, UiContext& c, const Splitter& splitter) {
    if (!splitter.states.focused || !c.focusVisible() || splitter.focusVisual != FocusVisual::Custom) return;
    const auto& t = c.theme;
    const auto ring = ensureContrastOnAll(t.focusRing, std::array{t.window, t.surface, t.surfaceHover}, 3.0);
    chrome::focusStroke(p, c, splitter, splitter.dividerBounds(), 2, ring);
}

void paintDotGrip(Painter& p, UiContext& c, RectF div, Direction direction, Color ink) {
    const float cx = div.x + div.width * 0.5f;
    const float cy = div.y + div.height * 0.5f;
    for (int i = 0; i < 7; ++i) {
        const float offset = float(i - 3) * 4.f;
        const RectF dot = direction == Direction::Row
                              ? RectF{cx - 1.f, cy + offset - 1.f, 2.f, 2.f}
                              : RectF{cx + offset - 1.f, cy - 1.f, 2.f, 2.f};
        c.fill(p, dot, ink, c.controlRadius(1.f));
    }
}
} // namespace

void Splitter::paint(Painter& p, UiContext& c) {
    if (!secondVisible) return;
    const auto& t = c.theme;
    auto div = dividerBounds();
    const bool hot = hovered && overDivider_;
    if (dragging_ || hot) c.fill(p, div, t.surfaceHover, c.controlRadius(2));
    paintDividerFocus(p, c, *this);
    Color grip = dragging_ ? t.accent : (hot ? t.borderStrong : t.divider);
    if (thickness <= 6.f || c.compactMetrics()) {
        paintDotGrip(p, c, div, direction, grip);
        return;
    }
    if (direction == Direction::Row) {
        float h = std::min(36.f, std::max(8.f, div.height * 0.35f));
        c.fill(p, {div.x + (div.width - 2.f) * 0.5f, div.y + (div.height - h) * 0.5f, 2.f, h}, grip, c.controlRadius(1));
        return;
    }
    float w = std::min(36.f, std::max(8.f, div.width * 0.35f));
    c.fill(p, {div.x + (div.width - w) * 0.5f, div.y + (div.height - 2.f) * 0.5f, w, 2.f}, grip, c.controlRadius(1));
}

bool Splitter::onPointer(const PointerButtonEvent& e, UiContext&) {
    if (e.button != MouseButton::Left || !secondVisible) return false;
    bool over = contains(dividerBounds(), e.x, e.y);
    overDivider_ = over;
    if (e.pressed) {
        if (!over) return false;
        dragging_ = true;
        states.pressed = true;
        return true;
    }
    if (!dragging_) return false;
    dragging_ = false;
    states.pressed = false;
    return true;
}

bool Splitter::onMove(const PointerMoveEvent& e, UiContext&) {
    if (!secondVisible) return false;
    bool over = contains(dividerBounds(), e.x, e.y);
    bool hoverChanged = std::exchange(overDivider_, over) != over;
    if (!dragging_) return hoverChanged;
    float usable = (direction == Direction::Row ? bounds.width : bounds.height) - thickness;
    if (usable <= 0.f) return true;
    float coord = direction == Direction::Row ? (e.x - bounds.x) : (e.y - bounds.y);
    const float prev = ratio_;
    setRatio((coord - thickness * 0.5f) / usable);
    return ratio_ != prev || hoverChanged;
}

void Splitter::onCancel() {
    dragging_ = false;
    overDivider_ = false;
    Widget::onCancel();
}

bool Splitter::stepKey(Key key) {
    const Key decKey = direction == Direction::Row ? Key::Left : Key::Up;
    const Key incKey = direction == Direction::Row ? Key::Right : Key::Down;
    if (key == decKey) {
        setRatio(ratio_ - 0.05f);
        return true;
    }
    if (key == incKey) {
        setRatio(firstCollapsible && ratio_ == 0.f ? 0.4f : ratio_ + 0.05f);
        return true;
    }
    if (key == Key::Home) {
        setRatio(firstCollapsible ? 0.f : 0.1f);
        return true;
    }
    if (key == Key::End) {
        setRatio(0.9f);
        return true;
    }
    return false;
}

bool Splitter::onKey(const KeyEvent& e, UiContext&) {
    return secondVisible && stepKey(e.key);
}

// --- ImageView ---

ImageView::ImageView(std::string name) : Widget(SemanticRole::Image, std::move(name)) {
}

void ImageView::setImage(std::string key, gfx::Image image) {
    key_ = std::move(key);
    image_ = std::move(image);
    Widget::value = key_;
}

void ImageView::clearImage() {
    key_.clear();
    image_.reset();
    Widget::value.clear();
}

SizeF ImageView::measure(float, float) {
    if (!image_ || image_->width == 0 || image_->height == 0) return sized({0.f, 0.f});
    return sized({float(image_->width), float(image_->height)});
}

void ImageView::paint(Painter& p, UiContext& c) {
    if (!image_ || bounds.empty() || image_->width == 0 || image_->height == 0) return;
    auto region = c.sprites.get(key_, *image_);
    if (!region) return;
    auto phys = c.physical(bounds);
    auto dst = imageDestPhysical(phys, image_->width, image_->height, scaleMode);
    bool rounded = cornerRadius > 0.f;
    if (rounded) p.pushClip(phys, gfx::CornerRadii::uniform(cornerRadius * c.scale));
    std::uint16_t flags = static_cast<std::uint16_t>(
        scaleMode == ScaleMode::PixelExact ? 0u : static_cast<unsigned>(gfx::Bilinear));
    p.drawSprite(dst, *region, {255, 255, 255, 255}, flags);
    if (rounded) p.popClip();
}

// --- ToastHost ---

ToastHost::ToastHost() : Widget(SemanticRole::Alert) {
}

ToastHost::~ToastHost() {
    auto* c = contextPtr();
    for (auto& entry : entries_) cancelEntry(entry, c);
}

void ToastHost::cancelEntry(Entry& entry, UiContext* c) {
    if (!c) return;
    if (entry.timerId && c->loop) c->loop->cancelTimer(entry.timerId);
    entry.timerId = 0;
    if (auto* anim = c->animator()) anim->cancel(entry.trackKey);
}

void ToastHost::syncValueString() {
    Widget::value.clear();
    for (auto it = entries_.rbegin(); it != entries_.rend(); ++it) {
        if (it->card.invoke([this](Widget& w) { Widget::value = w.accessibleName; })) return;
    }
}

void ToastHost::updateCardProgress(std::uint64_t id, float fraction) {
    for (auto& entry : entries_) {
        if (entry.id != id) continue;
        entry.progress = std::clamp(fraction, 0.f, 1.f);
        entry.card.invoke([prog = entry.progress](Widget& w) {
            if (auto* card = dynamic_cast<ToastCard*>(&w)) card->setProgress(prog);
        });
        if (!bounds.empty()) arrange(bounds);
        if (auto* c = contextPtr(); c && c->window) c->window->requestFrame();
        return;
    }
}

void ToastHost::activateEntry(Entry& entry, UiContext& c) {
    if (entry.started) return;
    entry.started = true;
    std::uint64_t id = entry.id;
    WeakRef<ToastHost> self(*this);
    if (entry.durationMs > 0 && c.loop) {
        entry.timerId = c.loop->addTimer(entry.durationMs, false, [self, id] {
            self.invoke([id](ToastHost& host) { host.dismiss(id); });
        });
    }
    auto* anim = c.animator();
    if (reducedMotion || c.reducedMotion || !anim) {
        entry.progress = 1.f;
        entry.card.invoke([](Widget& w) {
            if (auto* card = dynamic_cast<ToastCard*>(&w)) card->setProgress(1.f);
        });
        return;
    }
    anim->tween(
        WeakRef<Widget>(*this), entry.trackKey, 0.f, 1.f, kToastEntranceMs, Easing::CubicOut,
        [self, id](float v) { self.invoke([id, v](ToastHost& host) { host.updateCardProgress(id, v); }); },
        [self, id] { self.invoke([id](ToastHost& host) { host.updateCardProgress(id, 1.f); }); });
}

void ToastHost::syncPending(UiContext& c) {
    for (auto& entry : entries_) {
        if (!entry.started) activateEntry(entry, c);
    }
}

std::uint64_t ToastHost::show(std::string title, std::string body, int durationMs, ToastSeverity severity) {
    std::uint64_t id = ++nextId_;
    auto& card = emplace<ToastCard>(std::move(title), std::move(body), severity);
    card.semanticId = (semanticId.empty() ? std::string("toast") : semanticId) + "/" + std::to_string(id);
    entries_.push_back(Entry{id, WeakRef<Widget>(card), durationMs, 0, allocateTrackKey(), 0.f, false});
    if (auto* c = contextPtr()) {
        activateEntry(entries_.back(), *c);
        c->announce(card.accessibleName, card.value, severity != ToastSeverity::Error);
    }
    syncValueString();
    if (!bounds.empty()) arrange(bounds);
    return id;
}

bool ToastHost::dismiss(std::uint64_t id) {
    auto it = std::find_if(entries_.begin(), entries_.end(),
                           [id](const Entry& e) { return e.id == id; });
    if (it == entries_.end()) return false;
    Entry removed = *it;
    entries_.erase(it);
    cancelEntry(removed, contextPtr());
    removed.card.invoke([this](Widget& w) {
        if (w.parent() == this) take(w);
    });
    syncValueString();
    if (!bounds.empty()) arrange(bounds);
    if (auto* c = contextPtr(); c && c->window) c->window->requestFrame();
    return true;
}

void ToastHost::clear() {
    auto* c = contextPtr();
    auto pending = std::exchange(entries_, {});
    for (auto& entry : pending) {
        cancelEntry(entry, c);
        entry.card.invoke([this](Widget& w) {
            if (w.parent() == this) take(w);
        });
    }
    syncValueString();
}

float ToastHost::entranceProgress(std::uint64_t id) const noexcept {
    for (const auto& entry : entries_) {
        if (entry.id == id) return entry.progress;
    }
    return 0.f;
}

SizeF ToastHost::measure(float availW, float availH) {
    return sized({availW, availH});
}

void ToastHost::arrange(RectF box) {
    setBounds(box);
    if (auto* c = contextPtr()) syncPending(*c);
    float maxCardW = std::min(kToastMaxWidth, std::max(0.f, box.width - 2.f * kToastMargin));
    float y = box.bottom() - kToastMargin;
    for (auto it = entries_.rbegin(); it != entries_.rend(); ++it) {
        Widget* card = nullptr;
        it->card.invoke([&card](Widget& w) { card = &w; });
        if (!card || !card->visible) continue;
        auto sz = card->measureCached(maxCardW, box.height);
        float w = std::min(maxCardW, sz.width);
        float h = sz.height;
        y -= h;
        float slide = (1.f - it->progress) * kToastSlidePx;
        float x = std::max(box.x, box.right() - kToastMargin - w + slide);
        card->arrange({x, y, w, h});
        y -= kToastGap;
    }
}

Widget* ToastHost::hitTest(float x, float y) {
    if (!visible || !contains(clippedBounds, x, y)) return nullptr;
    for (auto it = children().rbegin(); it != children().rend(); ++it) {
        if (auto* hit = (*it)->hitTest(x, y)) return hit;
    }
    return nullptr;
}

} // namespace nuski::ui
