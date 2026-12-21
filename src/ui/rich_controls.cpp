// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/ui/rich_controls.h>
#include <nuski/ui/scroll_area.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <span>
#include <unordered_map>
#include <utility>

namespace nuski::ui {
namespace {

constexpr float kCodePadX = 4.f;
constexpr float kMinLinkTarget = 24.f;
constexpr float kSpinBtnWidth = 28.f;

// Keep trailing spaces with the word, just as the displayed span does.
std::vector<std::size_t> wordEnds(std::string_view paragraph) {
    std::vector<std::size_t> ends;
    for (std::size_t at = 0; at < paragraph.size();) {
        const auto space = paragraph.find(' ', at);
        at = std::min(paragraph.size(), paragraph.find_first_not_of(' ', space));
        ends.push_back(at);
    }
    return ends;
}

struct LineFit {
    std::size_t words;
    float width, textWidth;
};

// Probe progressively longer groups of whole words, then narrow the last
// interval. Measuring the group preserves kerning and charges padding once.
template<class Measure>
LineFit fitWords(std::size_t count, float available, Measure measure) {
    LineFit best = measure(1);
    if (best.width > available) return best;
    while (best.words < count) {
        auto trial = measure(std::min(count, best.words * 2));
        if (trial.width > available) {
            auto high = trial.words;
            while (best.words + 1 < high) {
                trial = measure(best.words + (high - best.words) / 2);
                if (trial.width > available) high = trial.words;
                else best = trial;
            }
            break;
        }
        best = trial;
    }
    return best;
}

std::string formatSpinValue(double value, int precision) {
    if (!std::isfinite(value)) return "0";
    int prec = std::clamp(precision, 0, 6);
    if (std::abs(value) < 1e-9) value = 0.0;
    char buf[64];
    int len = std::snprintf(buf, sizeof(buf), "%.*f", prec, value);
    if (len <= 0) return "0";
    std::string out(buf, static_cast<std::size_t>(std::min<int>(len, int(sizeof(buf) - 1))));
    return out == "-0" ? std::string("0") : out;
}

std::pair<Color, Color> badgeColors(const ThemeTokens& t, BadgeTone tone) noexcept {
    Color bg = t.surfaceSunken;
    Color fg = t.text;
    switch (tone) {
    case BadgeTone::Neutral:
        bg = t.surfaceSunken;
        fg = t.text;
        break;
    case BadgeTone::Accent:
        bg = t.accent;
        fg = t.onAccent;
        break;
    case BadgeTone::Success:
        bg = t.success;
        fg = t.onSuccess;
        break;
    case BadgeTone::Warning:
        bg = t.warning;
        fg = t.onWarning;
        break;
    case BadgeTone::Danger:
        bg = t.danger;
        fg = t.onDanger;
        break;
    }
    return {bg, ensureContrast(fg, bg, 4.5)};
}

Color resolveSpanColor(const ThemeTokens& t, const TextSpan& span, bool hotLink) noexcept {
    if (span.color) return *span.color;
    if (span.onClick) return hotLink ? t.linkHover : t.link;
    return t.text;
}

bool usesStyledFont(const UiContext& c, const TextSpan& span) {
    return span.bold || span.italic || (span.code && c.glyphs.monospaceFonts());
}

gfx::ShapedRun shapeSpan(const UiContext& c, std::string_view text, float size, const TextSpan& span) {
    gfx::TextShapeParams params;
    params.direction = c.baseDirection == LayoutDirection::Rtl ? gfx::BidiDirection::Rtl : gfx::BidiDirection::Auto;
    return gfx::TextLayout::shape(text, c.fontCollection(span.code), size, params, c.scale,
                                  span.bold ? 700 : 400, span.italic);
}

void drawStyledText(Painter& p, UiContext& c, RectF box, std::string_view text, Color color,
                    float size, const TextSpan& span) {
    if (!usesStyledFont(c, span)) {
        c.text(p, box, text, color, size, false, false);
        return;
    }
    auto phys = c.physical(box);
    if (phys.empty()) return;
    auto run = shapeSpan(c, text, size, span);
    auto m = c.fontCollection(span.code).primary().metrics();
    float px = size * c.scale;
    float ascentSum = m.units_per_em ? float(m.ascent + m.descent) * px / m.units_per_em : px * 0.7f;
    float baseline = phys.y + (phys.height + ascentSum) * 0.5f;
    p.pushClip(phys);
    c.glyphs.draw(p, run, phys.x, baseline, px, color, span.code);
    p.popClip();
}

struct SpinWheelState {
    WeakRef<Widget> ref;
    float accum{0.f};
};

std::unordered_map<NodeId, SpinWheelState>& spinWheelMap() {
    thread_local std::unordered_map<NodeId, SpinWheelState> map;
    return map;
}

void clearSpinWheel(NodeId id) {
    auto& map = spinWheelMap();
    map.erase(id);
    std::erase_if(map, [](const auto& kv) { return !kv.second.ref.alive(); });
}

float& spinWheelAccum(SpinBox& spin) {
    auto& map = spinWheelMap();
    std::erase_if(map, [](const auto& kv) { return !kv.second.ref.alive(); });
    auto& entry = map[spin.nodeId()];
    entry.ref = WeakRef<Widget>(spin);
    return entry.accum;
}

bool hasScrollableAncestor(const Widget& w, float dx, float dy) {
    for (auto* p = w.parent(); p; p = p->parent()) {
        auto* sa = dynamic_cast<const ScrollArea*>(p);
        if ((sa && sa->verticalPolicy != ScrollArea::ScrollPolicy::Never) ||
            p->canConsumeScroll(dx, dy)) {
            return true;
        }
    }
    return false;
}

class AccordionHeader final : public Button {
public:
    AccordionHeader(std::string title, bool expanded)
        : Button(std::move(title), ButtonVariant::Ghost) {
        centered = false;
        states.expanded = expanded;
        minSize = {48.f, 28.f};
        preferred.height = 34.f;
        rightMask_.setProvider("accordion/right",
                               [](unsigned px) { return icons::render(icons::chevronRight, px); });
        downMask_.setProvider("accordion/down",
                              [](unsigned px) { return icons::render(icons::chevronDown, px); });
    }

