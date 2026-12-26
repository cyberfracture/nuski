// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/ui/desktop_controls.h>
#include <nuski/ui/rich_controls.h>
#include <nuski/ui/text_controls.h>
#include <nuski/ui/virtual_list.h>

#include "chrome.h"
#include <nuski/core/task_scope.h>
#include <array>
#include <atomic>

namespace nuski::ui {
namespace {
NodeId allocateId(std::atomic<NodeId>& next, NodeId limit) {
    auto id = next.load(std::memory_order_relaxed);
    do {
        if (id >= limit) throw std::overflow_error("Semantic IDs exhausted");
    } while (!next.compare_exchange_weak(id, id + 1, std::memory_order_relaxed));
    return id;
}

std::atomic<NodeId> nextNode{1}, nextOwner{1};

struct ScopedDirection {
    UiContext* context;
    LayoutDirection previous;
    ScopedDirection(UiContext* c, LayoutDirection direction)
        : context(c), previous(c ? std::exchange(c->baseDirection, direction) : direction) {}
    ~ScopedDirection() {
        if (context) context->baseDirection = previous;
    }
};

float clampSize(float value, float low, float high) {
    float lo = low > 0.f ? low : 0.f;
    float hi = high >= lo ? high : lo;
    return std::min(hi, std::max(lo, value));
}
} // namespace

bool contains(RectF b, float x, float y) {
    return x >= b.x && y >= b.y && x < b.right() && y < b.bottom();
}

RectF inset(RectF b, float x, float y) {
    return {b.x + x, b.y + y, std::max(0.f, b.width - 2 * x), std::max(0.f, b.height - 2 * y)};
}

std::uint32_t semanticHash(std::string_view id) {
    std::uint32_t h = 2166136261u;
    for (unsigned char c : id)
        h = (h ^ c) * 16777619u;
    return id.empty() ? 0 : h;
}

Widget::Widget(SemanticRole role, std::string name)
    : accessibleName(std::move(name)), role(role), nodeId_(allocateId(nextNode, kVirtualNodeBit)) {
}
void Widget::requestFrame() const {
    if (auto* ctx = contextPtr(); ctx && ctx->window) ctx->window->requestFrame();
}

TaskScope& Widget::tasks() {
    if (!tasks_) tasks_ = std::make_unique<TaskScope>();
    return *tasks_;
}

Widget::~Widget() {
    detachLifetime();
    if (tasks_) tasks_->close();
}

std::uint32_t Widget::virtualOwnerSlot() const {
    if (!ownerSlot_) ownerSlot_ = static_cast<std::uint32_t>(allocateId(nextOwner, 1ull << 31));
    return ownerSlot_;
}

LayoutDirection Widget::resolvedDirection() const noexcept {
    for (auto* w = this; w; w = w->parent_)
        if (w->layoutDirection != LayoutDirection::Inherit) return w->layoutDirection;
    auto* c = contextPtr();
    return c && c->baseDirection == LayoutDirection::Rtl ? LayoutDirection::Rtl : LayoutDirection::Ltr;
}

std::uint32_t Widget::semanticActions() const {
    auto mask = focusable() ? actionBit(SemanticAction::Focus) : 0u;
    if (dynamic_cast<const Slider*>(this) || dynamic_cast<const SpinBox*>(this))
        mask |= actionBit(SemanticAction::Increment) | actionBit(SemanticAction::Decrement) |
                actionBit(SemanticAction::SetValue);
    if (auto* edit = dynamic_cast<const LineEdit*>(this)) {
        mask |= actionBit(SemanticAction::SetTextSelection);
        if (!edit->readOnly) mask |= actionBit(SemanticAction::SetValue);
    }
    return mask;
}

std::optional<A11yRangeValue> Widget::semanticRange() const {
    if (auto* s = dynamic_cast<const Slider*>(this)) {
        double step = s->step > 0 ? s->step : (s->max - s->min) * 0.05;
        return A11yRangeValue{s->value(), s->min, s->max, step};
    }
    if (auto* s = dynamic_cast<const SpinBox*>(this))
        return A11yRangeValue{s->value(), s->min, s->max, s->step};
    if (auto* p = dynamic_cast<const ProgressBar*>(this); p && !p->indeterminate())
        return A11yRangeValue{p->progress(), 0, 1, 0};
    return std::nullopt;
}

std::optional<A11yTextInfo> Widget::semanticTextInfo() const {
    auto* edit = dynamic_cast<const LineEdit*>(this);
    if (!edit) return std::nullopt;
    return A11yTextInfo{edit->cursor(), edit->anchor(), value.size(), edit->passwordMode,
                        edit->readOnly, role == SemanticRole::TextArea};
}

bool Widget::isPasswordProtected() const {
    auto* edit = dynamic_cast<const LineEdit*>(this);
    return edit && edit->passwordMode;
}

WeakRef<UiContext> Widget::context() const {
    auto* c = contextPtr();
    return c ? WeakRef<UiContext>(*c) : WeakRef<UiContext>{};
}

void Widget::bind(std::shared_ptr<UiContext*> contextCell) {
    if (contextCell_ == contextCell) return;
    contextCell_ = std::move(contextCell);
    measureEpoch_ = 0;
    ++structureVersion_;
    for (auto& child : children_)
        child->bind(contextCell_);
}

Widget& Widget::add(std::unique_ptr<Widget> child) {
    if (!child) throw std::invalid_argument("null widget");
    child->parent_ = this;
    child->bind(contextCell_);
    children_.push_back(std::move(child));
    ++structureVersion_;
    return *children_.back();
}

std::unique_ptr<Widget> Widget::take(Widget& child) {
    auto it = std::find_if(children_.begin(), children_.end(), [&](auto& w) { return w.get() == &child; });
    if (it == children_.end()) return {};
    auto result = std::move(*it);
    children_.erase(it);
    ++structureVersion_;
    result->parent_ = nullptr;
    result->bind({});
    // End the old input session even if the application immediately adopts
    // this subtree again. A later blur must not reach its new editor owner.
    if (auto* ctx = contextPtr()) ctx->releaseTextFocus(*result);
    return result;
}

Widget* Widget::find(std::string_view id) {
    if (semanticId == id) return this;
    for (auto& child : children_)
        if (auto* found = child->find(id)) return found;
    return nullptr;
}

bool Widget::within(const Widget& ancestor) const {
    for (auto w = this; w; w = w->parent_)
        if (w == &ancestor) return true;
    return false;
}

bool Widget::interactive() const {
    for (auto w = this; w; w = w->parent_)
        if (!w->visible || !w->states.enabled) return false;
    return true;
}

bool Widget::compactDesktop() const noexcept {
    const auto* c = contextPtr();
    return c && c->compactDesktop();
}

bool Widget::compactMetrics() const noexcept {
    const auto* c = contextPtr();
    return c && c->compactMetrics();
}

float Widget::textWidth(std::string_view text, float size) const {
    if (auto* c = contextPtr()) return c->width(text, size);
    return text.size() * size * 0.6f;
}

SizeF Widget::sized(SizeF s) const {
    if (preferred.width > 0) s.width = preferred.width;
    if (preferred.height > 0) s.height = preferred.height;
    return {clampSize(s.width, minSize.width, maxSize.width),
            clampSize(s.height, minSize.height, maxSize.height)};
}

SizeF Widget::measureCached(float w, float h) {
    auto* c = contextPtr();
    std::uint64_t epoch = c ? c->layoutEpoch() : 0;
    if (epoch && epoch == measureEpoch_ && measureW_ == w && measureH_ == h) {
        return measureResult_;
    }
    ScopedDirection direction(c, resolvedDirection());
    measureResult_ = measure(w, h);
    measureEpoch_ = epoch;
    measureW_ = w;
    measureH_ = h;
    return measureResult_;
}

SizeF Widget::measure(float w, float h) {
    SizeF s{};
    for (auto& child : children_) {
        if (!child->visible) continue;
        auto size = child->measureCached(w, h);
        s.width = std::max(s.width, size.width);
        s.height = std::max(s.height, size.height);
    }
    return sized(s);
}

void Widget::setBounds(RectF b) {
    bounds = b;
    clippedBounds = parent_ ? b.intersected(parent_->clippedBounds) : b;
}

void Widget::arrange(RectF b) {
    setBounds(b);
    for (auto& child : children_)
        if (child->visible) child->arrange(b);
}

Widget* Widget::hitTest(float x, float y) {
    if (!visible || !contains(clippedBounds, x, y)) return nullptr;
    for (auto it = children_.rbegin(); it != children_.rend(); ++it)
        if (auto* hit = (*it)->hitTest(x, y)) return hit;
    return this;
}

void Widget::paintChildren(Painter& p, UiContext& c) {
    for (auto& child : children_)
        child->paintTree(p, c);
}

Color Widget::focusRingColor(const UiContext& c) const {
    const auto& t = c.theme;
    return ensureContrastOnAll(t.focusRing, std::array{t.surface, t.window, t.surfaceRaised,
                                                       t.surfaceHover, t.surfacePressed}, 3.0);
}

bool Widget::showFocusRing(const UiContext& c) const {
    return c.focusVisible();
}

bool Widget::shouldPaintFocusRing(const UiContext& c) const {
    if (!states.focused) return false;
    return focusVisual == FocusVisual::Always || (focusVisual == FocusVisual::Auto && showFocusRing(c));
}

std::uint32_t Widget::SemanticId::drawTag() const {
    auto* ctx = owner_ ? owner_->contextPtr() : nullptr;
    if (ctx) {
        auto it = ctx->frameKeys_.find(owner_->nodeId());
        if (it != ctx->frameKeys_.end() && ctx->frameSemanticId(it->second)->semanticId == *this)
            return it->second;
    }
    return ui::semanticHash(*this);
}

std::uint32_t Widget::semanticHash(std::string_view id) const {
    auto* list = dynamic_cast<const VirtualList*>(this);
    auto* c = contextPtr();
    if (!list || !c || c->nextVirtualRow_ >= list->items().size()) return ui::semanticHash(id);
    // VirtualList::drawItem calls this once per visible row, in model order.
    const auto row = c->nextVirtualRow_;
    const auto& key = list->items()[row].key;
    if (id.size() != semanticId.size() + 1 + key.size() || !id.ends_with(key))
        return ui::semanticHash(id);
    ++c->nextVirtualRow_;
    if (row > UINT32_MAX) throw std::overflow_error("Virtual row ID exhausted");
    return c->registerFrameId(makeVirtualNodeId(virtualOwnerSlot(), static_cast<std::uint32_t>(row)), id);
}

void Widget::paintTree(Painter& p, UiContext& c) {
    if (c.retaining_) return c.paintRetained(*this, p);
    if (c.mixing_ && c.paintMixedLeaf(*this, p)) return;
    paintContents(p, c);
}

void Widget::paintContents(Painter& p, UiContext& c) {
    if (!visible || clippedBounds.empty()) return;
    p.pushClip(c.physical(clippedBounds));
    ScopedDirection direction(&c, resolvedDirection());
    const auto sid = c.registerFrameId(nodeId(), semanticId);
    p.setSemanticId(sid);
    textTruncated = false;
    auto* button = dynamic_cast<Button*>(this);
    if (button) button->paintedRadius_.reset();
    if (auto* list = dynamic_cast<const VirtualList*>(this)) {
        const auto previous = std::exchange(c.nextVirtualRow_, list->visibleRange().first);
        paint(p, c);
        c.nextVirtualRow_ = previous;
    } else {
        paint(p, c);
    }
    paintChildren(p, c);
    p.setSemanticId(sid);
    paintForeground(p, c);
    if (shouldPaintFocusRing(c))
        chrome::focusRing(p, c, *this, focusRingColor(c), button ? button->paintedRadius_ : std::nullopt);
    p.popClip();
}
} // namespace nuski::ui
