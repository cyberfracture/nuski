#include <nuski/ui/scroll_area.h>

namespace nuski::ui {
namespace {
bool policyShowsBar(ScrollArea::ScrollPolicy policy, float extent, float viewport) {
    if (policy == ScrollArea::ScrollPolicy::Never) return false;
    if (policy == ScrollArea::ScrollPolicy::Always) return true;
    return extent > viewport;
}

bool axisHasRoom(float delta, float offset, float maxOffset) {
    if (delta > 0.f) return offset < maxOffset;
    if (delta < 0.f) return offset > 0.f;
    return false;
}
} // namespace

ScrollArea::ScrollArea() : Widget(SemanticRole::ScrollArea) {
}

float ScrollArea::contentHeight(float width, float height) {
    if (children().empty() || !children().front()->visible) return 0;
    return children().front()->measureCached(width, height).height;
}

float ScrollArea::contentWidth(float width, float height) {
    if (children().empty() || !children().front()->visible) return 0;
    return children().front()->measureCached(width, height).width;
}

float ScrollArea::viewportWidth() const {
    return std::max(0.f, bounds.width - reserveV_);
}

float ScrollArea::viewportHeight() const {
    return std::max(0.f, bounds.height - reserveH_);
}

float ScrollArea::maximum() const {
    if (verticalPolicy == ScrollPolicy::Never) return 0.f;
    return std::max(0.f, extent_ - viewportHeight());
}

float ScrollArea::maximumX() const {
    if (horizontalPolicy == ScrollPolicy::Never) return 0.f;
    return std::max(0.f, extentX_ - viewportWidth());
}

float ScrollArea::trackHeight() const {
    return std::max(0.f, bounds.height - (maximumX() > 0.f ? gutter : 0.f));
}

float ScrollArea::trackWidth() const {
    return std::max(0.f, bounds.width - (maximum() > 0.f ? gutter : 0.f));
}

SizeF ScrollArea::measure(float w, float h) {
    return sized({w, std::min(h, contentHeight(w, h))});
}

void ScrollArea::measureExtents(float width, float height) {
    extent_ = verticalPolicy == ScrollPolicy::Never ? 0.f : contentHeight(width, height);
    extentX_ = horizontalPolicy == ScrollPolicy::Never ? 0.f : contentWidth(width, height);
}

void ScrollArea::arrange(RectF b) {
    setBounds(b);
    reserveV_ = 0.f;
    reserveH_ = 0.f;
    measureExtents(b.width, b.height);
    if (!overlayScrollbar) {
        for (int pass = 0; pass < 2; ++pass) {
            bool needV = policyShowsBar(verticalPolicy, extent_, viewportHeight());
            bool needH = policyShowsBar(horizontalPolicy, extentX_, viewportWidth());
            float nextV = needV ? gutter : 0.f;
            float nextH = needH ? gutter : 0.f;
            if (nextV == reserveV_ && nextH == reserveH_) break;
            reserveV_ = std::max(reserveV_, nextV);
            reserveH_ = std::max(reserveH_, nextH);
            measureExtents(viewportWidth(), viewportHeight());
        }
    }
    offset_ = std::clamp(offset_, 0.f, maximum());
    offsetX_ = std::clamp(offsetX_, 0.f, maximumX());
    placeContent();
}

void ScrollArea::placeContent() {
    if (children().empty()) return;
    float w = horizontalPolicy == ScrollPolicy::Never ? viewportWidth() : std::max(viewportWidth(), extentX_);
    float h = verticalPolicy == ScrollPolicy::Never ? viewportHeight() : extent_;
    children().front()->arrange({bounds.x - offsetX_, bounds.y - offset_, w, h});
}

bool ScrollArea::scrollTo(float target) {
    if (!std::isfinite(target)) return false;
    float next = std::clamp(target, 0.f, maximum());
    if (next == offset_) return false;
    offset_ = next;
    placeContent();
    return true;
}

bool ScrollArea::scrollToX(float target) {
    if (!std::isfinite(target)) return false;
    float next = std::clamp(target, 0.f, maximumX());
    if (next == offsetX_) return false;
    offsetX_ = next;
    placeContent();
    return true;
}

RectF ScrollArea::handle() const {
    if (maximum() <= 0) return {};
    float h = trackHeight();
    float length = std::min(h, std::max(20.f, h * h / extent_));
    float top = bounds.y + (h - length) * offset_ / maximum();
    return {bounds.right() - gutter + 2, top, gutter - 4, length};
}

RectF ScrollArea::handleX() const {
    if (maximumX() <= 0) return {};
    float w = trackWidth();
    float length = std::min(w, std::max(20.f, w * w / extentX_));
    float left = bounds.x + (w - length) * offsetX_ / maximumX();
    return {left, bounds.bottom() - gutter + 2, length, gutter - 4};
}

Widget* ScrollArea::hitTest(float x, float y) {
    if (visible && contains(clippedBounds, x, y) && (contains(handle(), x, y) || contains(handleX(), x, y)))
        return this;
    return Widget::hitTest(x, y);
}

bool ScrollArea::canConsumeScroll(float dx, float dy) const {
    return axisHasRoom(dx, offsetX_, maximumX()) || axisHasRoom(dy, offset_, maximum());
}

bool ScrollArea::onScroll(const ScrollEvent& e, UiContext&) {
    float dx = e.deltaX;
    float dy = e.deltaY;
    if ((e.mods & window::ModShift) && dx == 0.f && dy != 0.f && maximumX() > 0.f) {
        dx = dy;
        dy = 0.f;
    }
    bool moved = false;
    if (dx != 0.f) moved |= scrollToX(offsetX_ + dx);
    if (dy != 0.f) moved |= scrollTo(offset_ + dy);
    return moved;
}

bool ScrollArea::onKey(const KeyEvent& e, UiContext&) {
    float page = std::max(1.f, viewportHeight());
    switch (e.key) {
    case Key::PageUp:
        return scrollTo(offset_ - page);
    case Key::PageDown:
        return scrollTo(offset_ + page);
    case Key::Home:
        return scrollTo(0.f);
    case Key::End:
        return scrollTo(maximum());
    default:
        return false;
    }
}

bool ScrollArea::onPointer(const PointerButtonEvent& e, UiContext&) {
    if (e.button != MouseButton::Left) return false;
    if (!e.pressed) return std::exchange(tracking_, false) | std::exchange(trackingX_, false);
    if (auto thumb = handle(); contains(thumb, e.x, e.y)) {
        grab_ = e.y - thumb.y;
        tracking_ = true;
        return true;
    }
    if (auto thumbX = handleX(); contains(thumbX, e.x, e.y)) {
        grabX_ = e.x - thumbX.x;
        trackingX_ = true;
        return true;
    }
    return false;
}

bool ScrollArea::onMove(const PointerMoveEvent& e, UiContext&) {
    if (tracking_) {
        float travel = trackHeight() - handle().height;
        if (travel > 0) scrollTo((e.y - bounds.y - grab_) * maximum() / travel);
        return true;
    }
    if (trackingX_) {
        float travel = trackWidth() - handleX().width;
        if (travel > 0) scrollToX((e.x - bounds.x - grabX_) * maximumX() / travel);
        return true;
    }
    return false;
}

void ScrollArea::onCancel() {
    tracking_ = false;
    trackingX_ = false;
    Widget::onCancel();
}

bool ScrollArea::barsVisible(const UiContext& c) const {
    if (!overlayScrollbar || tracking_ || trackingX_) return true;
    return c.hovered() && c.hovered()->within(*this);
}

void ScrollArea::paintForeground(Painter& p, UiContext& c) {
    if (!barsVisible(c)) return;
    if (maximum() > 0) c.fill(p, handle(), tracking_ ? c.theme.accent : c.theme.scrollbar, 3);
    if (maximumX() > 0) c.fill(p, handleX(), trackingX_ ? c.theme.accent : c.theme.scrollbar, 3);
}
} // namespace nuski::ui