    void paint(Painter& p, UiContext& c) override {
        const auto& t = c.theme;
        Color bg = states.pressed ? t.surfacePressed : hovered ? t.surfaceHover : t.surfaceRaised;
        c.fill(p, bounds, bg, 6.f);
        c.outline(p, bounds, t.border, 6.f);
        RectF iconBox{bounds.x + 10.f, bounds.y + (bounds.height - 14.f) * 0.5f, 14.f, 14.f};
        auto& mask = states.expanded ? downMask_ : rightMask_;
        mask.draw(p, c, iconBox, t.text);
        RectF labelBox{bounds.x + 30.f, bounds.y, std::max(0.f, bounds.width - 38.f), bounds.height};
        textTruncated = c.text(p, labelBox, accessibleName, t.text, 14.f, false, true);
    }

private:
    IconMask rightMask_;
    IconMask downMask_;
};

} // namespace

// --- RichText ---

struct RichText::LayoutState {
    float maxWidth{0.f};
    float lineH{kMinLinkTarget};
    float lineSpacing{4.f};
    float cx{0.f};
    float cy{0.f};
    float maxLineW{0.f};
    std::size_t lines{0};

    void newline() noexcept {
        cx = 0.f;
        cy += lineH + lineSpacing;
        ++lines;
    }

