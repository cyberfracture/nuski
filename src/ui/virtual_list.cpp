#include <nuski/ui/virtual_list.h>

namespace nuski::ui {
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
    reveal();
}

float VirtualList::stride() const {
    if (mode_ == Mode::Cards) return 104;
    return mode_ == Mode::Compact ? 28 : 48;
}

float VirtualList::contentHeight(float width, float) {
    columns_ = 1;
    if (mode_ == Mode::Cards && width >= 180) columns_ = size_t(std::min(width / 180, 65535.f));
    return stride() * ((items_.size() + columns_ - 1) / columns_);
}

float VirtualList::cellWidth() const {
    return std::max(0.f, bounds.width - (maximum() > 0 ? gutter : 0)) / columns_;
}

RectF VirtualList::itemBounds(size_t i) const {
    return {bounds.x + (i % columns_) * cellWidth(), bounds.y - offset() + (i / columns_) * stride(),
            cellWidth(), stride()};
}

std::string VirtualList::itemId(size_t i) const {
    return semanticId + "/" + items_.at(i).key;
}

size_t VirtualList::indexAt(float x, float y) const {
    if (!contains(clippedBounds, x, y) || cellWidth() <= 0) return none;
    auto column = size_t((x - bounds.x) / cellWidth());
    if (column >= columns_) return none;
    auto i = size_t((y - bounds.y + offset()) / stride()) * columns_ + column;
    return i < items_.size() ? i : none;
}

void VirtualList::reveal() {
    if (current_ == none) return;
    auto b = itemBounds(current_);
    if (b.y < bounds.y)
        scrollTo(offset() + b.y - bounds.y);
    else if (b.bottom() > bounds.bottom())
        scrollTo(offset() + b.bottom() - bounds.bottom());
}

void VirtualList::select(size_t i) {
    if (i >= items_.size()) return;
    bool changed = current_ != i;
    current_ = i;
    value = items_[i].key;
    reveal();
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
        select(current_ - std::min(current_, columns_));
        break;
    case Key::Down:
        select(std::min(last, current_ + columns_));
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

bool VirtualList::onPointer(const PointerButtonEvent& e, UiContext& c) {
    if (ScrollArea::onPointer(e, c)) return true;
    if (e.button == MouseButton::Right && e.pressed) {
        auto i = indexAt(e.x, e.y);
        if (i == none) return false;
        contextMenuRequested.emit(items_[i].key, e.x, e.y);
        return true;
    }
    if (e.button != MouseButton::Left) return false;
    if (!e.pressed) {
        drop();
        return true;
    }
    auto i = indexAt(e.x, e.y);
    if (i == none) return false;
    startX_ = e.x;
    startY_ = e.y;
    drag_ = i;
    select(i);
    if (e.clickCount == 2) activated.emit(value, false);
    return true;
}

void VirtualList::drop() {
    auto source = drag_, dest = before_;
    onCancel();
    if (source == none || dest == none || source == dest || dest == source + 1) return;
    std::string before = dest == items_.size() ? "" : items_[dest].key;
    reorderRequested.emit(items_[source].key, before);
}

void VirtualList::onCancel() {
    ScrollArea::onCancel();
    drag_ = before_ = none;
    dragging_ = false;
}

bool VirtualList::onMove(const PointerMoveEvent& e, UiContext& c) {
    if (tracking_) return ScrollArea::onMove(e, c);
    if (drag_ == none || !reorderable || cellWidth() <= 0) return false;
    if (!dragging_ && std::hypot(e.x - startX_, e.y - startY_) < 4) return true;
    dragging_ = true;
    pointerX_ = e.x;
    pointerY_ = e.y;
    updateInsertion();
    return true;
}

void VirtualList::updateInsertion() {
    float y = pointerY_ - bounds.y;
    if (y < 16)
        scrollTo(offset() - std::min(24.f, 16 - y));
    else if (y > bounds.height - 16)
        scrollTo(offset() + std::min(24.f, y - bounds.height + 16));
    float row = (y + offset()) / stride();
    float column = 0;
    if (mode_ == Mode::Cards)
        column = std::clamp((pointerX_ - bounds.x) / cellWidth() + 0.5f, 0.f, float(columns_));
    else
        row += 0.5f;
    row = std::clamp(row, 0.f, float(items_.size()));
    before_ = std::min(items_.size(), size_t(row) * columns_ + size_t(column));
}

void VirtualList::drawItem(Painter& p, UiContext& c, size_t i) {
    auto box = itemBounds(i);
    auto& item = items_[i];
    bool selected = i == current_;
    p.setSemanticId(semanticHash(itemId(i)));
    if (paintItem) return paintItem(p, c, box, item, selected);
    auto& t = c.theme;
    bool card = mode_ == Mode::Cards;
    if (selected)
        c.fill(p, inset(box, 3, 2), t.selection, 7);
    else if (card)
        c.fill(p, inset(box, 3, 2), t.surfaceRaised, 7);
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
    RectF ghost{pointerX_ + 8, pointerY_ - 15, std::min(cellWidth(), 180.f), 30};
    c.fill(p, ghost, c.theme.accent, 5);
    c.text(p, inset(ghost, 8, 0), items_[drag_].title, c.theme.onAccent);
}

void VirtualList::paint(Painter& p, UiContext& c) {
    size_t start = size_t(offset() / stride()) * columns_;
    size_t end = std::min(items_.size(), size_t(std::ceil((offset() + bounds.height) / stride())) * columns_);
    for (size_t i = start; i < end; ++i)
        drawItem(p, c, i);
    if (dragging_) drawDrag(p, c);
}
} // namespace nuski::ui
