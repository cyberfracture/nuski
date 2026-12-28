// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/ui/scroll_area.h>

namespace nuski::ui {
namespace {
bool policyShowsBar(ScrollArea::ScrollPolicy policy, double extent, float viewport) {
    if (policy == ScrollArea::ScrollPolicy::Never) return false;
    if (policy == ScrollArea::ScrollPolicy::Always) return true;
    return extent > viewport;
}

bool axisHasRoom(float delta, double offset, double maxOffset) {
    if (delta > 0.f) return offset < maxOffset;
    if (delta < 0.f) return offset > 0.f;
    return false;
}

float finiteNonNeg(float v) noexcept {
    return std::isfinite(v) && v > 0.f ? v : 0.f;
}

void forwardResidualScroll(Widget* start, const ScrollEvent& residual, UiContext& c) {
    auto* p = start;
    while (p) {
        WeakRef<Widget> next = p->parent() ? WeakRef<Widget>(*p->parent()) : WeakRef<Widget>{};
        if (p->interactive() && p->onScroll(residual, c)) return;
        Widget* resolved = nullptr;
        next.invoke([&](Widget& w) { resolved = &w; });
        p = resolved;
    }
}

bool resolveScrollDeltas(const ScrollEvent& e, float maxX, float& dx, float& dy) noexcept {
    dx = std::isfinite(e.deltaX) ? e.deltaX : 0.f;
    dy = std::isfinite(e.deltaY) ? e.deltaY : 0.f;
    if ((e.mods & window::ModShift) && dx == 0.f && dy != 0.f) {
        if (maxX <= 0.f) return false;
        dx = dy;
        dy = 0.f;
    }
    return true;
}

void chainUnconsumedAxis(Widget* parent, const ScrollEvent& e, float remX, float remY, UiContext& c) {
    if (remX == 0.f && remY == 0.f) return;
    ScrollEvent residual = e;
    residual.deltaX = remX;
    residual.deltaY = remY;
    if (remY == 0.f) residual.mods &= static_cast<std::uint8_t>(~window::ModShift);
    forwardResidualScroll(parent, residual, c);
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

float ScrollArea::maximum() const { return float(maximumExact()); }
float ScrollArea::maximumX() const { return float(maximumXExact()); }

double ScrollArea::maximumExact() const {
    if (verticalPolicy == ScrollPolicy::Never) return 0.f;
    return std::max(0., extent_ - viewportHeight());
}

double ScrollArea::maximumXExact() const {
    if (horizontalPolicy == ScrollPolicy::Never) return 0.f;
    return std::max(0., double(extentX_) - viewportWidth());
}

float ScrollArea::trackHeight() const {
    return std::max(0.f, bounds.height - (maximumX() > 0.f ? gutter : 0.f));
}

float ScrollArea::trackWidth() const {
    return std::max(0.f, bounds.width - (maximum() > 0.f ? gutter : 0.f));
}

SizeF ScrollArea::measure(float w, float h) {
    const float natW = std::isfinite(w) ? finiteNonNeg(w) : finiteNonNeg(contentWidth(w, h));
    const float ch = finiteNonNeg(contentHeight(w, h));
    const float natH = std::isfinite(h) ? std::min(finiteNonNeg(h), ch) : ch;
    return sized({natW, natH});
}

void ScrollArea::measureExtents(float width, float height) {
    measuredHeight_ = 0;
    extent_ = verticalPolicy == ScrollPolicy::Never ? 0.f : finiteNonNeg(contentHeight(width, height));
    if (measuredHeight_ > 0 && std::isfinite(measuredHeight_)) extent_ = measuredHeight_;
    extentX_ = horizontalPolicy == ScrollPolicy::Never ? 0.f : finiteNonNeg(contentWidth(width, height));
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
    offsetExact_ = std::clamp(offsetExact_, 0., maximumExact());
    offsetXExact_ = std::clamp(offsetXExact_, 0., maximumXExact());
    placeContent();
}

void ScrollArea::placeContent() {
    if (children().empty()) return;
    float w = horizontalPolicy == ScrollPolicy::Never ? viewportWidth() : std::max(viewportWidth(), extentX_);
    float h = verticalPolicy == ScrollPolicy::Never ? viewportHeight() : float(extent_);
    children().front()->arrange({float(bounds.x - offsetXExact_), float(bounds.y - offsetExact_), w, h});
}

bool ScrollArea::scrollTo(float target) {
    return scrollExact(target == maximum() ? maximumExact() : double(target));
}

bool ScrollArea::scrollExact(double target) {
    if (!std::isfinite(target)) return false;
    double next = std::clamp(target, 0., maximumExact());
    if (next == offsetExact_) return false;
    offsetExact_ = next;
    placeContent();
    return true;
}

bool ScrollArea::scrollToX(float target) {
    return scrollXExact(target == maximumX() ? maximumXExact() : double(target));
}

bool ScrollArea::scrollXExact(double target) {
    if (!std::isfinite(target)) return false;
    double next = std::clamp(target, 0., maximumXExact());
    if (next == offsetXExact_) return false;
    offsetXExact_ = next;
    placeContent();
    return true;
}

RectF ScrollArea::handle() const {
    if (maximum() <= 0) return {};
    float h = trackHeight();
    float length = std::min(h, std::max(20.f, float(h * h / extent_)));
    float top = float(bounds.y + (h - length) * offsetExact_ / maximumExact());
    return {bounds.right() - gutter + 2, top, gutter - 4, length};
}

RectF ScrollArea::handleX() const {
    if (maximumX() <= 0) return {};
    float w = trackWidth();
    float length = std::min(w, std::max(20.f, w * w / extentX_));
    float left = float(bounds.x + (w - length) * offsetXExact_ / maximumXExact());
    return {left, bounds.bottom() - gutter + 2, length, gutter - 4};
}

Widget* ScrollArea::hitTest(float x, float y) {
    if (visible && contains(clippedBounds, x, y) && (contains(handle(), x, y) || contains(handleX(), x, y)))
        return this;
    return Widget::hitTest(x, y);
}

bool ScrollArea::canConsumeScroll(float dx, float dy) const {
    return axisHasRoom(dx, offsetXExact_, maximumXExact()) || axisHasRoom(dy, offsetExact_, maximumExact());
}

bool ScrollArea::onScroll(const ScrollEvent& e, UiContext& c) {
    float dx = 0.f, dy = 0.f;
    if (!resolveScrollDeltas(e, maximumX(), dx, dy)) return false;
    const bool movedX = dx != 0.f && scrollXExact(offsetXExact_ + dx);
    const bool movedY = dy != 0.f && scrollExact(offsetExact_ + dy);
    if (!movedX && !movedY) return false;
    chainUnconsumedAxis(parent(), e, movedX ? 0.f : dx, movedY ? 0.f : dy, c);
    return true;
}

bool ScrollArea::onKey(const KeyEvent& e, UiContext&) {
    float page = std::max(1.f, viewportHeight());
    switch (e.key) {
    case Key::PageUp:
        return scrollExact(offsetExact_ - page);
    case Key::PageDown:
        return scrollExact(offsetExact_ + page);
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
    if (!e.pressed) return stopTracking();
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
        if (travel > 0) scrollExact((e.y - bounds.y - grab_) * maximumExact() / travel);
        return true;
    }
    if (trackingX_) {
        float travel = trackWidth() - handleX().width;
        if (travel > 0) scrollXExact((e.x - bounds.x - grabX_) * maximumXExact() / travel);
        return true;
    }
    return false;
}

bool ScrollArea::stopTracking() noexcept {
    const bool wasTracking = tracking_ || trackingX_;
    tracking_ = trackingX_ = false;
    return wasTracking;
}

void ScrollArea::onCancel() {
    stopTracking();
    Widget::onCancel();
}

bool ScrollArea::barsVisible(const UiContext& c) const {
    if (!overlayScrollbar || tracking_ || trackingX_) return true;
    return c.hovered() && c.hovered()->within(*this);
}

void ScrollArea::paintForeground(Painter& p, UiContext& c) {
    if (!barsVisible(c)) return;
    if (c.compactMetrics() && maximum() > 0)
        c.fill(p, {bounds.right() - gutter, bounds.y, gutter, trackHeight()}, c.theme.surfaceSunken);
    if (c.compactMetrics() && maximumX() > 0)
        c.fill(p, {bounds.x, bounds.bottom() - gutter, trackWidth(), gutter}, c.theme.surfaceSunken);
    if (maximum() > 0) c.fill(p, handle(), tracking_ ? c.theme.accent : c.theme.scrollbar, c.itemRadius(3));
    if (maximumX() > 0) c.fill(p, handleX(), trackingX_ ? c.theme.accent : c.theme.scrollbar, c.itemRadius(3));
}
} // namespace nuski::ui
