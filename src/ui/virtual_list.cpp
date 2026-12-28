// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/ui/virtual_list.h>
#include <iterator>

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
    if (!value.empty()) desiredKey_ = value;
    items_ = std::move(items);
    remapItems({}, false);
}

size_t VirtualList::locate(std::string_view key, size_t hint) const {
    if (key.empty()) return none;
    if (hint < items_.size() && items_[hint].key == key) return hint;
    auto it = std::find_if(items_.begin(), items_.end(), [&](const Item& item) { return item.key == key; });
    return it == items_.end() ? none : size_t(it - items_.begin());
}

void VirtualList::remapItems(std::string beforeKey, bool append) {
    current_ = locate(desiredKey_, current_);
    value = current_ == none ? std::string{} : desiredKey_;
    if (hoveredIndex_ >= items_.size()) hoveredIndex_ = none;
    drag_ = locate(dragKey_, drag_);
    if (drag_ == none) {
        dragKey_.clear();
        dragging_ = false;
        before_ = none;
    } else if (before_ != none) {
        auto next = append ? items_.size() : locate(beforeKey, before_);
        before_ = next == none ? std::min(before_, items_.size()) : next;
    }
    arrange(bounds);
    requestFrame();
}

void VirtualList::spliceItems(std::size_t index, std::size_t eraseCount, std::vector<Item> inserted) {
    if (index > items_.size()) return;
    auto before = before_ < items_.size() ? items_[before_].key : std::string{};
    bool append = before_ == items_.size();
    eraseCount = std::min(eraseCount, items_.size() - index);
    auto pos = items_.erase(items_.begin() + index, items_.begin() + index + eraseCount);
    items_.insert(pos, std::make_move_iterator(inserted.begin()), std::make_move_iterator(inserted.end()));
    remapItems(std::move(before), append);
}

void VirtualList::moveItem(std::size_t from, std::size_t to) {
    if (from >= items_.size() || to >= items_.size() || from == to) return;
    auto before = before_ < items_.size() ? items_[before_].key : std::string{};
    auto start = items_.begin();
    if (from < to) std::rotate(start + from, start + from + 1, start + to + 1);
    else std::rotate(start + to, start + from, start + from + 1);
    remapItems(std::move(before), before_ == items_.size());
}

void VirtualList::updateRange(std::size_t first, const std::vector<Item>& updated) {
    if (first >= items_.size() || updated.empty()) return;
    if (&updated == &items_) {
        if (first) updateRange(first, std::vector<Item>(updated.begin(), updated.end() - first));
        return;
    }
    auto before = before_ < items_.size() ? items_[before_].key : std::string{};
    const auto count = std::min(updated.size(), items_.size() - first);
    bool changed = false;
    for (size_t i = 0; i < count; ++i) {
        auto& item = items_[first + i];
        changed |= item.key != updated[i].key;
        item = updated[i];
    }
    if (changed) remapItems(std::move(before), before_ == items_.size());
    else requestFrame();
}

void VirtualList::setMode(Mode mode) {
    onCancel();
    mode_ = mode;
    arrange(bounds);
    revealItem(current_);
}

float VirtualList::stride() const {
    float height = mode_ == Mode::Cards ? cardStride : mode_ == Mode::Compact ? compactStride : listStride;
    return std::isfinite(height) ? std::max(1.f, height) : 1.f;
}

float VirtualList::contentHeight(float width, float) {
    const size_t cols = computeColumns(mode_, cardMinWidth, width);
    measuredHeight_ = double(stride()) * ((items_.size() + cols - 1) / cols);
    return float(measuredHeight_);
}

float VirtualList::cellWidth() const {
    float reserve = (!overlayScrollbar && maximum() > 0) ? gutter : 0.f;
    return std::max(0.f, bounds.width - reserve) / activeColumns(*this, gutter);
}

std::pair<std::size_t, std::size_t> VirtualList::visibleRange() const {
    if (clippedBounds.empty() || items_.empty()) return {0, 0};
    float step = stride();
    double relTop = clippedBounds.y - bounds.y + offsetExact_;
    double relBottom = clippedBounds.bottom() - bounds.y + offsetExact_;
    if (!std::isfinite(relTop) || !std::isfinite(relBottom) || relBottom <= 0.f) return {0, 0};
    size_t cols = activeColumns(*this, gutter);
    size_t totalRows = (items_.size() + cols - 1) / cols;
    size_t firstRow = size_t(std::clamp(relTop / step, 0., double(totalRows)));
    size_t lastRow = size_t(std::min(std::ceil(relBottom / step), double(totalRows)));
    size_t first = std::min(items_.size(), std::min(firstRow, totalRows) * cols);
    size_t last = std::min(items_.size(), std::min(lastRow, totalRows) * cols);
    return first < last ? std::pair<std::size_t, std::size_t>{first, last} : std::pair<std::size_t, std::size_t>{0, 0};
}

