// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/ui/data_views.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>

namespace nuski::ui {
namespace {

constexpr float kScrollbarThickness = 6.f;

float minimumColumnWidth(const TableView::Column& col) noexcept {
    if (col.resizable && col.sortable) return 48.f;
    return 24.f;
}

bool axisRoom(float delta, float offset, float maxOffset) noexcept {
    if (delta > 0.f) return offset < maxOffset;
    if (delta < 0.f) return offset > 0.f;
    return false;
}

SortOrder nextSortOrder(SortOrder current) noexcept {
    if (current == SortOrder::Ascending) return SortOrder::Descending;
    if (current == SortOrder::Descending) return SortOrder::None;
    return SortOrder::Ascending;
}

TreeView::Node* findNodeById(std::vector<TreeView::Node>& nodes, std::string_view id) noexcept {
    for (auto& node : nodes) {
        if (node.id == id) return &node;
        if (auto* found = findNodeById(node.children, id)) return found;
    }
    return nullptr;
}

const TreeView::Node* findNodeByIdConst(const std::vector<TreeView::Node>& nodes,
                                        std::string_view id) noexcept {
    for (const auto& node : nodes) {
        if (node.id == id) return &node;
        if (const auto* found = findNodeByIdConst(node.children, id)) return found;
    }
    return nullptr;
}

Color tableRowBg(const ThemeTokens& t, bool selected, bool hot, std::size_t row) noexcept {
    if (selected) return t.selection;
    if (hot) return t.surfaceHover;
    return (row & 1u) != 0u ? t.surfaceSunken : t.surface;
}

Color tableRowFg(const ThemeTokens& t, bool selected) noexcept {
    return selected ? ensureContrast(t.onSelection, t.selection) : t.text;
}

std::size_t stepRowUp(std::size_t selected, std::size_t rowCount, std::size_t delta) noexcept {
    if (selected >= rowCount) return rowCount - 1;
    return selected > delta ? selected - delta : 0;
}

std::size_t stepRowDown(std::size_t selected, std::size_t rowCount, std::size_t delta) noexcept {
    if (selected >= rowCount) return 0;
    return std::min(rowCount - 1, selected + delta);
}

std::optional<std::size_t> computeTableTarget(std::size_t selected, std::size_t rowCount,
                                              std::size_t page, Key key) noexcept {
    if (key == Key::Home) return 0;
    if (key == Key::End) return rowCount - 1;
    if (key == Key::Up) return stepRowUp(selected, rowCount, 1);
    if (key == Key::Down) return stepRowDown(selected, rowCount, 1);
    if (key == Key::PageUp) return stepRowUp(selected, rowCount, page);
    if (key == Key::PageDown) return stepRowDown(selected, rowCount, page);
    return std::nullopt;
}

void fnv1aByte(std::uint64_t& hash, unsigned char byte) noexcept {
    hash = (hash ^ byte) * 1099511628211ull;
}

void fnv1aText(std::uint64_t& hash, std::string_view text) noexcept {
    for (unsigned char ch : text) fnv1aByte(hash, ch);
}

std::string formatRowKey(std::uint64_t hash) {
    char out[21]{};
    std::snprintf(out, sizeof(out), "row:%016llx", static_cast<unsigned long long>(hash));
    return out;
}

void paintTreeRowBackground(Painter& p, UiContext& c, RectF box, bool selected, bool hot) {
    if (selected) {
        c.fill(p, inset(box, 2.f, 1.f), c.theme.selection, c.controlRadius(5.f));
    } else if (hot) {
        c.fill(p, inset(box, 2.f, 1.f), c.theme.surfaceHover, c.controlRadius(5.f));
    }
}

void paintTreeRowText(Painter& p, UiContext& c, const TreeView::FlatRow& row, RectF box,
                      float textX, float availW, Color fg, bool selected, const ThemeTokens& t) {
    if (!row.detail.empty() && availW > 80.f) {
        float detailW = std::min(availW * 0.4f, c.width(row.detail, 12.f) + 6.f);
        c.text(p, {textX, box.y, std::max(0.f, availW - detailW - 6.f), box.height},
               row.label, fg, 13.f, false, true);
        Color detailFg = selected ? fg : t.textSecondary;
        c.text(p, {box.right() - detailW - 8.f, box.y, detailW, box.height},
               row.detail, detailFg, 12.f, false, true);
        return;
    }
    c.text(p, {textX, box.y, availW, box.height}, row.label, fg, 13.f, false, true);
}

} // namespace

// --- TableView ---

TableView::TableView() : Widget(SemanticRole::Table) {
    states.focusable = true;
    allowElide = true;
    sortAscMask_.setProvider("table/sort_asc", [](unsigned px) { return icons::render(icons::sortAsc, px); });
    sortDescMask_.setProvider("table/sort_desc", [](unsigned px) { return icons::render(icons::sortDesc, px); });
}

void TableView::rebuildOffsets() {
    colOffsets_.clear();
    colOffsets_.reserve(columns_.size() + 1);
    float acc = 0.f;
    colOffsets_.push_back(0.f);
    for (auto& col : columns_) {
        col.minWidth = std::max(minimumColumnWidth(col), col.minWidth);
        col.width = std::max(col.minWidth, col.width);
        acc += col.width;
        colOffsets_.push_back(acc);
    }
    clampScroll();
}

void TableView::setColumns(std::vector<Column> columns) {
    columns_ = std::move(columns);
    if (sortColumn_ >= columns_.size()) {
        sortColumn_ = kNone;
        sortOrder_ = SortOrder::None;
    }
    resizingCol_ = kNone;
    hoverResizeCol_ = kNone;
    paintedRowHashes_.clear();
    ++modelRevision_;
    rebuildOffsets();
}

void TableView::setVirtualModel(std::size_t rowCount, CellProvider provider) {
    ownedRows_.clear();
    paintedRowHashes_.clear();
    rowCount_ = rowCount;
    provider_ = std::move(provider);
    if (selectedRow_ >= rowCount_) selectedRow_ = kNone;
    hoveredRow_ = kNone;
    ++modelRevision_;
    clampScroll();
    syncValueString();
}

void TableView::setRows(std::vector<std::vector<std::string>> rows) {
    ownedRows_ = std::move(rows);
    paintedRowHashes_.clear();
    rowCount_ = ownedRows_.size();
    provider_ = [this](std::size_t row, std::size_t col) -> std::string {
        if (row >= ownedRows_.size() || col >= ownedRows_[row].size()) return {};
        return ownedRows_[row][col];
    };
    if (selectedRow_ >= rowCount_) selectedRow_ = kNone;
    hoveredRow_ = kNone;
    ++modelRevision_;
    clampScroll();
    syncValueString();
}

void TableView::setRowKeyProvider(RowKeyProvider provider) {
    rowKeyProvider_ = std::move(provider);
    ++modelRevision_;
}

std::string TableView::keyCellText(std::size_t row, std::size_t col) const {
    if (row < ownedRows_.size()) {
        const auto& cells = ownedRows_[row];
        return col < cells.size() ? cells[col] : std::string{};
    }
    auto provider = provider_;
    if (!provider) return {};
    try {
        return provider(row, col);
    } catch (...) {
        return {};
    }
}

std::string TableView::contentRowKey(std::size_t row) const {
    if (row >= ownedRows_.size()) {
        if (auto it = paintedRowHashes_.find(row); it != paintedRowHashes_.end()) {
            return formatRowKey(it->second);
        }
    }
    std::uint64_t hash = 14695981039346656037ull;
    const auto count = std::min<std::size_t>(columns_.size(), 16);
    for (std::size_t col = 0; col < count; ++col) {
        if (col != 0) fnv1aByte(hash, 0x1fu);
        fnv1aText(hash, keyCellText(row, col));
    }
    return formatRowKey(hash);
}

std::string TableView::rowKey(std::size_t row) const {
    if (row >= rowCount_) return {};
    auto provider = rowKeyProvider_;
    if (provider) {
        std::string provided;
        try {
            provided = provider(row);
        } catch (...) {
            provided.clear();
        }
        if (!provided.empty()) return provided;
    }
    return contentRowKey(row);
}

void TableView::syncValueString() {
    Widget::value = selectedRow_ < rowCount_ ? std::to_string(selectedRow_) : std::string{};
}

void TableView::selectRow(std::size_t row) {
    if (row >= rowCount_) return;
    bool changed = selectedRow_ != row;
    selectedRow_ = row;
    syncValueString();
    revealRow(row);
    if (changed) selectionChanged.emit(row);
}

void TableView::clearSelection() {
    if (selectedRow_ == kNone) return;
    selectedRow_ = kNone;
    syncValueString();
}

void TableView::setSort(std::size_t col, SortOrder order) {
    if (col >= columns_.size() || order == SortOrder::None) {
        if (sortColumn_ == kNone && sortOrder_ == SortOrder::None) return;
        sortColumn_ = kNone;
        sortOrder_ = SortOrder::None;
        ++modelRevision_;
        sortChanged.emit(kNone, SortOrder::None);
        return;
    }
    if (sortColumn_ == col && sortOrder_ == order) return;
    sortColumn_ = col;
    sortOrder_ = order;
    ++modelRevision_;
    sortChanged.emit(col, order);
}

float TableView::columnOffset(std::size_t col) const noexcept {
    if (col >= colOffsets_.size()) return totalWidth();
    return colOffsets_[col];
}

float TableView::totalWidth() const noexcept {
    return colOffsets_.empty() ? 0.f : colOffsets_.back();
}

float TableView::totalHeight() const noexcept {
    return float(rowCount_) * kRowHeight;
}

float TableView::maxScrollX() const noexcept {
    return std::max(0.f, totalWidth() - bounds.width);
}

float TableView::maxScrollY() const noexcept {
    float bodyH = std::max(0.f, bounds.height - kHeaderHeight);
    return std::max(0.f, totalHeight() - bodyH);
}

void TableView::clampScroll() {
    scrollX_ = std::clamp(scrollX_, 0.f, maxScrollX());
    scrollY_ = std::clamp(scrollY_, 0.f, maxScrollY());
}

void TableView::scrollTo(float x, float y) {
    if (std::isfinite(x)) scrollX_ = std::clamp(x, 0.f, maxScrollX());
    if (std::isfinite(y)) scrollY_ = std::clamp(y, 0.f, maxScrollY());
}

std::pair<std::size_t, std::size_t> TableView::visibleRowRange() const noexcept {
    float bodyH = std::max(0.f, bounds.height - kHeaderHeight);
    if (rowCount_ == 0 || bodyH <= 0.f) return {0, 0};
    RectF body{bounds.x, bounds.y + kHeaderHeight, bounds.width, bodyH};
    RectF vis = clippedBounds.empty() ? body : body.intersected(clippedBounds);
    if (vis.empty()) return {0, 0};
    float bodyTop = bounds.y + kHeaderHeight;
    float top = std::max(0.f, (vis.y - bodyTop) + scrollY_);
    float bottom = std::max(0.f, (vis.bottom() - bodyTop) + scrollY_);
    auto first = static_cast<std::size_t>(std::floor(top / kRowHeight));
    auto last = static_cast<std::size_t>(std::ceil(bottom / kRowHeight));
    first = std::min(first, rowCount_);
    last = std::min(last, rowCount_);
    return first < last ? std::pair{first, last} : std::pair<std::size_t, std::size_t>{0, 0};
}

std::pair<std::size_t, std::size_t> TableView::visibleColumnRange() const noexcept {
    if (columns_.empty() || bounds.width <= 0.f) return {0, 0};
    RectF vis = clippedBounds.empty() ? bounds : bounds.intersected(clippedBounds);
    if (vis.empty()) return {0, 0};
    float left = std::max(0.f, (vis.x - bounds.x) + scrollX_);
    float right = std::max(left, (vis.right() - bounds.x) + scrollX_);
    auto itLo = std::upper_bound(colOffsets_.begin() + 1, colOffsets_.end(), left);
    std::size_t first = static_cast<std::size_t>(itLo - (colOffsets_.begin() + 1));
    auto itHi = std::lower_bound(colOffsets_.begin(), colOffsets_.end() - 1, right);
    std::size_t last = static_cast<std::size_t>(itHi - colOffsets_.begin());
    first = std::min(first, columns_.size());
    last = std::min(last, columns_.size());
    return first < last ? std::pair{first, last} : std::pair<std::size_t, std::size_t>{0, 0};
}

RectF TableView::headerCellBounds(std::size_t col) const noexcept {
    if (col >= columns_.size()) return {};
    return {bounds.x + colOffsets_[col] - scrollX_, bounds.y, columns_[col].width, kHeaderHeight};
}

RectF TableView::resizeHandleBounds(std::size_t col) const noexcept {
    if (col >= columns_.size() || !columns_[col].resizable) return {};
    float hdrH = std::min(kHeaderHeight, bounds.height);
    if (hdrH <= 0.f) return {};
    float colRight = bounds.x + colOffsets_[col + 1] - scrollX_;
    RectF handle{colRight - kResizeHandleWidth, bounds.y, kResizeHandleWidth, hdrH};
    RectF hdr{bounds.x, bounds.y, bounds.width, hdrH};
    return handle.intersected(hdr);
}

RectF TableView::rowBounds(std::size_t row) const noexcept {
    if (row >= rowCount_) return {};
    return {bounds.x, bounds.y + kHeaderHeight + float(row) * kRowHeight - scrollY_, bounds.width,
            kRowHeight};
}

void TableView::revealRow(std::size_t row) {
    float bodyH = std::max(0.f, bounds.height - kHeaderHeight);
    if (row >= rowCount_ || bodyH <= 0.f) return;
    float rowTop = float(row) * kRowHeight;
    float rowBot = rowTop + kRowHeight;
    if (rowTop < scrollY_)
        scrollTo(scrollX_, rowTop);
    else if (rowBot > scrollY_ + bodyH)
        scrollTo(scrollX_, rowBot - bodyH);
}

std::size_t TableView::pageRowCount() const noexcept {
    float bodyH = std::max(kRowHeight, bounds.height - kHeaderHeight);
    return std::max<std::size_t>(1, static_cast<std::size_t>(std::floor(bodyH / kRowHeight)));
}

std::size_t TableView::resizeHandleAt(float x, float y) const noexcept {
    if (!contains(clippedBounds, x, y) || y < bounds.y || y >= bounds.y + kHeaderHeight) return kNone;
    auto [lo, hi] = visibleColumnRange();
    for (std::size_t col = lo; col < hi; ++col) {
        if (contains(resizeHandleBounds(col), x, y)) return col;
    }
    return kNone;
}

std::size_t TableView::headerColumnAt(float x, float y) const noexcept {
    if (!contains(clippedBounds, x, y) || y < bounds.y || y >= bounds.y + kHeaderHeight) return kNone;
    auto [lo, hi] = visibleColumnRange();
    for (std::size_t col = lo; col < hi; ++col) {
        if (contains(headerCellBounds(col), x, y)) return col;
    }
    return kNone;
}

std::size_t TableView::rowAt(float x, float y) const noexcept {
    if (!contains(clippedBounds, x, y)) return kNone;
    float relY = y - (bounds.y + kHeaderHeight) + scrollY_;
    if (relY < 0.f || y < bounds.y + kHeaderHeight) return kNone;
    auto row = static_cast<std::size_t>(std::floor(relY / kRowHeight));
    return row < rowCount_ ? row : kNone;
}

void TableView::toggleHeaderSort(std::size_t col) {
    if (col >= columns_.size() || !columns_[col].sortable) return;
    SortOrder next = (sortColumn_ == col) ? nextSortOrder(sortOrder_) : SortOrder::Ascending;
    setSort(col, next);
}

SizeF TableView::measure(float availW, float availH) {
    float w = totalWidth() > 0.f ? std::min(availW > 0.f ? availW : totalWidth(), totalWidth()) : 320.f;
    float natH = kHeaderHeight + std::min(totalHeight(), kRowHeight * 6.f);
    float h = availH > 0.f && std::isfinite(availH) ? std::min(availH, natH) : natH;
    return sized({std::max(120.f, w), std::max(kHeaderHeight + kRowHeight, h)});
}

void TableView::arrange(RectF box) {
    setBounds(box);
    clampScroll();
}

window::CursorShape TableView::cursorShape() const {
    if (!interactive()) return window::CursorShape::Default;
    if (resizingCol_ != kNone) return window::CursorShape::ResizeEW;
    if (!hovered) return window::CursorShape::Default;
    if (hoverResizeCol_ != kNone) return window::CursorShape::ResizeEW;
    const bool sortHdr = hoveredHeader_ < columns_.size() && columns_[hoveredHeader_].sortable;
    return sortHdr || hoveredRow_ != kNone ? window::CursorShape::Pointer
                                           : window::CursorShape::Default;
}

void TableView::paintHeaderCell(Painter& p, UiContext& c, std::size_t col) {
    const auto& t = c.theme;
    RectF cell = headerCellBounds(col);
    if (hovered && col == hoveredHeader_ && columns_[col].sortable) c.fill(p, cell, t.surfaceHover);
    bool showSort = sortColumn_ == col && sortOrder_ != SortOrder::None;
    RectF textBox = inset(cell, 10.f, 0.f);
    if (showSort) textBox.width = std::max(0.f, textBox.width - 20.f);
    c.text(p, textBox, columns_[col].title, t.text, 13.f, false, true);
    if (showSort) {
        RectF iconBox{cell.right() - 22.f, cell.y + (cell.height - 14.f) * 0.5f, 14.f, 14.f};
        auto& mask = sortOrder_ == SortOrder::Ascending ? sortAscMask_ : sortDescMask_;
        if (c.compactDesktop())
            c.drawChevron(p, iconBox, t.accent, sortOrder_ == SortOrder::Ascending ?
                          UiContext::Chevron::Up : UiContext::Chevron::Down);
        else mask.draw(p, c, iconBox, t.accent);
    }
    c.fill(p, {cell.right() - 1.f, cell.y + 6.f, 1.f, std::max(0.f, cell.height - 12.f)}, t.divider);
}

void TableView::paintHeader(Painter& p, UiContext& c) {
    float hdrH = std::min(kHeaderHeight, bounds.height);
    if (hdrH <= 0.f) return;
    RectF hdr{bounds.x, bounds.y, bounds.width, hdrH};
    c.fill(p, hdr, c.theme.surfaceRaised);
    p.pushClip(c.physical(hdr));
    auto [colLo, colHi] = visibleColumnRange();
    for (std::size_t col = colLo; col < colHi; ++col) paintHeaderCell(p, c, col);
    p.popClip();
    c.fill(p, {bounds.x, hdr.bottom() - 1.f, bounds.width, 1.f}, c.theme.borderStrong);
}

bool TableView::fetchCellText(std::size_t row, std::size_t col, std::string& out) {
    auto provider = provider_;
    if (!provider) {
        out.clear();
        return true;
    }
    const std::uint64_t rev = modelRevision_;
    out = provider(row, col);
    return modelRevision_ == rev && col < columns_.size() && row < rowCount_;
}

bool TableView::paintRow(Painter& p, UiContext& c, std::size_t row, std::size_t colLo,
                         std::size_t colHi) {
    if (row >= rowCount_) return false;
    const auto& t = c.theme;
    RectF rbox = rowBounds(row);
    bool selected = row == selectedRow_;
    bool hot = hovered && row == hoveredRow_;
    c.fill(p, rbox, tableRowBg(t, selected, hot, row));
    Color fg = tableRowFg(t, selected);
    std::uint64_t rowHash = 14695981039346656037ull;
    for (std::size_t col = colLo; col < colHi; ++col) {
        if (col >= columns_.size() || col + 1 >= colOffsets_.size()) return false;
        RectF cell{bounds.x + colOffsets_[col] - scrollX_, rbox.y, columns_[col].width, kRowHeight};
        std::string txt;
        if (!fetchCellText(row, col, txt)) return false;
        if (col != colLo) fnv1aByte(rowHash, 0x1fu);
        fnv1aText(rowHash, txt);
        c.text(p, inset(cell, 10.f, 0.f), txt, fg, 13.f, false, true);
    }
    if (ownedRows_.empty()) paintedRowHashes_[row] = rowHash;
    c.fill(p, {rbox.x, rbox.bottom() - 1.f, rbox.width, 1.f}, t.divider);
    return true;
}

void TableView::paintBody(Painter& p, UiContext& c) {
    paintedRowHashes_.clear();
    float bodyH = std::max(0.f, bounds.height - kHeaderHeight);
    if (bodyH <= 0.f) return;
    RectF body{bounds.x, bounds.y + kHeaderHeight, bounds.width, bodyH};
    p.pushClip(c.physical(body));
    auto [rowLo, rowHi] = visibleRowRange();
    auto [colLo, colHi] = visibleColumnRange();
    for (std::size_t row = rowLo; row < rowHi; ++row) {
        if (!paintRow(p, c, row, colLo, colHi)) break;
    }
    p.popClip();
}

void TableView::paintScrollbars(Painter& p, UiContext& c) const {
    float maxY = maxScrollY();
    float bodyH = std::max(0.f, bounds.height - kHeaderHeight);
    if (maxY > 0.f && bodyH > 20.f) {
        float thumbH = std::min(bodyH, std::max(20.f, bodyH * bodyH / totalHeight()));
        float thumbY = bounds.y + kHeaderHeight + (bodyH - thumbH) * (scrollY_ / maxY);
        c.fill(p, {bounds.right() - kScrollbarThickness - 2.f, thumbY, kScrollbarThickness, thumbH},
               c.theme.scrollbar, c.controlRadius(3.f));
    }
    float maxX = maxScrollX();
    if (maxX > 0.f && bounds.width > 20.f) {
        float thumbW = std::min(bounds.width, std::max(20.f, bounds.width * bounds.width / totalWidth()));
        float thumbX = bounds.x + (bounds.width - thumbW) * (scrollX_ / maxX);
        c.fill(p, {thumbX, bounds.bottom() - kScrollbarThickness - 2.f, thumbW, kScrollbarThickness},
               c.theme.scrollbar, c.controlRadius(3.f));
    }
}

void TableView::paint(Painter& p, UiContext& c) {
    c.fill(p, bounds, c.theme.surface, c.controlRadius(6.f));
    paintBody(p, c);
    paintHeader(p, c);
    paintScrollbars(p, c);
    c.outline(p, bounds, c.theme.border, c.controlRadius(6.f));
}

bool TableView::handleBodyClick(const PointerButtonEvent& e) {
    std::size_t row = rowAt(e.x, e.y);
    if (row == kNone) return false;
    WeakRef<TableView> self(*this);
    const std::uint64_t revision = modelRevision_;
    selectRow(row);
    if (!self.alive() || modelRevision_ != revision) return true;
    if (e.clickCount >= 2) rowActivated.emit(row);
    return true;
}

bool TableView::onPointer(const PointerButtonEvent& e, UiContext&) {
    if (e.button != MouseButton::Left) return false;
    if (!e.pressed) {
        bool wasResizing = std::exchange(resizingCol_, kNone) != kNone;
        states.pressed = false;
        return wasResizing;
    }
    if (std::size_t handle = resizeHandleAt(e.x, e.y); handle != kNone) {
        resizingCol_ = handle;
        resizeStartX_ = e.x;
        resizeStartWidth_ = columns_[handle].width;
        states.pressed = true;
        return true;
    }
    if (std::size_t hdr = headerColumnAt(e.x, e.y); hdr != kNone) {
        toggleHeaderSort(hdr);
        return true;
    }
    return handleBodyClick(e);
}

bool TableView::onMove(const PointerMoveEvent& e, UiContext&) {
    if (resizingCol_ != kNone && resizingCol_ < columns_.size()) {
        float nextW = std::max(columns_[resizingCol_].minWidth,
                               resizeStartWidth_ + (e.x - resizeStartX_));
        if (nextW != columns_[resizingCol_].width) {
            columns_[resizingCol_].width = nextW;
            ++modelRevision_;
            rebuildOffsets();
        }
        return true;
    }
    auto prevResize = std::exchange(hoverResizeCol_, resizeHandleAt(e.x, e.y));
    auto prevHdr = std::exchange(hoveredHeader_, hoverResizeCol_ == kNone ? headerColumnAt(e.x, e.y) : kNone);
    auto prevRow = std::exchange(hoveredRow_, rowAt(e.x, e.y));
    return prevResize != hoverResizeCol_ || prevHdr != hoveredHeader_ || prevRow != hoveredRow_;
}

bool TableView::canConsumeScroll(float dx, float dy) const {
    return axisRoom(dx, scrollX_, maxScrollX()) || axisRoom(dy, scrollY_, maxScrollY());
}

bool TableView::onScroll(const ScrollEvent& e, UiContext&) {
    float dx = e.deltaX;
    float dy = e.deltaY;
    if ((e.mods & window::ModShift) && dx == 0.f && dy != 0.f && maxScrollX() > 0.f) {
        dx = dy;
        dy = 0.f;
    }
    float oldX = scrollX_;
    float oldY = scrollY_;
    scrollTo(scrollX_ + dx, scrollY_ + dy);
    return scrollX_ != oldX || scrollY_ != oldY;
}

bool TableView::navigateKey(Key key) {
    if (rowCount_ == 0) return false;
    auto target = computeTableTarget(selectedRow_, rowCount_, pageRowCount(), key);
    if (!target) return false;
    selectRow(*target);
    return true;
}

bool TableView::onKey(const KeyEvent& e, UiContext&) {
    if (e.key == Key::Return && selectedRow_ < rowCount_) {
        rowActivated.emit(selectedRow_);
        return true;
    }
    return navigateKey(e.key);
}

void TableView::onCancel() {
    resizingCol_ = kNone;
    hoverResizeCol_ = kNone;
    hoveredHeader_ = kNone;
    hoveredRow_ = kNone;
    Widget::onCancel();
}

// --- TreeView ---

TreeView::TreeView() : Widget(SemanticRole::Tree) {
    states.focusable = true;
    allowElide = true;
    chevronRightMask_.setProvider("tree/chevron_right",
                                  [](unsigned px) { return icons::render(icons::chevronRight, px); });
    chevronDownMask_.setProvider("tree/chevron_down",
                                 [](unsigned px) { return icons::render(icons::chevronDown, px); });
}

void TreeView::flattenNodes(const std::vector<Node>& nodes, std::size_t depth, std::size_t parentIdx) {
    for (const auto& node : nodes) {
        std::size_t idx = flat_.size();
        flat_.push_back(FlatRow{node.id, node.label, node.detail, depth,
                                !node.children.empty(), node.expanded, parentIdx});
        if (node.expanded && !node.children.empty()) flattenNodes(node.children, depth + 1, idx);
    }
}

void TreeView::rebuildFlat() {
    flat_.clear();
    flattenNodes(roots_, 0, kNone);
    clampScroll();
}

void TreeView::setRoots(std::vector<Node> roots) {
    roots_ = std::move(roots);
    ++modelRevision_;
    rebuildFlat();
    if (!selectedId_.empty() && findFlatIndex(selectedId_) == kNone) {
        selectedId_.clear();
        Widget::value.clear();
    }
}

bool TreeView::setExpanded(std::string_view id, bool expanded) {
    auto* node = findNodeById(roots_, id);
    if (!node || node->children.empty() || node->expanded == expanded) return false;
    node->expanded = expanded;
    ++modelRevision_;
    rebuildFlat();
    return true;
}

bool TreeView::toggleExpanded(std::string_view id) {
    auto* node = findNodeById(roots_, id);
    if (!node || node->children.empty()) return false;
    node->expanded = !node->expanded;
    ++modelRevision_;
    rebuildFlat();
    return true;
}

bool TreeView::isExpanded(std::string_view id) const noexcept {
    const auto* node = findNodeByIdConst(roots_, id);
    return node != nullptr && node->expanded;
}

std::size_t TreeView::findFlatIndex(std::string_view id) const noexcept {
    for (std::size_t i = 0; i < flat_.size(); ++i) {
        if (flat_[i].id == id) return i;
    }
    return kNone;
}

void TreeView::selectFlatIndex(std::size_t index) {
    if (index >= flat_.size()) return;
    bool changed = selectedId_ != flat_[index].id;
    selectedId_ = flat_[index].id;
    Widget::value = selectedId_;
    revealIndex(index);
    if (changed) selectionChanged.emit(selectedId_);
}

void TreeView::selectId(std::string_view id) {
    std::size_t idx = findFlatIndex(id);
    if (idx != kNone) selectFlatIndex(idx);
}

float TreeView::maxScrollY() const noexcept {
    return std::max(0.f, float(flat_.size()) * kRowHeight - bounds.height);
}

void TreeView::clampScroll() {
    scrollY_ = std::clamp(scrollY_, 0.f, maxScrollY());
}

void TreeView::scrollTo(float y) {
    if (std::isfinite(y)) scrollY_ = std::clamp(y, 0.f, maxScrollY());
}

void TreeView::revealIndex(std::size_t index) {
    if (index >= flat_.size() || bounds.height <= 0.f) return;
    float top = float(index) * kRowHeight;
    float bot = top + kRowHeight;
    if (top < scrollY_)
        scrollTo(top);
    else if (bot > scrollY_ + bounds.height)
        scrollTo(bot - bounds.height);
}

std::pair<std::size_t, std::size_t> TreeView::visibleRange() const noexcept {
    if (flat_.empty() || bounds.height <= 0.f) return {0, 0};
    RectF vis = clippedBounds.empty() ? bounds : bounds.intersected(clippedBounds);
    if (vis.empty()) return {0, 0};
    float top = std::max(0.f, (vis.y - bounds.y) + scrollY_);
    float bottom = std::max(0.f, (vis.bottom() - bounds.y) + scrollY_);
    auto first = static_cast<std::size_t>(std::floor(top / kRowHeight));
    auto last = static_cast<std::size_t>(std::ceil(bottom / kRowHeight));
    first = std::min(first, flat_.size());
    last = std::min(last, flat_.size());
    return first < last ? std::pair{first, last} : std::pair<std::size_t, std::size_t>{0, 0};
}

RectF TreeView::rowBounds(std::size_t flatIndex) const noexcept {
    if (flatIndex >= flat_.size()) return {};
    return {bounds.x, bounds.y + float(flatIndex) * kRowHeight - scrollY_, bounds.width, kRowHeight};
}

RectF TreeView::chevronBounds(std::size_t flatIndex) const noexcept {
    if (flatIndex >= flat_.size()) return {};
    RectF r = rowBounds(flatIndex);
    float x = bounds.x + 4.f + float(flat_[flatIndex].depth) * kIndentWidth;
    return {x, r.y + (kRowHeight - 24.f) * 0.5f, 24.f, 24.f};
}

std::size_t TreeView::rowAt(float x, float y) const noexcept {
    if (!contains(clippedBounds, x, y)) return kNone;
    float relY = y - bounds.y + scrollY_;
    if (relY < 0.f) return kNone;
    auto idx = static_cast<std::size_t>(std::floor(relY / kRowHeight));
    return idx < flat_.size() ? idx : kNone;
}

SizeF TreeView::measure(float availW, float availH) {
    float natH = std::max(kRowHeight * 3.f, float(flat_.size()) * kRowHeight);
    float w = availW > 0.f && std::isfinite(availW) ? std::min(availW, 280.f) : 240.f;
    float h = availH > 0.f && std::isfinite(availH) ? std::min(availH, natH) : natH;
    return sized({std::max(120.f, w), std::max(kRowHeight, h)});
}

void TreeView::arrange(RectF box) {
    setBounds(box);
    clampScroll();
}

window::CursorShape TreeView::cursorShape() const {
    if (!interactive()) return window::CursorShape::Default;
    return hovered && hoveredRow_ != kNone ? window::CursorShape::Pointer
                                           : window::CursorShape::Default;
}

void TreeView::paintIndentGuides(Painter& p, UiContext& c, const FlatRow& row, RectF box) const {
    for (std::size_t d = 0; d < row.depth; ++d) {
        float gx = bounds.x + 15.f + float(d) * kIndentWidth;
        c.fill(p, {gx, box.y, 1.f, box.height}, c.theme.divider);
    }
}

void TreeView::paintRow(Painter& p, UiContext& c, std::size_t index) {
    const auto& t = c.theme;
    const auto& row = flat_[index];
    RectF box = rowBounds(index);
    const bool selected = row.id == selectedId_;
    paintTreeRowBackground(p, c, box, selected, hovered && index == hoveredRow_);
    paintIndentGuides(p, c, row, box);
    const Color fg = selected ? ensureContrast(t.onSelection, t.selection) : t.text;
    RectF chev = chevronBounds(index);
    if (row.hasChildren) {
        auto& mask = row.expanded ? chevronDownMask_ : chevronRightMask_;
        if (c.compactDesktop())
            c.drawChevron(p, chev, fg, row.expanded ? UiContext::Chevron::Down : UiContext::Chevron::Right);
        else mask.draw(p, c, inset(chev, 5.f, 5.f), fg);
    }
    const float textX = chev.right() + 4.f;
    const float availW = std::max(0.f, box.right() - textX - 8.f);
    paintTreeRowText(p, c, row, box, textX, availW, fg, selected, t);
}

void TreeView::paint(Painter& p, UiContext& c) {
    c.fill(p, bounds, c.theme.surface, c.controlRadius(6.f));
    auto [lo, hi] = visibleRange();
    for (std::size_t i = lo; i < hi; ++i) paintRow(p, c, i);
    float maxY = maxScrollY();
    if (maxY > 0.f && bounds.height > 20.f) {
        float thumbH = std::min(bounds.height, std::max(20.f, bounds.height * bounds.height /
                                                                  (float(flat_.size()) * kRowHeight)));
        float thumbY = bounds.y + (bounds.height - thumbH) * (scrollY_ / maxY);
        c.fill(p, {bounds.right() - kScrollbarThickness - 2.f, thumbY, kScrollbarThickness, thumbH},
               c.theme.scrollbar, c.controlRadius(3.f));
    }
    c.outline(p, bounds, c.theme.border, c.controlRadius(6.f));
}

void TreeView::activateRow(const std::string& id, bool hasChildren) {
    WeakRef<TreeView> self(*this);
    if (hasChildren) toggleExpanded(id);
    if (!self.alive()) return;
    activated.emit(id);
}

bool TreeView::onPointer(const PointerButtonEvent& e, UiContext&) {
    if (e.button != MouseButton::Left || !e.pressed) return false;
    std::size_t idx = rowAt(e.x, e.y);
    if (idx == kNone) return false;
    std::string id = flat_[idx].id;
    bool hasChildren = flat_[idx].hasChildren;
    WeakRef<TreeView> self(*this);
    if (hasChildren && contains(chevronBounds(idx), e.x, e.y)) {
        toggleExpanded(id);
        if (!self.alive()) return true;
        selectId(id);
        return true;
    }
    selectFlatIndex(idx);
    if (!self.alive()) return true;
    if (e.clickCount >= 2) activateRow(id, hasChildren);
    return true;
}

bool TreeView::onMove(const PointerMoveEvent& e, UiContext&) {
    auto prev = std::exchange(hoveredRow_, rowAt(e.x, e.y));
    return prev != hoveredRow_;
}

bool TreeView::canConsumeScroll(float, float dy) const {
    return axisRoom(dy, scrollY_, maxScrollY());
}

bool TreeView::onScroll(const ScrollEvent& e, UiContext&) {
    float prev = scrollY_;
    scrollTo(scrollY_ + e.deltaY);
    return scrollY_ != prev;
}

bool TreeView::handleHorizontalKey(Key key, std::size_t cur) {
    const auto row = flat_[cur];
    if (key == Key::Right) {
        if (!row.hasChildren) return false;
        if (!row.expanded) return setExpanded(row.id, true);
        if (cur + 1 >= flat_.size()) return false;
        selectFlatIndex(cur + 1);
        return true;
    }
    if (key != Key::Left) return false;
    if (row.hasChildren && row.expanded) return setExpanded(row.id, false);
    if (row.parentFlatIndex == kNone) return false;
    selectFlatIndex(row.parentFlatIndex);
    return true;
}

bool TreeView::handleVerticalKey(Key key, std::size_t cur) {
    std::size_t last = flat_.size() - 1;
    if (key == Key::Home) { selectFlatIndex(0); return true; }
    if (key == Key::End) { selectFlatIndex(last); return true; }
    if (key == Key::Up) {
        selectFlatIndex(cur == kNone ? last : (cur > 0 ? cur - 1 : 0));
        return true;
    }
    if (key == Key::Down) {
        selectFlatIndex(cur == kNone ? 0 : std::min(last, cur + 1));
        return true;
    }
    return false;
}

bool TreeView::onKey(const KeyEvent& e, UiContext&) {
    if (flat_.empty()) return false;
    std::size_t cur = findFlatIndex(selectedId_);
    if (e.key == Key::Return && cur != kNone) {
        activated.emit(flat_[cur].id);
        return true;
    }
    if (handleVerticalKey(e.key, cur)) return true;
    if (cur != kNone) return handleHorizontalKey(e.key, cur);
    return false;
}

void TreeView::onCancel() {
    hoveredRow_ = kNone;
    Widget::onCancel();
}

} // namespace nuski::ui
