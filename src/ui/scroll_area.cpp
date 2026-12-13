#include <nuski/ui/scroll_area.h>

namespace nuski::ui {
ScrollArea::ScrollArea() : Widget(SemanticRole::ScrollArea) {
}

float ScrollArea::contentHeight(float width, float height) {
    if (children().empty() || !children().front()->visible) return 0;
    return children().front()->measureCached(width, height).height;
}

SizeF ScrollArea::measure(float w, float h) {
    return sized({w, std::min(h, contentHeight(w, h))});
}

void ScrollArea::arrange(RectF b) {
    setBounds(b);
    extent_ = contentHeight(b.width, b.height);
    if (!overlayScrollbar && extent_ > b.height)
        extent_ = contentHeight(std::max(0.f, b.width - gutter), b.height);
    offset_ = std::clamp(offset_, 0.f, maximum());
    placeContent();
}

void ScrollArea::placeContent() {
    if (children().empty()) return;
    float reserve = (!overlayScrollbar && maximum() > 0) ? gutter : 0.f;
    children().front()->arrange({bounds.x, bounds.y - offset_, std::max(0.f, bounds.width - reserve), extent_});
}

bool ScrollArea::scrollTo(float target) {
    if (!std::isfinite(target)) return false;
    float next = std::clamp(target, 0.f, maximum());
    if (next == offset_) return false;
    offset_ = next;
    placeContent();
    return true;
}

RectF ScrollArea::handle() const {
    if (maximum() <= 0) return {};
    float h = bounds.height;
    float length = std::min(h, std::max(20.f, h * h / extent_));
    float top = bounds.y + (h - length) * offset_ / maximum();
    return {bounds.right() - gutter + 2, top, gutter - 4, length};
}

Widget* ScrollArea::hitTest(float x, float y) {
    if (visible && contains(clippedBounds, x, y) && contains(handle(), x, y)) return this;
    return Widget::hitTest(x, y);
}

bool ScrollArea::onScroll(const ScrollEvent& e, UiContext&) {
    return scrollTo(offset_ + e.deltaY);
}

bool ScrollArea::onPointer(const PointerButtonEvent& e, UiContext&) {
    if (e.button != MouseButton::Left) return false;
    if (!e.pressed) return std::exchange(tracking_, false);
    auto thumb = handle();
    if (!contains(thumb, e.x, e.y)) return false;
    grab_ = e.y - thumb.y;
    tracking_ = true;
    return true;
}

bool ScrollArea::onMove(const PointerMoveEvent& e, UiContext&) {
    if (!tracking_) return false;
    float travel = bounds.height - handle().height;
    if (travel > 0) scrollTo((e.y - bounds.y - grab_) * maximum() / travel);
    return true;
}

void ScrollArea::onCancel() {
    tracking_ = false;
    Widget::onCancel();
}

void ScrollArea::paintForeground(Painter& p, UiContext& c) {
    if (maximum() <= 0) return;
    if (overlayScrollbar && !tracking_ && (!c.hovered() || !c.hovered()->within(*this))) return;
    c.fill(p, handle(), tracking_ ? c.theme.accent : c.theme.scrollbar, 3);
}
} // namespace nuski::ui
