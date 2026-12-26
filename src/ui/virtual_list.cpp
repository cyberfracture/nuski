// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/ui/virtual_list.h>

namespace nuski::ui {
namespace {
size_t computeColumns(VirtualList::Mode mode, float cardMinWidth, float width) {
    if (mode != VirtualList::Mode::Cards || !std::isfinite(width)) return 1;
    float minimum = std::max(1.f, cardMinWidth);
    if (width < minimum) return 1;
    return std::max<size_t>(1, size_t(std::min(width / minimum, 65535.f)));
}

size_t activeColumns(const VirtualList& list, float gutter) {
    float reserve = (!list.overlayScrollbar && list.maximum() > 0.f) ? gutter : 0.f;
    return computeColumns(list.mode(), list.cardMinWidth, std::max(0.f, list.bounds.width - reserve));
}
} // namespace

VirtualList::VirtualList(std::vector<Item> items) : items_(std::move(items)) {
    role = SemanticRole::List;
    states.focusable = true;
}

void VirtualList::setItems(std::vector<Item> items) {
    onCancel();
    items_ = std::move(items);
    current_ = none;
    for (size_t i = 0; i < items_.size(); ++i)
        if (items_[i].key == value) current_ = i;
    if (current_ == none) value.clear();
    arrange(bounds);
}

void VirtualList::setMode(Mode mode) {
    onCancel();
    mode_ = mode;
    arrange(bounds);
    revealItem(current_);
}

float VirtualList::stride() const {
    float height = mode_ == Mode::Cards ? cardStride : mode_ == Mode::Compact ? compactStride : listStride;
    return std::max(1.f, height);
}

float VirtualList::contentHeight(float width, float) {
    const size_t cols = computeColumns(mode_, cardMinWidth, width);
    return stride() * ((items_.size() + cols - 1) / cols);
}

float VirtualList::cellWidth() const {
    float reserve = (!overlayScrollbar && maximum() > 0) ? gutter : 0.f;
    return std::max(0.f, bounds.width - reserve) / activeColumns(*this, gutter);
}

std::pair<std::size_t, std::size_t> VirtualList::visibleRange() const {
    if (clippedBounds.empty() || items_.empty()) return {0, 0};
    float step = stride();
    float relTop = clippedBounds.y - bounds.y + offset();
    float relBottom = clippedBounds.bottom() - bounds.y + offset();
    if (!std::isfinite(relTop) || !std::isfinite(relBottom) || relBottom <= 0.f) return {0, 0};
    size_t cols = activeColumns(*this, gutter);
    size_t totalRows = (items_.size() + cols - 1) / cols;
    size_t firstRow = relTop > 0.f ? static_cast<size_t>(std::floor(relTop / step)) : 0;
    size_t lastRow = static_cast<size_t>(std::ceil(relBottom / step));
    size_t first = std::min(items_.size(), std::min(firstRow, totalRows) * cols);
    size_t last = std::min(items_.size(), std::min(lastRow, totalRows) * cols);
    return first < last ? std::pair<std::size_t, std::size_t>{first, last} : std::pair<std::size_t, std::size_t>{0, 0};
}

RectF VirtualList::itemBounds(size_t i) const {
    const size_t cols = activeColumns(*this, gutter);
    return {bounds.x + (i % cols) * cellWidth(), bounds.y - offset() + (i / cols) * stride(),
            cellWidth(), stride()};
}

std::string VirtualList::itemId(size_t i) const {
    return semanticId + "/" + items_.at(i).key;
}

size_t VirtualList::indexAt(float x, float y) const {
    if (!contains(clippedBounds, x, y) || cellWidth() <= 0) return none;
    const size_t cols = activeColumns(*this, gutter);
    auto column = size_t((x - bounds.x) / cellWidth());
    if (column >= cols) return none;
    auto i = size_t((y - bounds.y + offset()) / stride()) * cols + column;
    return i < items_.size() ? i : none;
}

void VirtualList::revealItem(size_t index) {
    if (index >= items_.size()) return;
    auto b = itemBounds(index);
    if (b.y < bounds.y)
        scrollTo(offset() + b.y - bounds.y);
    else if (b.bottom() > bounds.bottom())
        scrollTo(offset() + b.bottom() - bounds.bottom());
}

void VirtualList::updateItem(std::size_t i, std::string title, std::string subtitle) {
    if (i >= items_.size()) return;
    items_[i].title = std::move(title);
    items_[i].subtitle = std::move(subtitle);
    requestFrame();
}

void VirtualList::clearSelection() {
    if (current_ == none) return;
    current_ = none;
    value.clear();
    selectionChanged.emit({});
}

void VirtualList::select(size_t i) {
    if (i >= items_.size()) return;
    bool changed = current_ != i;
    current_ = i;
    value = items_[i].key;
    revealItem(current_);
    if (changed) selectionChanged.emit(value);
}

bool VirtualList::navigate(Key key) {
    if (items_.empty()) return false;
    size_t last = items_.size() - 1;
    if (current_ == none) return initialSelection(key);
    switch (key) {
    case Key::Home:
        select(0);
        break;
    case Key::End:
        select(last);
        break;
    case Key::Up:
        select(current_ - std::min(current_, activeColumns(*this, gutter)));
        break;
    case Key::Down:
        select(std::min(last, current_ + activeColumns(*this, gutter)));
        break;
    case Key::Left:
        select(current_ - std::min(current_, size_t(1)));
        break;
    case Key::Right:
        select(std::min(last, current_ + 1));
        break;
    default:
        return false;
    }
    return true;
}

bool VirtualList::initialSelection(Key key) {
    if (key == Key::End || key == Key::Up)
        select(items_.size() - 1);
    else if (key == Key::Home || key == Key::Down || key == Key::Left || key == Key::Right)
        select(0);
    else
        return false;
    return true;
}

bool VirtualList::onKey(const KeyEvent& e, UiContext& c) {
    if (e.key == Key::Escape) {
        bool cancel = drag_ != none || tracking_;
        onCancel();
        if (c.captured() == this) c.cancelCapture();
        if (!cancel) escaped.emit();
        return true;
    }
    if (e.key == Key::Return && current_ != none) {
        activated.emit(value, e.mods & window::ModCtrl);
        return true;
    }
    return navigate(e.key);
}

window::CursorShape VirtualList::cursorShape() const {
    if (!interactive()) return window::CursorShape::Default;
    if (dragging_) return window::CursorShape::Grabbing;
    return hoveredIndex() == none ? window::CursorShape::Default : window::CursorShape::Pointer;
}

bool VirtualList::onPointer(const PointerButtonEvent& e, UiContext& c) {
    hoveredIndex_ = indexAt(e.x, e.y);
    if (ScrollArea::onPointer(e, c)) return true;
    if (e.button == MouseButton::Right) {
        if (!e.pressed || hoveredIndex_ == none) return false;
        contextMenuRequested.emit(items_[hoveredIndex_].key, e.x, e.y);
        return true;
    }
    if (e.button != MouseButton::Left) return false;
    if (!e.pressed) {
        drop();
        return true;
    }
    if (hoveredIndex_ == none) return false;
    startX_ = e.x;
    startY_ = e.y;
    drag_ = hoveredIndex_;
    WeakRef<VirtualList> self(*this);
    select(drag_);
    self.invoke([&](VirtualList& list) {
        list.hoveredIndex_ = list.indexAt(e.x, e.y);
        if (e.clickCount == 2) list.activated.emit(list.value, false);
    });
    return true;
}

void VirtualList::drop() {
    auto source = drag_, dest = before_;
    drag_ = before_ = none;
    dragging_ = false;
    if (source == none || dest == none || source == dest || dest == source + 1) return;
    std::string before = dest == items_.size() ? "" : items_[dest].key;
    reorderRequested.emit(items_[source].key, before);
}

void VirtualList::onCancel() {
    ScrollArea::onCancel();
    hoveredIndex_ = drag_ = before_ = none;
    dragging_ = false;
}

bool VirtualList::onMove(const PointerMoveEvent& e, UiContext& c) {
    auto previous = std::exchange(hoveredIndex_, indexAt(e.x, e.y));
    if (tracking_) return ScrollArea::onMove(e, c);
    if (drag_ == none || !reorderable || cellWidth() <= 0) return previous != hoveredIndex_;
    if (!dragging_ && std::hypot(e.x - startX_, e.y - startY_) < 8) return true;
    dragging_ = true;
    updateInsertion(e.x, e.y);
    hoveredIndex_ = indexAt(e.x, e.y);
    return true;
}

bool VirtualList::onScroll(const ScrollEvent& e, UiContext& c) {
    if (!ScrollArea::onScroll(e, c)) return false;
    hoveredIndex_ = indexAt(e.x, e.y);
    return true;
}

void VirtualList::updateInsertion(float x, float y) {
    y -= bounds.y;
    if (y < 16)
        scrollTo(offset() - std::min(24.f, 16 - y));
    else if (y > bounds.height - 16)
        scrollTo(offset() + std::min(24.f, y - bounds.height + 16));
    const size_t cols = activeColumns(*this, gutter);
    float row = (y + offset()) / stride();
    float column = 0;
    if (mode_ == Mode::Cards)
        column = std::clamp((x - bounds.x) / cellWidth() + 0.5f, 0.f, float(cols));
    else
        row += 0.5f;
    row = std::clamp(row, 0.f, float(items_.size()));
    before_ = std::min(items_.size(), size_t(row) * cols + size_t(column));
}

void VirtualList::drawBackground(Painter& p, UiContext& c, RectF box, size_t i) const {
    auto& t = c.theme;
    auto b = inset(box, 3, 2);
    const float radius = mode_ == Mode::Cards ? c.surfaceRadius(7) : c.itemRadius(7);
    if (i == pressedIndex() && !dragging_)
        c.fill(p, b, t.surfacePressed, radius);
    else if (i == current_)
        c.fill(p, b, t.selection, radius);
    else if (i == hoveredIndex())
        c.fill(p, b, t.surfaceHover, radius);
    else if (mode_ == Mode::Cards)
        c.fill(p, b, t.surfaceRaised, radius);
}

void VirtualList::drawItem(Painter& p, UiContext& c, size_t i) {
    auto box = itemBounds(i);
    auto& item = items_[i];
    bool selected = i == current_;
    p.setSemanticId(semanticHash(itemId(i)));
    if (paintItem) return paintItem(p, c, box, item, selected);
    auto& t = c.theme;
    drawBackground(p, c, box, i);
    auto label = inset(box, 10, 0);
    bool detail = !item.subtitle.empty() && mode_ != Mode::Compact;
    if (detail) {
        label.y += (label.height - 40) / 2;
        label.height = 21;
    }
    textTruncated |= c.text(p, label, item.title, selected ? t.onSelection : t.text);
    if (detail) {
        label.y += 21;
        textTruncated |= c.text(p, label, item.subtitle, selected ? t.onSelection : t.textSecondary, 12);
    }
}

void VirtualList::drawDrag(Painter& p, UiContext& c) {
    auto b = itemBounds(before_);
    if (mode_ == Mode::Cards)
        c.fill(p, {b.x, b.y, 3, b.height}, c.theme.accent);
    else
        c.fill(p, {b.x, std::min(b.y, bounds.bottom() - 3), b.width, 3}, c.theme.accent);
}

void VirtualList::paint(Painter& p, UiContext& c) {
    auto [start, end] = visibleRange();
    for (size_t i = start; i < end; ++i)
        drawItem(p, c, i);
    if (dragging_) drawDrag(p, c);
}
} // namespace nuski::ui