    float available() const noexcept {
        return maxWidth > 0.f ? maxWidth - cx : std::numeric_limits<float>::infinity();
    }
};

RichText::RichText(std::vector<TextSpan> spans) : Widget(SemanticRole::RichText) {
    setSpans(std::move(spans));
}

void RichText::setSpans(std::vector<TextSpan> spans) {
    fragments_.clear(); // Fragment text views refer to the current spans.
    layoutKey_.reset();
    lineCount_ = 0;
    spans_ = std::move(spans);
    accessibleName.clear();
    for (const auto& s : spans_) accessibleName.append(s.text);
    hoveredSpan_ = kNone;
    pressedSpan_ = kNone;
    if (!bounds.empty()) layoutSpans(bounds.width);
}

float RichText::measurePiece(std::string_view text, const TextSpan& span) const {
    if (auto* c = contextPtr()) {
        if (usesStyledFont(*c, span)) return float(shapeSpan(*c, text, fontSize, span).width() / c->scale);
        return c->width(text, fontSize);
    }
    return textWidth(text, fontSize);
}

RichText::LayoutKey RichText::layoutKey(float maxWidth) const {
    const auto* c = contextPtr();
    return {maxWidth, fontSize, lineSpacing, c ? c->scale : 0.f,
            c ? c->fontCollection(false).revision() : 0,
            c ? c->fontCollection(true).revision() : 0,
            c && c->baseDirection == LayoutDirection::Rtl};
}

SizeF RichText::layoutSpans(float maxWidth) {
    const auto key = layoutKey(maxWidth);
    if (layoutKey_ == key) return layoutSize_;
    layoutKey_.reset();
    fragments_.clear();
    LayoutState st{maxWidth, std::max(kMinLinkTarget, fontSize + 8.f), lineSpacing};
    st.lines = spans_.empty() ? 0 : 1;
    for (std::size_t idx = 0; idx < spans_.size(); ++idx) {
        std::string_view rest = spans_[idx].text;
        while (!rest.empty()) {
            const auto end = rest.find('\n');
            layoutParagraph(idx, rest.substr(0, end), st);
            if (end == std::string_view::npos) break;
            rest.remove_prefix(end + 1);
            st.newline();
        }
    }
    lineCount_ = st.lines;
    layoutSize_ = {st.maxLineW, st.cy + st.lineH};
    layoutKey_ = key;
    return layoutSize_;
}

void RichText::layoutParagraph(std::size_t idx, std::string_view text, LayoutState& st) {
    const auto& span = spans_[idx];
    const float pad = span.code ? 2.f * kCodePadX : 0.f;
    const float minimum = span.onClick ? kMinLinkTarget : 0.f;
    const auto offsets = wordEnds(text);
    std::span<const std::size_t> ends = offsets;
    std::size_t start = 0;
    while (!ends.empty()) {
        auto measure = [&](std::size_t count) {
            const float w = measurePiece(text.substr(start, ends[count - 1] - start), span);
            return LineFit{count, std::max(minimum, w + pad), w};
        };
        const auto fit = st.maxWidth > 0 ? fitWords(ends.size(), st.available(), measure)
                                         : measure(ends.size());
        if (st.cx > 0 && fit.width > st.available()) {
            st.newline();
            if (!span.code && text[start] == ' ') {
                start = ends.front();
                ends = ends.subspan(1);
            }
            continue;
        }
        const auto end = ends[fit.words - 1];
        fragments_.push_back({idx, text.substr(start, end - start), {st.cx, st.cy, fit.width, st.lineH},
                              fit.textWidth});
        st.cx += fit.width;
        st.maxLineW = std::max(st.maxLineW, st.cx);
        start = end;
        ends = ends.subspan(fit.words);
        if (!ends.empty()) st.newline();
    }
}

RectF RichText::spanBounds(std::size_t spanIndex) const noexcept {
    for (const auto& f : fragments_) {
        if (f.spanIndex == spanIndex) {
            return {bounds.x + f.rect.x, bounds.y + f.rect.y, f.rect.width, f.rect.height};
        }
    }
    return {};
}

SizeF RichText::measure(float availW, float) {
    float wrapW = (availW > 0.f && std::isfinite(availW)) ? availW : 0.f;
    if (preferred.width > 0.f) wrapW = wrapW > 0.f ? std::min(wrapW, preferred.width) : preferred.width;
    return sized(layoutSpans(wrapW));
}

void RichText::arrange(RectF box) {
    setBounds(box);
    layoutSpans(box.width);
}

std::size_t RichText::linkAt(float x, float y) const noexcept {
    if (!contains(clippedBounds, x, y)) return kNone;
    for (const auto& f : fragments_) {
        if (f.spanIndex >= spans_.size() || !spans_[f.spanIndex].onClick) continue;
        RectF r{bounds.x + f.rect.x, bounds.y + f.rect.y, f.rect.width, f.rect.height};
        if (contains(r, x, y)) return f.spanIndex;
    }
    return kNone;
}

window::CursorShape RichText::cursorShape() const {
    if (!interactive()) return window::CursorShape::Default;
    return hovered && hoveredSpan_ != kNone ? window::CursorShape::Pointer : window::CursorShape::Default;
}

void RichText::paintFragment(Painter& p, UiContext& c, const Fragment& frag) const {
    const auto& span = spans_[frag.spanIndex];
    const auto& t = c.theme;
    RectF r{bounds.x + frag.rect.x, bounds.y + frag.rect.y, frag.rect.width, frag.rect.height};
    if (span.code) {
        c.fill(p, r, t.surfaceSunken, 4.f);
        c.outline(p, r, t.border, 4.f);
    }
    bool hotLink = hovered && hoveredSpan_ == frag.spanIndex && static_cast<bool>(span.onClick);
    Color fg = resolveSpanColor(t, span, hotLink);
    RectF textBox = span.code ? inset(r, kCodePadX, 0.f) : r;
    drawStyledText(p, c, textBox, frag.text, fg, fontSize, span);
    if (span.underline || span.onClick) {
        float ulW = std::min(textBox.width, frag.textWidth);
        c.fill(p, {textBox.x, r.bottom() - 2.f, std::max(0.f, ulW), 1.f}, fg);
    }
}

void RichText::paint(Painter& p, UiContext& c) {
    layoutSpans(bounds.width);
    for (const auto& frag : fragments_) paintFragment(p, c, frag);
}

bool RichText::onMove(const PointerMoveEvent& e, UiContext&) {
    auto prev = std::exchange(hoveredSpan_, linkAt(e.x, e.y));
    return prev != hoveredSpan_;
}

bool RichText::onPointer(const PointerButtonEvent& e, UiContext&) {
    if (e.button != MouseButton::Left) return false;
    std::size_t hit = linkAt(e.x, e.y);
    if (e.pressed) {
        pressedSpan_ = hit;
        states.pressed = hit != kNone;
        return hit != kNone;
    }
    std::size_t pressed = std::exchange(pressedSpan_, kNone);
    states.pressed = false;
    if (pressed != kNone && pressed == hit && pressed < spans_.size() && spans_[pressed].onClick) {
        auto cb = spans_[pressed].onClick;
        cb();
        return true;
    }
    return pressed != kNone;
}

void RichText::onCancel() {
    hoveredSpan_ = kNone;
    pressedSpan_ = kNone;
    Widget::onCancel();
}

// --- SpinBox ---

SpinBox::SpinBox(double minVal, double maxVal, double initial, double stepVal, int prec)
    : Widget(SemanticRole::SpinBox), min(minVal), max(std::max(minVal, maxVal)),
      step(stepVal > 0.0 && std::isfinite(stepVal) ? stepVal : 1.0), precision(std::clamp(prec, 0, 6)) {
    states.focusable = true;
    minSize = {80.f, 32.f};
    minusMask_.setProvider("spinbox/minus", [](unsigned px) { return icons::render(icons::minus, px); });
    plusMask_.setProvider("spinbox/plus", [](unsigned px) { return icons::render(icons::plus, px); });
    value_ = clampValue(initial);
    syncValueString();
}

double SpinBox::clampValue(double v) const noexcept {
    double lo = min;
    double hi = std::max(min, max);
    if (!std::isfinite(v)) return lo;
    return std::clamp(v, lo, hi);
}

void SpinBox::syncValueString() {
    Widget::value = formatSpinValue(value_, precision);
}

void SpinBox::setValue(double v) {
    double next = clampValue(v);
    if (next == value_) return;
    value_ = next;
    syncValueString();
    valueChanged.emit(value_);
}

void SpinBox::setRange(double minVal, double maxVal) {
    min = minVal;
    max = std::max(minVal, maxVal);
    double next = clampValue(value_);
    bool changed = next != value_;
    value_ = next;
    syncValueString();
    if (changed) valueChanged.emit(value_);
}

void SpinBox::stepBy(int steps) {
    if (steps == 0) return;
    double delta = (step > 0.0 && std::isfinite(step) ? step : 1.0) * double(steps);
    setValue(value_ + delta);
}

RectF SpinBox::decrementBounds() const noexcept {
    float availW = std::isfinite(bounds.width) && bounds.width > 0.f ? bounds.width : 0.f;
    float availH = std::isfinite(bounds.height) && bounds.height > 0.f ? bounds.height : 0.f;
    float btnH = std::min(availH, std::max(24.f, availH - 4.f));
    float btnW = std::min(availW * 0.5f, std::min(kSpinBtnWidth, std::max(24.f, availW * 0.25f)));
    float padX = std::min(2.f, std::max(0.f, (availW - 2.f * btnW) * 0.5f));
    return {bounds.x + padX, bounds.y + (availH - btnH) * 0.5f, btnW, btnH};
}

RectF SpinBox::incrementBounds() const noexcept {
    float availW = std::isfinite(bounds.width) && bounds.width > 0.f ? bounds.width : 0.f;
    float availH = std::isfinite(bounds.height) && bounds.height > 0.f ? bounds.height : 0.f;
    float btnH = std::min(availH, std::max(24.f, availH - 4.f));
    float btnW = std::min(availW * 0.5f, std::min(kSpinBtnWidth, std::max(24.f, availW * 0.25f)));
    float padX = std::min(2.f, std::max(0.f, (availW - 2.f * btnW) * 0.5f));
    return {bounds.x + availW - btnW - padX, bounds.y + (availH - btnH) * 0.5f, btnW, btnH};
}

SpinBox::Part SpinBox::partAt(float x, float y) const noexcept {
    if (!contains(clippedBounds, x, y)) return Part::None;
    if (contains(decrementBounds(), x, y)) return Part::Decrement;
    if (contains(incrementBounds(), x, y)) return Part::Increment;
    return Part::None;
}

SizeF SpinBox::measure(float, float) {
    return sized({132.f, 32.f});
}

window::CursorShape SpinBox::cursorShape() const {
    if (!interactive()) return window::CursorShape::Default;
    return hovered && hoveredPart_ != Part::None ? window::CursorShape::Pointer
                                                 : window::CursorShape::Default;
}

void SpinBox::paintButton(Painter& p, UiContext& c, RectF box, Part part, IconMask& mask,
                          bool enabled) {
    const auto& t = c.theme;
    bool hot = enabled && hovered && hoveredPart_ == part;
    bool pressed = enabled && pressedPart_ == part;
    Color bg = pressed ? t.surfacePressed : hot ? t.surfaceHover : t.surfaceRaised;
    c.fill(p, box, bg, 4.f);
    c.outline(p, box, t.border, 4.f);
    Color fg = enabled ? t.text : t.textDisabled;
    mask.draw(p, c, inset(box, 6.f, 6.f), fg);
}

void SpinBox::paint(Painter& p, UiContext& c) {
    const auto& t = c.theme;
    c.fill(p, bounds, t.surfaceSunken, 5.f);
    c.outline(p, bounds, hovered ? t.borderStrong : t.border, 5.f);
    RectF dec = decrementBounds();
    RectF inc = incrementBounds();
    paintButton(p, c, dec, Part::Decrement, minusMask_, states.enabled && value_ > min);
    paintButton(p, c, inc, Part::Increment, plusMask_, states.enabled && value_ < max);
    RectF valBox{dec.right() + 4.f, bounds.y, std::max(0.f, inc.x - dec.right() - 8.f), bounds.height};
    textTruncated = c.text(p, valBox, Widget::value, states.enabled ? t.text : t.textDisabled, 14.f, true);
}

bool SpinBox::onPointer(const PointerButtonEvent& e, UiContext&) {
    if (e.button != MouseButton::Left) return false;
    Part hit = partAt(e.x, e.y);
    if (e.pressed) {
        pressedPart_ = hit;
        states.pressed = hit != Part::None;
        return true;
    }
    Part wasPressed = std::exchange(pressedPart_, Part::None);
    states.pressed = false;
    if (wasPressed == Part::Decrement && hit == Part::Decrement) stepBy(-1);
    else if (wasPressed == Part::Increment && hit == Part::Increment) stepBy(1);
    return true;
}

bool SpinBox::onMove(const PointerMoveEvent& e, UiContext&) {
    auto prev = std::exchange(hoveredPart_, partAt(e.x, e.y));
    return prev != hoveredPart_;
}

bool SpinBox::canConsumeScroll(float dx, float dy) const {
    if (!std::isfinite(dy) || dy == 0.f) return false;
    if (!states.focused && hasScrollableAncestor(*this, dx, dy)) return false;
    if (dy < 0.f) return value_ < max;
    return value_ > min;
}

bool SpinBox::onScroll(const ScrollEvent& e, UiContext&) {
    if (!std::isfinite(e.deltaY) || e.deltaY == 0.f) return false;
    if (!canConsumeScroll(e.deltaX, e.deltaY)) {
        clearSpinWheel(nodeId());
        return false;
    }
    constexpr float kWheelThreshold = 12.f;
    float& accum = spinWheelAccum(*this);
    if (accum * e.deltaY < 0.f) accum = 0.f;
    accum += e.deltaY;
    const int steps = static_cast<int>(-accum / kWheelThreshold);
    if (steps == 0) return true;
    accum += float(steps) * kWheelThreshold;
    stepBy(steps);
    return true;
}

bool SpinBox::onKey(const KeyEvent& e, UiContext&) {
    if (e.key == Key::Up) { stepBy(1); return true; }
    if (e.key == Key::Down) { stepBy(-1); return true; }
    if (e.key == Key::PageUp) { stepBy(10); return true; }
    if (e.key == Key::PageDown) { stepBy(-10); return true; }
    if (e.key == Key::Home) { setValue(min); return true; }
    if (e.key == Key::End) { setValue(max); return true; }
    return false;
}

void SpinBox::onCancel() {
    clearSpinWheel(nodeId());
    hoveredPart_ = Part::None;
    pressedPart_ = Part::None;
    Widget::onCancel();
}

// --- Badge ---

Badge::Badge(std::string text, BadgeTone toneVal)
    : Widget(SemanticRole::Label, std::move(text)), tone(toneVal) {
}

void Badge::setText(std::string text) {
    accessibleName = std::move(text);
}

SizeF Badge::measure(float, float) {
    return sized({textWidth(accessibleName, 12.f) + 18.f, 24.f});
}

void Badge::paint(Painter& p, UiContext& c) {
    auto [bg, fg] = badgeColors(c.theme, tone);
    float r = bounds.height * 0.5f;
    c.fill(p, bounds, bg, r);
    if (tone == BadgeTone::Neutral) c.outline(p, bounds, c.theme.border, r);
    textTruncated = c.text(p, inset(bounds, 7.f, 0.f), accessibleName, fg, 12.f, true);
}

// --- Breadcrumb ---

Breadcrumb::Breadcrumb() : FlexBox(Direction::Row, 2.f, 0.f) {
    role = SemanticRole::Breadcrumb;
    align = Align::Center;
}

void Breadcrumb::setItems(std::vector<std::string> items) {
    if (auto* c = contextPtr()) {
        while (!children().empty()) c->retireLater(take(*children().back()));
    } else {
        while (!children().empty()) take(*children().back());
    }
    items_ = std::move(items);
    std::string prefix = semanticId.empty() ? std::string("breadcrumb") : semanticId;
    for (std::size_t i = 0; i < items_.size(); ++i) {
        if (i > 0) {
            auto& sep = emplace<Label>("/", 13.f, true);
            sep.semanticId = prefix + "/sep_" + std::to_string(i);
            sep.flexShrink = 0;
        }
        auto& btn = emplace<Button>(items_[i], ButtonVariant::Ghost);
        btn.semanticId = prefix + "/item_" + std::to_string(i);
        btn.minSize = {24.f, 24.f};
        btn.preferred.height = 28.f;
        btn.flexShrink = 0;
        btn.keep(btn.clicked.connect(WeakRef<Breadcrumb>(*this),
                                     [i](Breadcrumb& b) { b.itemClicked.emit(i); }));
    }
    Widget::value = items_.empty() ? std::string{} : items_.back();
}

// --- Accordion ---

Accordion::Accordion() : FlexBox(Direction::Column, 6.f, 0.f) {
    role = SemanticRole::Panel;
}

Button& Accordion::addSection(std::string title, std::unique_ptr<Widget> content, bool expanded) {
    std::size_t idx = sections_.size();
    std::string prefix = semanticId.empty() ? std::string("accordion") : semanticId;
    auto& hdr = emplace<AccordionHeader>(std::move(title), expanded);
    hdr.semanticId = prefix + "/section_" + std::to_string(idx);
    hdr.keep(hdr.clicked.connect(WeakRef<Accordion>(*this),
                                 [idx](Accordion& acc) { acc.toggleSection(idx); }));
    WeakRef<Widget> contentRef;
    if (content) {
        content->visible = expanded;
        Widget& added = add(std::move(content));
        contentRef = WeakRef<Widget>(added);
    }
    sections_.push_back(Section{WeakRef<Button>(hdr), contentRef, expanded});
    return hdr;
}

bool Accordion::isExpanded(std::size_t index) const noexcept {
    return index < sections_.size() && sections_[index].expanded;
}

void Accordion::setExpanded(std::size_t index, bool expanded) {
    if (index >= sections_.size() || sections_[index].expanded == expanded) return;
    auto& sec = sections_[index];
    sec.expanded = expanded;
    sec.header.invoke([expanded](Button& hdr) { hdr.states.expanded = expanded; });
    sec.content.invoke([expanded](Widget& content) { content.visible = expanded; });
    sectionToggled.emit(index, expanded);
}

void Accordion::toggleSection(std::size_t index) {
    if (index >= sections_.size()) return;
    setExpanded(index, !sections_[index].expanded);
}

} // namespace nuski::ui