double VirtualList::itemTop(size_t index) const {
    return double(index / activeColumns(*this, gutter)) * stride();
}

RectF VirtualList::itemBounds(size_t i) const {
    const size_t cols = activeColumns(*this, gutter);
    return {bounds.x + (i % cols) * cellWidth(), float(bounds.y + (itemTop(i) - offsetExact_)),
            cellWidth(), stride()};
}

std::string VirtualList::itemId(size_t i) const {
    return semanticId + "/" + items_.at(i).key;
}

size_t VirtualList::indexAt(float x, float y) const {
    if (!contains(clippedBounds, x, y) || cellWidth() <= 0) return none;
    const size_t cols = activeColumns(*this, gutter);
    double column = (double(x) - bounds.x) / cellWidth();
    double row = (double(y) - bounds.y + offsetExact_) / stride();
    if (!(column >= 0 && column < cols && row >= 0 && row < items_.size())) return none;
    auto i = size_t(row) * cols + size_t(column);
    return i < items_.size() ? i : none;
}

void VirtualList::revealItem(size_t index) {
    if (index >= items_.size()) return;
    const auto top = itemTop(index);
    if (top < offsetExact_) scrollExact(top);
    else if (top + stride() > offsetExact_ + bounds.height)
        scrollExact(top + stride() - bounds.height);
}

void VirtualList::updateItem(std::size_t i, std::string title, std::string subtitle) {
    if (i >= items_.size()) return;
    items_[i].title = std::move(title);
    items_[i].subtitle = std::move(subtitle);
    requestFrame();
}

void VirtualList::clearSelection() {
    if (current_ == none && desiredKey_.empty()) return;
    desiredKey_.clear();
    current_ = none;
    value.clear();
    selectionChanged.emit({});
}

void VirtualList::select(size_t i) { select(i, true); }

void VirtualList::select(size_t i, bool reveal) {
    if (i >= items_.size()) return;
    bool changed = current_ != i;
    current_ = i;
    desiredKey_ = value = items_[i].key;
    if (reveal) revealItem(current_);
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
    dragKey_ = items_[drag_].key;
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
    dragKey_.clear();
    drag_ = before_ = none;
    dragging_ = false;
    if (source == none || dest == none || source == dest || dest == source + 1) return;
    std::string before = dest == items_.size() ? "" : items_[dest].key;
    reorderRequested.emit(items_[source].key, before);
}

void VirtualList::onCancel() {
    ScrollArea::onCancel();
    dragKey_.clear();
    hoveredIndex_ = drag_ = before_ = none;
    dragging_ = false;
}

bool VirtualList::onMove(const PointerMoveEvent& e, UiContext& c) {
    auto previous = std::exchange(hoveredIndex_, indexAt(e.x, e.y));
    if (tracking_ || trackingX_) return ScrollArea::onMove(e, c);
    if (!std::isfinite(e.x) || !std::isfinite(e.y)) return false;
    if (drag_ == none || !reorderable || cellWidth() <= 0) return previous != hoveredIndex_;
    if (!dragging_ && std::hypot(e.x - startX_, e.y - startY_) < 8) return true;
    dragging_ = true;
    updateInsertion(e.x, e.y);
    hoveredIndex_ = indexAt(e.x, e.y);
    return true;
}

bool VirtualList::onScroll(const ScrollEvent& e, UiContext& c) {
    WeakRef<VirtualList> self(*this);
    if (!ScrollArea::onScroll(e, c)) return false;
    self.invoke([&](VirtualList& list) { list.hoveredIndex_ = list.indexAt(e.x, e.y); });
    return true;
}

void VirtualList::updateInsertion(float x, float y) {
    y -= bounds.y;
    if (y < 16)
        scrollExact(offsetExact_ - std::min(24.f, 16 - y));
    else if (y > bounds.height - 16)
        scrollExact(offsetExact_ + std::min(24.f, y - bounds.height + 16));
    const size_t cols = activeColumns(*this, gutter);
    double row = (y + offsetExact_) / stride();
    float column = 0;
    if (mode_ == Mode::Cards)
        column = std::clamp((x - bounds.x) / cellWidth() + 0.5f, 0.f, float(cols));
    else
        row += 0.5f;
    row = std::clamp(row, 0., double(items_.size()));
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
