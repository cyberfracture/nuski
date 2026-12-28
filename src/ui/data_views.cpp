// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/ui/data_views.h>
#include "text_metrics.h"
#include "vertical_bar.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <system_error>
#include <utility>

namespace nuski::ui {
namespace {

constexpr float kScrollbarThickness = 6.f;
constexpr std::size_t kMaxExplicitSelectAll = 4096;

// syncSelection consumes the hint synchronously. A no-op emits no signal.
struct ScopedSelectionHint {
    WeakRef<std::size_t> hint;

    ScopedSelectionHint(TableView& table, std::size_t& slot, std::size_t row)
        : hint(table, slot) {
        slot = row;
    }
    ~ScopedSelectionHint() {
        hint.invoke([](std::size_t& slot) { slot = TableView::kNone; });
    }
};

std::size_t indexForKey(std::string_view key, std::size_t count) noexcept {
    if (key.empty() || (key.size() > 1 && key.front() == '0')) return TableView::kNone;
    std::size_t index{};
    const auto end = key.data() + key.size();
    const auto result = std::from_chars(key.data(), end, index);
    if (result.ec != std::errc{} || result.ptr != end || index >= count) return TableView::kNone;
    return index;
}

float minimumColumnWidth(const TableView::Column& col) noexcept {
    if (!col.iconKey.empty() && col.minWidth < 48.f) return std::max(22.f, col.minWidth);
    if (col.resizable && col.sortable) return 48.f;
    return 24.f;
}

bool sameBounds(RectF a, RectF b) noexcept {
    return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
}

bool axisRoom(float delta, double offset, double maxOffset) noexcept {
    if (delta > 0.f) return offset < maxOffset;
    if (delta < 0.f) return offset > 0.f;
    return false;
}

std::size_t boundedRow(double row, std::size_t count) noexcept {
    if (!(row > 0)) return 0;
    return row >= double(count) ? count : std::size_t(row);
}

std::pair<std::size_t, std::size_t> visibleRowsIn(RectF vis, float origin, double offset,
                                                  float stride, std::size_t count) noexcept {
    const double top = double(vis.y) - origin + offset;
    const double bottom = double(vis.bottom()) - origin + offset;
    if (!std::isfinite(top) || !std::isfinite(bottom)) return {0, 0};
    auto first = boundedRow(top / stride, count);
    auto last = boundedRow(std::ceil(bottom / stride), count);
    if (first >= last) return {0, 0};
    return {first, last};
}

bool isContextMenuKey(const KeyEvent& e) noexcept {
    return e.key == Key::F10 && e.mods == window::ModShift;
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
    return (row & 1u) != 0u ? (t.alternateBase != t.surface ? t.alternateBase : t.surfaceSunken)
                            : t.surface;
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

Color lightenedSurface(Color base) noexcept {
    const auto amount = relativeLuminance(base) < 0.5 ? 22 : 12;
    return blend(Color{255, 255, 255, static_cast<std::uint8_t>(amount)}, base);
}

detail::VerticalBar tableVerticalBar(const TableView& table) {
    return {table.bodyBounds(), table.maxScrollY(), table.scrollY()};
}

detail::VerticalBar treeVerticalBar(const TreeView& tree) {
    return {tree.bounds, tree.maxScrollY(), tree.scrollY()};
}

std::string formatRowKey(std::uint64_t hash) {
    char out[21]{};
    std::snprintf(out, sizeof(out), "row:%016llx", static_cast<unsigned long long>(hash));
    return out;
}

void paintTreeRowBackground(Painter& p, UiContext& c, RectF box, bool selected, bool hot) {
    if (selected) {
        c.fill(p, inset(box, 2.f, 1.f), c.theme.selection, c.itemRadius());
    } else if (hot) {
        c.fill(p, inset(box, 2.f, 1.f), c.theme.surfaceHover, c.itemRadius());
    }
}

void paintTreeLabel(Painter& p, UiContext& c, const TreeView::FlatRow& row, RectF box, Color fg) {
    if (box.empty()) return;
    c.text(p, box, row.label, fg, 13.f, false, true, row.bold ? 700 : 400);
}

void paintTreeRowText(Painter& p, UiContext& c, const TreeView::FlatRow& row, RectF area,
                      Color fg, bool selected) {
    if (!row.badgeText.empty() && area.width >= 20.f) {
        const float w = std::min(area.width, std::max(20.f, std::ceil(c.width(row.badgeText, 12.f)) + 12.f));
        const float pillH = std::min(18.f, std::max(0.f, area.height - 6.f));
        RectF pill{area.right() - w, area.y + (area.height - pillH) * 0.5f, w, pillH};
        Color bg = row.badgeAccent ? c.theme.accent : c.theme.surfaceSunken;
        bg.a = 255;
        Color ink = row.badgeAccent ? c.theme.onAccent : c.theme.text;
        ink.a = 255;
        ink = ensureContrast(ink, bg);
        c.fill(p, pill, bg, c.pillRadius(pillH));
        c.text(p, inset(pill, 3.f, 0.f), row.badgeText, ink, 12.f, true, true);
        area.width -= w + 6.f;
    }
    if (!row.detail.empty() && area.width > 80.f) {
        float w = std::min(area.width * 0.4f, c.width(row.detail, 12.f) + 6.f);
        c.text(p, {area.right() - w, area.y, w, area.height}, row.detail,
               selected ? fg : c.theme.textSecondary, 12.f, false, true);
        area.width -= w + 6.f;
    }
    paintTreeLabel(p, c, row, area, fg);
}

using ExpansionMap = std::unordered_map<std::string_view, bool>;

void collectExpansion(const std::vector<TreeView::Node>& nodes, ExpansionMap& states) {
    for (const auto& node : nodes) {
        states.emplace(node.id, node.expanded);
        collectExpansion(node.children, states);
    }
}

void restoreExpansion(std::vector<TreeView::Node>& nodes, const ExpansionMap& states) {
    for (auto& node : nodes) {
        if (auto it = states.find(node.id); it != states.end()) node.expanded = it->second;
        restoreExpansion(node.children, states);
    }
}

} // namespace

bool detail::DragPress::reached(const PointerMoveEvent& event) const {
    return std::hypot(event.x - x, event.y - y) >= 6.f;
}

// --- TableView ---

void TableView::setRowDragProvider(RowDragProvider provider) {
    dragPress_.reset();
    dragProvider_ = std::move(provider);
}

void TableView::startRowDrag(UiContext& ctx) {
    const auto press = std::exchange(dragPress_, std::nullopt);
    if (!currentPress(*press) || !dragProvider_) return;
    auto provider = dragProvider_;
    const auto revision = modelRevision_;
    WeakRef<TableView> self(*this);
    auto payload = provider(press->row);
    if (!payload || !self.alive() || revision != modelRevision_) return;
    if (ctx.captured() != this) return;
    ctx.beginDrag(*this, std::move(*payload));
}

TableView::TableView() : Widget(SemanticRole::Table) {
    states.focusable = true;
    allowElide = true;
    keep(selection_.selectionChanged.connect([this] {
        if (dragPress_ && !dragPress_->deferredKey.empty()) dragPress_.reset();
        syncSelection();
    }));
    chevronRightMask_.setProvider("tree/chevron_right",
                                  [](unsigned px) { return icons::render(icons::chevronRight, px); });
    chevronDownMask_.setProvider("tree/chevron_down",
                                 [](unsigned px) { return icons::render(icons::chevronDown, px); });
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
        if (col.visible) acc += col.width;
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
    TableView::onCancel();
    paintedRowHashes_.clear();
    ++modelRevision_;
    rebuildOffsets();
}

std::vector<ColumnState> TableView::saveColumnState() const {
    std::vector<ColumnState> state;
    state.reserve(columns_.size());
    for (const auto& col : columns_) state.push_back({col.key, col.width, col.visible});
    return state;
}

void TableView::restoreColumnState(const std::vector<ColumnState>& state) {
    for (auto& col : columns_) {
        auto it = std::find_if(state.begin(), state.end(), [&](const auto& item) {
            return item.key == col.key;
        });
        if (it == state.end()) continue;
        if (std::isfinite(it->width)) col.width = std::max(col.minWidth, it->width);
        col.visible = it->visible;
    }
    TableView::onCancel();
    ++modelRevision_;
    paintedRowHashes_.clear();
    rebuildOffsets();
}

void TableView::setHeaderHeight(float height) {
    if (!std::isfinite(height)) return;
    headerHeight_ = std::max(20.f, height);
    ++modelRevision_;
    TableView::onCancel();
    clampScroll();
}

void TableView::setRowHeight(float height) {
    if (!std::isfinite(height)) return;
    rowHeight_ = std::max(20.f, height);
    ++modelRevision_;
    hoveredRow_ = kNone;
    updateRegionHover({});
    clampScroll();
}

void TableView::setHeaderIconProvider(HeaderIconProvider provider) {
    headerIconProvider_ = std::move(provider);
    headerIcons_.clear();
    ++headerIconRevision_;
    ++modelRevision_;
}

void TableView::setGradientHeader(bool enabled) {
    if (gradientHeader_ == enabled) return;
    gradientHeader_ = enabled;
    ++modelRevision_;
}

void TableView::setCellDelegate(CellDelegate delegate) {
    delegate_ = std::move(delegate);
    ++modelRevision_;
}

void TableView::setCellHitProvider(CellHitProvider provider) {
    updateRegionHover({});
    hitProvider_ = std::move(provider);
    ++modelRevision_;
}

void TableView::setRowMetaProvider(RowMetaProvider provider) {
    updateRegionHover({});
    metaProvider_ = std::move(provider);
    ++modelRevision_;
}

void TableView::setTreeColumn(std::size_t col) {
    updateRegionHover({});
    treeColumn_ = col;
    ++modelRevision_;
}

void TableView::setVirtualModel(std::size_t rowCount, CellProvider provider) {
    filteredUniverse_.reset();
    replaceVirtualModel(rowCount, std::move(provider), false);
}

void TableView::replaceVirtualModel(std::size_t rowCount, CellProvider provider, bool deferSelection) {
    ownedRows_.clear();
    paintedRowHashes_.clear();
    rowCount_ = rowCount;
    provider_ = std::move(provider);
    modelChanged(deferSelection);
}

void TableView::setRows(std::vector<std::vector<std::string>> rows) {
    filteredUniverse_.reset();
    ownedRows_ = std::move(rows);
    paintedRowHashes_.clear();
    rowCount_ = ownedRows_.size();
    provider_ = [this](std::size_t row, std::size_t col) -> std::string {
        if (row >= ownedRows_.size() || col >= ownedRows_[row].size()) return {};
        return ownedRows_[row][col];
    };
    modelChanged();
}

void TableView::setRowKeyProvider(RowKeyProvider provider) {
    rowIndexProvider_ = {};
    filteredUniverse_.reset();
    paintedRowHashes_.clear();
    rowKeyProvider_ = std::move(provider);
    modelChanged();
}

void TableView::setRowIndexProvider(std::function<std::size_t(std::string_view)> provider) {
    rowIndexProvider_ = std::move(provider);
    syncSelection();
}

void TableView::rowUpdated(std::size_t row) {
    rowsUpdated(row, row);
}

void TableView::rowsUpdated(std::size_t first, std::size_t last) {
    if (first > last || first >= rowCount_) return;
    if (last >= paintedRowLo_ && first < paintedRowLo_ + paintedRowHashes_.size())
        paintedRowHashes_.clear();
    ++modelRevision_;
    requestFrame();
}

std::string TableView::semanticCellText(std::size_t row, std::size_t col, bool observed) const {
    if (row >= rowCount_ || col >= columns_.size()) return {};
    // Without a reader, unkeyed virtual tables only fetch during painting.
    if (!observed && ownedRows_.empty() && !rowKeyProvider_) return {};
    return keyCellText(row, col);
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
        if (row >= paintedRowLo_ && row - paintedRowLo_ < paintedRowHashes_.size())
            return formatRowKey(paintedRowHashes_[row - paintedRowLo_]);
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
    if (rowKeyProvider_) {
        const auto revision = modelRevision_;
        auto key = selectionKey(row);
        if (revision != modelRevision_) return {};
        if (!key.empty()) return key;
    }
    return contentRowKey(row);
}

void TableView::syncValueString() {
    Widget::value = selectedRow_ < rowCount_ ? std::to_string(selectedRow_) : std::string{};
}

std::string TableView::selectionKey(std::size_t row) const {
    if (row >= rowCount_) return {};
    auto provider = rowKeyProvider_;
    if (!provider) return std::to_string(row);
    // An unavailable server key must never trigger a cell fetch or a fabricated selection.
    try {
        return provider(row);
    } catch (...) {
        return {};
    }
}

std::size_t TableView::findKey(std::string key, std::size_t hint) const {
    if (!rowKeyProvider_) return indexForKey(key, rowCount_);
    if (key.empty()) return kNone;
    const auto revision = modelRevision_;
    if (selectionKey(hint) == key) return hint;
    if (auto lookup = rowIndexProvider_) {
        const auto i = lookup(key);
        return selectionKey(i) == key ? i : kNone;
    }
    const auto [first, last] = ownedRows_.empty() ? visibleRowRange()
                                                 : std::pair{std::size_t{}, rowCount_};
    for (auto i = first; i < last && revision == modelRevision_; ++i) {
        if (selectionKey(i) == key) return i;
    }
    return kNone;
}

std::vector<std::string> TableView::orderedKeys(std::size_t first, std::size_t last) const {
    const auto revision = modelRevision_;
    std::vector<std::string> keys;
    keys.reserve(last - first);
    for (auto i = first; i < last; ++i) {
        keys.push_back(selectionKey(i));
        if (revision != modelRevision_) return {};
    }
    return keys;
}

void TableView::reconcileIndices() {
    setSelectionRows(indexForKey(selection_.anchorKey(), rowCount_),
                     indexForKey(selection_.focusKey(), rowCount_));
    selection_.removeInvalid([this](std::string_view key) {
        return indexForKey(key, rowCount_) == kNone;
    });
}

void TableView::modelChanged(bool deferSelection) {
    dragPress_.reset();
    hoveredRow_ = kNone;
    updateRegionHover({});
    selectionHint_ = kNone;
    ++modelRevision_;
    clampScroll();
    if (deferSelection) return;
    // Pages cannot invalidate off-page server keys or frozen exceptions.
    if (selection_.selectAllActive()) return syncSelection();
    if (selection_.focusKey().empty() && selection_.anchorKey().empty() &&
        !selection_.effectiveSelectedCount()) return;
    if (!rowKeyProvider_) return reconcileIndices();
    if (ownedRows_.empty() && rowCount_) return syncSelection();
    reconcileOwnedKeys();
}

void TableView::reconcileOwnedKeys() {
    const auto revision = modelRevision_;
    auto keys = orderedKeys(0, rowCount_);
    if (revision != modelRevision_) return;
    // Reordering alone does not change the set and won't emit a model signal.
    const auto index = [&](const std::string& key) -> std::size_t {
        if (key.empty()) return kNone;
        auto it = std::find(keys.begin(), keys.end(), key);
        return it == keys.end() ? kNone : std::size_t(it - keys.begin());
    };
    setSelectionRows(index(selection_.anchorKey()), index(selection_.focusKey()));
    selection_.reconcile(keys);
}

void TableView::setSelectionRows(std::size_t anchor, std::size_t focus) {
    anchorRow_ = anchor;
    focusRow_ = focus;
    selectedRow_ = selection_.isSelected(selection_.focusKey()) ? focus : kNone;
    syncValueString();
}

void TableView::syncSelection() {
    const auto revision = modelRevision_;
    const auto hint = std::exchange(selectionHint_, kNone);
    auto focus = findKey(selection_.focusKey(), hint == kNone ? focusRow_ : hint);
    if (revision != modelRevision_) return;
    auto anchor = selection_.anchorKey() == selection_.focusKey()
        ? focus : findKey(selection_.anchorKey(), anchorRow_);
    if (revision != modelRevision_) return;
    const auto previous = selectedRow_;
    setSelectionRows(anchor, focus);
    if (previous != selectedRow_ && selectedRow_ != kNone) selectionChanged.emit(selectedRow_);
}

void TableView::setSelectionMode(SelectionMode mode) {
    if (mode_ == mode) return;
    dragPress_.reset();
    mode_ = mode;
    if (mode != SelectionMode::Single) return;
    if (selectedRow_ != kNone) selectRow(selectedRow_);
    else if (selection_.selectAllActive() && isRowSelected(0)) selectRow(0);
    else clearSelection();
}

bool TableView::isRowSelected(std::size_t row) const {
    if (row >= rowCount_ || selection_.effectiveSelectedCount() == 0) return false;
    return selection_.isSelected(selectionKey(row));
}

void TableView::selectRow(std::size_t row) {
    if (row >= rowCount_) return;
    const auto revision = modelRevision_;
    auto key = selectionKey(row);
    if (modelRevision_ != revision || key.empty()) return;
    revealRow(row);
    ScopedSelectionHint hint(*this, selectionHint_, row);
    if (key == selection_.focusKey() && selection_.effectiveSelectedCount() == 1 && !selection_.selectAllActive() &&
        selection_.isSelected(key) && selection_.anchorKey() == key) return syncSelection();
    selection_.selectOnly(key);
}

void TableView::clearSelection() {
    selection_.clear();
}

void TableView::selectSpan(std::size_t row) {
    const auto anchor = anchorRow_;
    if (anchor >= rowCount_) return selectRow(row);
    auto keys = orderedKeys(std::min(anchor, row), std::max(anchor, row) + 1);
    if (keys.empty()) return;
    const auto& target = row < anchor ? keys.front() : keys.back();
    if (target.empty()) return;
    revealRow(row);
    ScopedSelectionHint hint(*this, selectionHint_, row);
    if (keys.size() > kMaxExplicitSelectAll) {
        if ((row < anchor ? keys.back() : keys.front()) != selection_.anchorKey()) return;
        return selection_.selectCompactRange(std::move(keys), row < anchor);
    }
    selection_.selectRange(selection_.anchorKey(), target, keys);
}

void TableView::applySelection(std::size_t row, std::uint8_t mods) {
    if (mode_ == SelectionMode::Single) return selectRow(row);
    if (mode_ == SelectionMode::Extended && (mods & window::ModShift)) return selectSpan(row);
    if (mode_ != SelectionMode::Multi && !(mods & window::ModCtrl)) return selectRow(row);
    const auto revision = modelRevision_;
    auto key = selectionKey(row);
    if (modelRevision_ != revision || key.empty()) return;
    revealRow(row);
    ScopedSelectionHint hint(*this, selectionHint_, row);
    selection_.toggleKey(key);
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
    return float(double(rowCount_) * rowHeight_);
}

float TableView::maxScrollX() const noexcept {
    return std::max(0.f, totalWidth() - bounds.width);
}

float TableView::maxScrollY() const noexcept {
    return float(maxYExact());
}

double TableView::maxYExact() const noexcept {
    return std::max(0., double(rowCount_) * rowHeight_ - bodyBounds().height);
}

void TableView::clampScroll() {
    scrollXExact_ = std::clamp(scrollXExact_, 0., double(maxScrollX()));
    scrollYExact_ = std::clamp(scrollYExact_, 0., maxYExact());
}

void TableView::scrollTo(float x, float y) {
    scrollExact(x, y == maxScrollY() ? maxYExact() : double(y));
}

void TableView::scrollExact(double x, double y) {
    const double nextX = std::isfinite(x) ? std::clamp(x, 0., double(maxScrollX())) : scrollXExact_;
    const double nextY = std::isfinite(y) ? std::clamp(y, 0., maxYExact()) : scrollYExact_;
    if (nextX == scrollXExact_ && nextY == scrollYExact_) return;
    scrollXExact_ = nextX;
    scrollYExact_ = nextY;
    updateRegionHover({});
    hoveredRow_ = kNone;
}

std::pair<std::size_t, std::size_t> TableView::visibleRowRange() const noexcept {
    const auto body = bodyBounds();
    if (rowCount_ == 0 || body.empty()) return {0, 0};
    RectF vis = clippedBounds.empty() ? body : body.intersected(clippedBounds);
    if (vis.empty()) return {0, 0};
    return visibleRowsIn(vis, body.y, scrollYExact_, rowHeight_, rowCount_);
}

std::pair<std::size_t, std::size_t> TableView::visibleColumnRange() const noexcept {
    if (columns_.empty() || bounds.width <= 0.f) return {0, 0};
    RectF vis = clippedBounds.empty() ? bounds : bounds.intersected(clippedBounds);
    if (vis.empty()) return {0, 0};
    double left = std::max(0., (vis.x - bounds.x) + scrollXExact_);
    double right = std::max(left, (vis.right() - bounds.x) + scrollXExact_);
    auto itLo = std::upper_bound(colOffsets_.begin() + 1, colOffsets_.end(), left);
    std::size_t first = static_cast<std::size_t>(itLo - (colOffsets_.begin() + 1));
    auto itHi = std::lower_bound(colOffsets_.begin(), colOffsets_.end() - 1, right);
    std::size_t last = static_cast<std::size_t>(itHi - colOffsets_.begin());
    first = std::min(first, columns_.size());
    last = std::min(last, columns_.size());
    return first < last ? std::pair{first, last} : std::pair<std::size_t, std::size_t>{0, 0};
}

RectF TableView::headerCellBounds(std::size_t col) const noexcept {
    if (col >= columns_.size() || !columns_[col].visible) return {};
    return {float(bounds.x + (colOffsets_[col] - scrollXExact_)), bounds.y, columns_[col].width, headerHeight_};
}

RectF TableView::resizeHandleBounds(std::size_t col) const noexcept {
    if (col >= columns_.size() || !columns_[col].visible || !columns_[col].resizable) return {};
    float hdrH = std::min(headerHeight_, bounds.height);
    if (hdrH <= 0.f) return {};
    float colRight = float(bounds.x + (colOffsets_[col + 1] - scrollXExact_));
    const float width = columns_[col].width < 48.f
        ? std::min(kResizeHandleWidth, std::max(8.f, columns_[col].width * 0.35f))
        : kResizeHandleWidth;
    RectF handle{colRight - width, bounds.y, width, hdrH};
    RectF hdr{bounds.x, bounds.y, bounds.width, hdrH};
    return handle.intersected(hdr);
}

RectF TableView::bodyBounds() const noexcept {
    return {bounds.x, bounds.y + headerHeight_, bounds.width, std::max(0.f, bounds.height - headerHeight_)};
}

RectF TableView::rowBounds(std::size_t row) const noexcept {
    if (row >= rowCount_) return {};
    return {bounds.x, float(bodyBounds().y + (double(row) * rowHeight_ - scrollYExact_)), bounds.width, rowHeight_};
}

void TableView::revealRow(std::size_t row) {
    const float bodyH = bodyBounds().height;
    if (row >= rowCount_ || bodyH <= 0.f) return;
    double rowTop = double(row) * rowHeight_;
    double rowBot = rowTop + rowHeight_;
    if (rowTop < scrollYExact_)
        scrollExact(scrollXExact_, rowTop);
    else if (rowBot > scrollYExact_ + bodyH)
        scrollExact(scrollXExact_, rowBot - bodyH);
}

std::size_t TableView::pageRowCount() const noexcept {
    return std::max<std::size_t>(1, boundedRow(double(bodyBounds().height) / rowHeight_, rowCount_));
}

std::size_t TableView::resizeHandleAt(float x, float y) const noexcept {
    if (!contains(clippedBounds, x, y) || y < bounds.y || y >= bounds.y + headerHeight_) return kNone;
    auto [lo, hi] = visibleColumnRange();
    for (std::size_t col = lo; col < hi; ++col) {
        if (contains(resizeHandleBounds(col), x, y)) return col;
    }
    return kNone;
}

std::size_t TableView::headerColumnAt(float x, float y) const noexcept {
    if (!contains(clippedBounds, x, y) || y < bounds.y || y >= bounds.y + headerHeight_) return kNone;
    auto [lo, hi] = visibleColumnRange();
    for (std::size_t col = lo; col < hi; ++col) {
        if (contains(headerCellBounds(col), x, y)) return col;
    }
    return kNone;
}

std::size_t TableView::rowAt(float x, float y) const noexcept {
    if (!contains(clippedBounds, x, y)) return kNone;
    const auto body = bodyBounds();
    if (!contains(body, x, y) || contains(tableVerticalBar(*this).track, x, y)) return kNone;
    const double relY = double(y) - body.y + scrollYExact_;
    if (!std::isfinite(relY) || relY < 0) return kNone;
    auto row = boundedRow(relY / rowHeight_, rowCount_);
    return row < rowCount_ ? row : kNone;
}

void TableView::toggleHeaderSort(std::size_t col) {
    if (col >= columns_.size() || !columns_[col].sortable) return;
    SortOrder next = (sortColumn_ == col) ? nextSortOrder(sortOrder_) : SortOrder::Ascending;
    setSort(col, next);
}

SizeF TableView::measure(float availW, float availH) {
    float w = totalWidth() > 0.f ? std::min(availW > 0.f ? availW : totalWidth(), totalWidth()) : 320.f;
    float natH = headerHeight_ + std::min(totalHeight(), rowHeight_ * 6.f);
    float h = availH > 0.f && std::isfinite(availH) ? std::min(availH, natH) : natH;
    return sized({std::max(120.f, w), std::max(headerHeight_ + rowHeight_, h)});
}

void TableView::arrange(RectF box) {
    if (!sameBounds(box, bounds)) hoveredRegion_.reset();
    setBounds(box);
    clampScroll();
}

window::CursorShape TableView::cursorShape() const {
    if (!hovered) hoveredRegion_.reset();
    if (!interactive()) return window::CursorShape::Default;
    if (resizingCol_ != kNone) return window::CursorShape::ResizeEW;
    if (!hovered) return window::CursorShape::Default;
    if (hoverResizeCol_ != kNone) return window::CursorShape::ResizeEW;
    if (hoveredRegion_) return hoveredRegion_->cursor;
    const bool sortHdr = hoveredHeader_ < columns_.size() && columns_[hoveredHeader_].sortable;
    return sortHdr || hoveredRow_ != kNone ? window::CursorShape::Pointer
                                           : window::CursorShape::Default;
}

static void sortChevron(Painter& p, UiContext& c, RectF slot, SortOrder order,
                        IconMask& up, IconMask& down) {
    const bool ascending = order == SortOrder::Ascending;
    if (c.compactMetrics())
        c.drawChevron(p, slot, c.theme.accent, ascending ? UiContext::Chevron::Up : UiContext::Chevron::Down);
    else (ascending ? up : down).draw(p, c, slot, c.theme.accent);
}

void TableView::paintHeaderIcon(Painter& p, UiContext& c, std::string key, RectF box, Color fg) {
    auto& slot = headerIcons_[key];
    if (!slot) {
        slot = std::make_shared<IconMask>();
        auto base = "table/" + std::to_string(nodeId()) + "/" + std::to_string(headerIconRevision_) + "/" + key;
        slot->setProvider(std::move(base), [provider = headerIconProvider_, key](unsigned px) {
            return provider(key, px);
        });
    }
    auto mask = slot; // Keep alive if the provider replaces itself.
    mask->draw(p, c, box, fg);
}

static void paintHeaderSort(Painter& p, UiContext& c, RectF cell, bool showIcon, SortOrder order,
                            IconMask& up, IconMask& down) {
    const float side = showIcon ? 8.f : 14.f;
    const float insetR = showIcon ? 10.f : 22.f;
    RectF sortBox{cell.right() - insetR, cell.y + (cell.height - side) * 0.5f, side, side};
    sortChevron(p, c, sortBox, order, up, down);
}

static bool paintHeaderLabel(Painter& p, UiContext& c, RectF cell, const TableView::Column& col,
                             bool showSort) {
    RectF textBox = inset(cell, 10.f, 0.f);
    if (showSort) textBox.width = std::max(0.f, textBox.width - 20.f);
    c.text(p, textBox, col.title, c.theme.text, 13.f, col.centered, true);
    return true;
}

void TableView::paintHeaderCell(Painter& p, UiContext& c, std::size_t col) {
    const auto& t = c.theme;
    RectF cell = headerCellBounds(col);
    if (cell.empty()) return;
    if (hovered && col == hoveredHeader_ && columns_[col].sortable) c.fill(p, cell, t.surfaceHover);
    const bool showSort = sortColumn_ == col && sortOrder_ != SortOrder::None;
    const bool showIcon = !columns_[col].iconKey.empty() && static_cast<bool>(headerIconProvider_);
    if (showIcon) {
        const auto revision = modelRevision_;
        RectF iconBox{cell.x + (cell.width - 14.f) * 0.5f, cell.y + (cell.height - 14.f) * 0.5f, 14.f, 14.f};
        paintHeaderIcon(p, c, columns_[col].iconKey, iconBox, t.text);
        if (revision != modelRevision_) return;
    } else {
        paintHeaderLabel(p, c, cell, columns_[col], showSort);
    }
    if (showSort) paintHeaderSort(p, c, cell, showIcon, sortOrder_, sortAscMask_, sortDescMask_);
    c.fill(p, {cell.right() - 1.f, cell.y + 6.f, 1.f, std::max(0.f, cell.height - 12.f)}, t.divider);
}

void TableView::paintHeader(Painter& p, UiContext& c) {
    float hdrH = std::min(headerHeight_, bounds.height);
    if (hdrH <= 0.f) return;
    RectF hdr{bounds.x, bounds.y, bounds.width, hdrH};
    const bool sculpted = gradientHeader_ || c.compactDesktop() ||
                          c.style.interfaceStyle == InterfaceStyle::Sculpted ||
                          c.style.interfaceStyle == InterfaceStyle::Desktop;
    if (sculpted)
        c.gradientFill(p, hdr, lightenedSurface(c.theme.surfaceRaised), c.theme.surfaceRaised);
    else c.fill(p, hdr, c.theme.surfaceRaised);
    p.pushClip(c.physical(hdr));
    auto [colLo, colHi] = visibleColumnRange();
    for (std::size_t col = colLo; col < colHi; ++col) paintHeaderCell(p, c, col);
    p.popClip();
    const auto hairline = sculpted ? c.theme.border : c.theme.borderStrong;
    c.fill(p, {bounds.x, hdr.bottom() - 1.f, bounds.width, 1.f}, hairline);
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

RectF TableView::cellBounds(std::size_t row, std::size_t col) const {
    RectF cell = headerCellBounds(col);
    if (cell.empty() || row >= rowCount_) return {};
    return {cell.x, rowBounds(row).y, cell.width, rowHeight_};
}

RectF TableView::treeIndent(RectF cell, TreeRowMeta meta) const {
    const float x = cell.x + float(meta.depth) * TreeView::kIndentWidth;
    return cell.intersected({x, cell.y, 24.f, cell.height});
}

RectF TableView::chevronBounds(std::size_t row) const {
    auto provider = metaProvider_;
    auto cell = cellBounds(row, treeColumn_);
    if (!provider || cell.empty()) return {};
    auto meta = provider(row);
    return meta.hasChildren ? treeIndent(cell, meta) : RectF{};
}

namespace {
bool showsChevron(TreeRowMeta meta, RectF indent) {
    return meta.hasChildren && indent.width >= 14.f;
}

RectF afterIndent(RectF cell, RectF indent) {
    if (indent.empty()) return {};
    return {indent.right(), cell.y, std::max(0.f, cell.right() - indent.right()), cell.height};
}
} // namespace

bool TableView::paintCell(CellPaintContext cell) {
    auto& p = cell.painter;
    auto& c = cell.ctx;
    const auto revision = modelRevision_;
    const Color fg = tableRowFg(c.theme, cell.selected);
    if (metaProvider_ && cell.col == treeColumn_) {
        auto provider = metaProvider_;
        const auto meta = provider(cell.row);
        if (revision != modelRevision_) return false;
        const auto indent = treeIndent(cell.bounds, meta);
        if (showsChevron(meta, indent)) {
            auto& mask = meta.expanded ? chevronDownMask_ : chevronRightMask_;
            mask.draw(p, c, {indent.x + (indent.width - 14.f) / 2.f,
                             indent.y + (indent.height - 14.f) / 2.f, 14.f, 14.f}, fg);
        }
        cell.bounds = afterIndent(cell.bounds, indent);
    }
    if (cell.bounds.empty()) return true;
    if (auto delegate = delegate_) {
        p.pushClip(c.physical(cell.bounds));
        delegate(cell);
        p.popClip();
    } else {
        c.text(p, inset(cell.bounds, 10.f, 0.f), cell.text, fg, 13.f, false, true);
    }
    return revision == modelRevision_;
}

bool TableView::cacheRowHash() const noexcept {
    return ownedRows_.empty() && !rowKeyProvider_;
}

void TableView::saveRowHash(std::size_t row, std::uint64_t hash) {
    if (cacheRowHash() && row - paintedRowLo_ == paintedRowHashes_.size()) paintedRowHashes_.push_back(hash);
}

bool TableView::paintRow(Painter& p, UiContext& c, std::size_t row, std::size_t colLo,
                         std::size_t colHi) {
    const auto& t = c.theme;
    RectF rbox = rowBounds(row);
    const auto revision = modelRevision_;
    bool selected = isRowSelected(row);
    if (revision != modelRevision_) return false;
    bool hot = hovered && row == hoveredRow_;
    c.fill(p, rbox, tableRowBg(t, selected, hot, row));
    const bool focused = states.focused && row == focusRow_;
    const bool hash = cacheRowHash();
    std::uint64_t rowHash = 14695981039346656037ull;
    for (std::size_t col = colLo; col < colHi; ++col) {
        if (!columns_[col].visible) continue;
        RectF cell = cellBounds(row, col);
        std::string txt;
        if (!fetchCellText(row, col, txt)) return false;
        if (hash) {
            if (col != colLo) fnv1aByte(rowHash, 0x1fu);
            fnv1aText(rowHash, txt);
        }
        if (!paintCell({p, c, row, col, cell, selected, hot, focused, txt})) return false;
    }
    saveRowHash(row, rowHash);
    c.fill(p, {rbox.x, rbox.bottom() - 1.f, rbox.width, 1.f}, t.divider);
    return true;
}

void TableView::paintBody(Painter& p, UiContext& c) {
    paintedRowHashes_.clear();
    const auto body = bodyBounds();
    if (body.empty()) return;
    p.pushClip(c.physical(body));
    auto [rowLo, rowHi] = visibleRowRange();
    paintedRowLo_ = rowLo;
    auto [colLo, colHi] = visibleColumnRange();
    for (std::size_t row = rowLo; row < rowHi; ++row) {
        if (!paintRow(p, c, row, colLo, colHi)) break;
    }
    p.popClip();
}

void TableView::paintScrollbars(Painter& p, UiContext& c) const {
    const double maxY = maxYExact();
    const float bodyH = bodyBounds().height;
    if (maxY > 0.f && bodyH > 20.f) {
        if (c.compactDesktop()) {
            tableVerticalBar(*this).paint(p, c, scrollGrab_ >= 0.f);
        } else {
            float thumbH = std::min(bodyH, std::max(20.f, bodyH * bodyH / totalHeight()));
            const double ratio = std::clamp(scrollYExact_ / maxY, 0., 1.);
            float thumbY = float(bounds.y + headerHeight_ + (bodyH - thumbH) * ratio);
            c.fill(p, {bounds.right() - kScrollbarThickness - 2.f, thumbY, kScrollbarThickness, thumbH},
                   c.theme.scrollbar, c.itemRadius(3.f));
        }
    }
    float maxX = maxScrollX();
    if (maxX > 0.f && bounds.width > 20.f) {
        float thumbW = std::min(bounds.width, std::max(20.f, bounds.width * bounds.width / totalWidth()));
        float thumbX = float(bounds.x + (bounds.width - thumbW) * (scrollXExact_ / maxX));
        c.fill(p, {thumbX, bounds.bottom() - kScrollbarThickness - 2.f, thumbW, kScrollbarThickness},
               c.theme.scrollbar, c.itemRadius(3.f));
    }
}

void TableView::paint(Painter& p, UiContext& c) {
    if (!hovered || !interactive()) hoveredRegion_.reset();
    c.fill(p, bounds, c.theme.surface, c.surfaceRadius(6.f));
    paintBody(p, c);
    paintHeader(p, c);
    paintScrollbars(p, c);
    c.outline(p, bounds, c.theme.border, c.surfaceRadius(6.f));
}

void TableView::paintForeground(Painter& p, UiContext& c) {
    if (!hovered || !hoveredRegion_ || hoveredRegion_->tooltip.empty()) return;
    const auto& region = *hoveredRegion_;
    const auto area = bounds.intersected(clippedBounds);
    if (area.empty()) return;
    const float w = std::min(area.width, std::ceil(c.width(region.tooltip, 13.f)) + 16.f);
    const float h = std::min(area.height, 26.f);
    const float below = region.bounds.bottom() + 4.f;
    const float y = below + h <= area.bottom() ? below : region.bounds.y - h - 4.f;
    RectF box{std::clamp(region.bounds.x, area.x, area.x + (area.width - w)),
              std::clamp(y, area.y, area.y + (area.height - h)), w, h};
    Color bg = c.theme.tooltip;
    bg.a = 255;
    Color ink = c.theme.onTooltip;
    ink.a = 255;
    c.fill(p, box, bg, c.surfaceRadius(5.f));
    c.outline(p, box, c.theme.border, c.surfaceRadius(5.f));
    c.text(p, inset(box, 8.f, 0.f), region.tooltip, ensureContrast(ink, bg), 13.f, false, true);
}

TableView::Hit TableView::cellHit(std::size_t row, std::size_t col, RectF cell,
                                  float x, float y) const {
    const auto revision = modelRevision_;
    if (metaProvider_ && col == treeColumn_) {
        auto provider = metaProvider_;
        const auto meta = provider(row);
        if (revision != modelRevision_) return {};
        const auto indent = treeIndent(cell, meta);
        if (showsChevron(meta, indent) && contains(indent, x, y)) return {col, {}, !meta.expanded};
        cell = afterIndent(cell, indent);
    }
    if (!hitProvider_ || !contains(cell, x, y)) return {};
    auto provider = hitProvider_;
    for (auto& region : provider(row, col, cell)) {
        if (contains(region.bounds, x, y)) return {col, std::move(region), {}};
    }
    return {};
}

TableView::Hit TableView::hitAt(std::size_t row, float x, float y) const {
    if (row == kNone || (!metaProvider_ && !hitProvider_)) return {};
    auto [lo, hi] = visibleColumnRange();
    for (auto col = lo; col < hi; ++col) {
        auto cell = cellBounds(row, col);
        if (contains(cell, x, y)) return cellHit(row, col, cell, x, y);
    }
    return {};
}

bool TableView::updateRegionHover(Hit hit) {
    if (!hovered || hit.col == kNone || hit.expand) {
        const bool changed = hoveredRegion_.has_value();
        hoveredRegion_.reset();
        return changed;
    }
    const auto& next = hit.region;
    const bool changed = !hoveredRegion_ || hoveredRegion_->cursor != next.cursor ||
                         hoveredRegion_->tooltip != next.tooltip || hoveredRegion_->id != next.id ||
                         !sameBounds(hoveredRegion_->bounds, next.bounds);
    hoveredRegion_ = std::move(hit.region);
    return changed;
}

std::string TableView::deferredSelectionKey(std::size_t row, const PointerButtonEvent& e) const {
    if (e.clickCount != 1 || e.mods != window::ModNone || mode_ != SelectionMode::Extended ||
        selection_.effectiveSelectedCount() < 2) return {};
    auto key = selectionKey(row);
    if (!selection_.isSelected(key)) return {};
    return key;
}

bool TableView::currentPress(const RowPress& press) const {
    if (press.deferredKey.empty()) return true;
    const auto revision = modelRevision_;
    auto key = selectionKey(press.row);
    return revision == modelRevision_ && key == press.deferredKey && selection_.isSelected(key);
}

void TableView::selectBodyRow(std::size_t row, const PointerButtonEvent& e) {
    WeakRef<TableView> self(*this);
    const auto revision = modelRevision_;
    if (dragProvider_) {
        // Preserve the whole selection until a click can be distinguished from a drag.
        auto key = deferredSelectionKey(row, e);
        if (!self.alive() || revision != modelRevision_) return;
        dragPress_ = RowPress{{row, e.x, e.y}, std::move(key)};
        if (!dragPress_->deferredKey.empty()) return;
    }
    applySelection(row, e.mods);
    if (!self.alive() || revision != modelRevision_) return;
    if (e.mods == window::ModNone && e.clickCount == 2 && selectedRow_ == row)
        rowActivated.emit(row);
}

bool TableView::handleBodyClick(const PointerButtonEvent& e) {
    std::size_t row = rowAt(e.x, e.y);
    if (row == kNone) return false;
    WeakRef<TableView> self(*this);
    const std::uint64_t revision = modelRevision_;
    auto hit = hitAt(row, e.x, e.y);
    if (!self.alive() || modelRevision_ != revision) return true;
    if (hit.expand) {
        rowExpandedChanged.emit(row, *hit.expand);
        return true;
    }
    if (hit.col != kNone) {
        updateRegionHover(hit);
        cellRegionClicked.emit(row, hit.col, std::move(hit.region.id));
        return true;
    }
    selectBodyRow(row, e);
    return true;
}

void TableView::scrollFromVerticalBar(float y) {
    const auto bar = tableVerticalBar(*this);
    const float offset = bar.offsetAt(y, scrollGrab_);
    scrollExact(scrollXExact_, offset == maxScrollY() ? maxYExact() : double(offset));
}

bool TableView::handleVerticalScrollPointer(const PointerButtonEvent& e) {
    if (e.button != MouseButton::Left) return false;
    const auto bar = tableVerticalBar(*this);
    if (!bar.pointer(e, scrollGrab_)) return false;
    if (e.pressed) {
        states.pressed = true;
        scrollFromVerticalBar(e.y);
    } else states.pressed = false;
    return true;
}

bool TableView::releaseBodyPress(const PointerButtonEvent& e) {
    const auto press = std::exchange(dragPress_, std::nullopt);
    const bool wasResizing = std::exchange(resizingCol_, kNone) != kNone;
    states.pressed = false;
    if (handleVerticalScrollPointer(e)) return true;
    if (!press || press->deferredKey.empty()) return wasResizing;
    if (rowAt(e.x, e.y) == press->row && currentPress(*press)) selectRow(press->row);
    return true;
}

bool TableView::onPointer(const PointerButtonEvent& e, UiContext&) {
    if (!e.pressed && e.button == MouseButton::Left) return releaseBodyPress(e);
    dragPress_.reset();
    if (e.button == MouseButton::Right && e.pressed) {
        auto row = rowAt(e.x, e.y);
        if (row == kNone) return false;
        rowContextMenuRequested.emit(row, e.x, e.y);
        return true;
    }
    if (e.button != MouseButton::Left) return false;
    if (handleVerticalScrollPointer(e)) return true;
    hoveredRegion_.reset();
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

bool TableView::onMove(const PointerMoveEvent& e, UiContext& ctx) {
    if (scrollGrab_ >= 0.f) {
        scrollFromVerticalBar(e.y);
        return true;
    }
    if (ctx.captured() != this) dragPress_.reset();
    if (dragPress_ && dragPress_->reached(e)) {
        startRowDrag(ctx);
        return true;
    }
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
    return updateHover(e);
}

bool TableView::updateHover(const PointerMoveEvent& e) {
    auto prevResize = std::exchange(hoverResizeCol_, resizeHandleAt(e.x, e.y));
    auto prevHdr = std::exchange(hoveredHeader_, hoverResizeCol_ == kNone ? headerColumnAt(e.x, e.y) : kNone);
    auto prevRow = std::exchange(hoveredRow_, rowAt(e.x, e.y));
    auto revision = modelRevision_;
    auto hit = hitAt(hoveredRow_, e.x, e.y);
    if (revision != modelRevision_) return true;
    return updateRegionHover(std::move(hit)) || prevResize != hoverResizeCol_ ||
           prevHdr != hoveredHeader_ || prevRow != hoveredRow_;
}

bool TableView::canConsumeScroll(float dx, float dy) const {
    return axisRoom(dx, scrollXExact_, maxScrollX()) || axisRoom(dy, scrollYExact_, maxYExact());
}

bool TableView::onScroll(const ScrollEvent& e, UiContext&) {
    float dx = e.deltaX;
    float dy = e.deltaY;
    if ((e.mods & window::ModShift) && dx == 0.f && dy != 0.f && maxScrollX() > 0.f) {
        dx = dy;
        dy = 0.f;
    }
    double oldX = scrollXExact_;
    double oldY = scrollYExact_;
    scrollExact(scrollXExact_ + dx, scrollYExact_ + dy);
    return scrollXExact_ != oldX || scrollYExact_ != oldY;
}

bool TableView::navigateKey(const KeyEvent& e) {
    if (rowCount_ == 0) return false;
    auto target = computeTableTarget(focusRow_, rowCount_, pageRowCount(), e.key);
    if (!target) return false;
    if (mode_ == SelectionMode::Extended && (e.mods & window::ModShift)) selectSpan(*target);
    else selectRow(*target);
    return true;
}

bool TableView::handleTreeKey(Key key) {
    if (!metaProvider_ || focusRow_ >= rowCount_) return false;
    auto provider = metaProvider_;
    auto revision = modelRevision_;
    auto row = focusRow_;
    const auto meta = provider(row);
    if (modelRevision_ != revision || !meta.hasChildren || meta.expanded == (key == Key::Right))
        return false;
    rowExpandedChanged.emit(row, !meta.expanded);
    return true;
}

void TableView::selectAllRows() {
    if (filteredUniverse_) {
        auto total = selection_.frozenTotalCount();
        if (!total) total = *filteredUniverse_;
        auto keys = orderedKeys(0, rowCount_);
        if (!keys.empty() || !rowCount_) selection_.selectCompactRange(std::move(keys), false, total);
        return;
    }
    if (selection_.selectAllActive()) {
        selection_.setSelectAllMode(true, selection_.frozenTotalCount());
        return;
    }
    if (!rowCount_) return;
    if (ownedRows_.empty() || rowCount_ > kMaxExplicitSelectAll) {
        selection_.setSelectAllMode(true, rowCount_);
        return;
    }
    auto keys = orderedKeys(0, rowCount_);
    if (!keys.empty()) selection_.selectAll(keys);
}

bool TableView::handleModifiedKey(const KeyEvent& e) {
    if (e.key == Key::A && e.mods == window::ModCtrl && mode_ != SelectionMode::Single) {
        selectAllRows();
        return true;
    }
    if (isContextMenuKey(e) && focusRow_ < rowCount_) {
        revealRow(focusRow_);
        auto box = rowBounds(focusRow_);
        rowContextMenuRequested.emit(focusRow_, box.x, box.bottom());
        return true;
    }
    return e.mods == window::ModShift && mode_ == SelectionMode::Extended && navigateKey(e);
}

bool TableView::onKey(const KeyEvent& e, UiContext&) {
    if (!e.pressed) return false;
    if (e.mods != window::ModNone) return handleModifiedKey(e);
    if (e.key == Key::Left || e.key == Key::Right) return handleTreeKey(e.key);
    if (e.key == Key::Return && selectedRow_ < rowCount_) {
        rowActivated.emit(selectedRow_);
        return true;
    }
    return navigateKey(e);
}

void TableView::onCancel() {
    dragPress_.reset();
    scrollGrab_ = -1.f;
    updateRegionHover({});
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
                                !node.children.empty(), node.expanded, parentIdx,
                                node.iconKey, node.badgeText, node.badgeAccent, node.bold,
                                node.draggable, node.droppable, node.separator});
        if (node.expanded && !node.children.empty()) flattenNodes(node.children, depth + 1, idx);
    }
}

void TreeView::rebuildFlat() {
    dragPress_.reset();
    clearDrop();
    hoveredRow_ = kNone;
    flat_.clear();
    flattenNodes(roots_, 0, kNone);
    clampScroll();
}

void TreeView::replaceRoots(std::vector<Node> roots) {
    ExpansionMap expanded;
    collectExpansion(roots_, expanded);
    restoreExpansion(roots, expanded);
    roots_ = std::move(roots);
    ++modelRevision_;
    rebuildFlat();
}

void TreeView::reconcileRoots(std::vector<Node> roots) {
    replaceRoots(std::move(roots));
    if (selectedId_.empty()) return;
    auto* selected = findNodeById(roots_, selectedId_);
    if (selected && !selected->separator) return;
    selectedId_.clear();
    Widget::value.clear();
    selectionChanged.emit({});
}

void TreeView::setNodeIconProvider(NodeIconProvider provider) {
    iconProvider_ = std::move(provider);
    icons_.clear();
    ++iconRevision_;
    ++modelRevision_;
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

void TreeView::selectFlatIndex(std::size_t index, bool reveal) {
    if (index >= flat_.size() || flat_[index].separator) return;
    bool changed = selectedId_ != flat_[index].id;
    selectedId_ = flat_[index].id;
    Widget::value = selectedId_;
    if (reveal) revealIndex(index);
    if (changed) selectionChanged.emit(selectedId_);
}

void TreeView::clearSelection() {
    if (selectedId_.empty()) return;
    selectedId_.clear();
    value.clear();
    selectionChanged.emit({});
}

void TreeView::selectId(std::string_view id) {
    std::size_t idx = findFlatIndex(id);
    if (idx != kNone) selectFlatIndex(idx);
}

void TreeView::setRowHeight(float height) {
    if (!std::isfinite(height)) return;
    rowHeight_ = std::max(18.f, height);
    ++modelRevision_;
    clearDrop();
    hoveredRow_ = kNone;
    clampScroll();
}

float TreeView::maxScrollY() const noexcept {
    return float(maxYExact());
}

double TreeView::maxYExact() const noexcept {
    return std::max(0., double(flat_.size()) * rowHeight_ - bounds.height);
}

void TreeView::clampScroll() {
    scrollYExact_ = std::clamp(scrollYExact_, 0., maxYExact());
}

void TreeView::scrollTo(float y) {
    scrollExact(y == maxScrollY() ? maxYExact() : double(y));
}

void TreeView::scrollExact(double y) {
    if (std::isfinite(y)) scrollYExact_ = std::clamp(y, 0., maxYExact());
}

void TreeView::revealIndex(std::size_t index) {
    if (index >= flat_.size() || bounds.height <= 0.f) return;
    double top = double(index) * rowHeight_;
    double bot = top + rowHeight_;
    if (top < scrollYExact_)
        scrollExact(top);
    else if (bot > scrollYExact_ + bounds.height)
        scrollExact(bot - bounds.height);
}

std::pair<std::size_t, std::size_t> TreeView::visibleRange() const noexcept {
    if (flat_.empty() || bounds.height <= 0.f) return {0, 0};
    RectF vis = clippedBounds.empty() ? bounds : bounds.intersected(clippedBounds);
    if (vis.empty()) return {0, 0};
    return visibleRowsIn(vis, bounds.y, scrollYExact_, rowHeight_, flat_.size());
}

RectF TreeView::rowBounds(std::size_t flatIndex) const noexcept {
    if (flatIndex >= flat_.size()) return {};
    return {bounds.x, float(bounds.y + (double(flatIndex) * rowHeight_ - scrollYExact_)), bounds.width, rowHeight_};
}

RectF TreeView::chevronBounds(std::size_t flatIndex) const noexcept {
    if (flatIndex >= flat_.size()) return {};
    RectF r = rowBounds(flatIndex);
    float x = bounds.x + 4.f + float(flat_[flatIndex].depth) * kIndentWidth;
    const float size = std::min(24.f, rowHeight_);
    return {x, r.y + (rowHeight_ - size) * 0.5f, size, size};
}

std::size_t TreeView::rowAt(float x, float y) const noexcept {
    if (!contains(clippedBounds, x, y)) return kNone;
    double relY = double(y) - bounds.y + scrollYExact_;
    if (!std::isfinite(relY) || relY < 0) return kNone;
    auto idx = boundedRow(relY / rowHeight_, flat_.size());
    return idx < flat_.size() && !flat_[idx].separator ? idx : kNone;
}

SizeF TreeView::measure(float availW, float availH) {
    float natH = std::max(rowHeight_ * 3.f, float(flat_.size()) * rowHeight_);
    float w = availW > 0.f && std::isfinite(availW) ? std::min(availW, 280.f) : 240.f;
    float h = availH > 0.f && std::isfinite(availH) ? std::min(availH, natH) : natH;
    return sized({std::max(120.f, w), std::max(rowHeight_, h)});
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

void TreeView::paintIcon(Painter& p, UiContext& c, std::string key, RectF box, Color fg) {
    auto& slot = icons_[key];
    if (!slot) {
        slot = std::make_shared<IconMask>();
        auto base = "tree/" + std::to_string(nodeId()) + "/" + std::to_string(iconRevision_) + "/" + key;
        slot->setProvider(std::move(base), [provider = iconProvider_, key](unsigned px) {
            return provider(key, px);
        });
    }
    auto mask = slot; // Keep alive if the provider replaces itself.
    mask->draw(p, c, box, fg);
}

static void treeChevron(Painter& p, UiContext& c, RectF slot, Color ink, bool expanded,
                        IconMask& down, IconMask& right) {
    if (c.compactMetrics())
        c.drawChevron(p, slot, ink, expanded ? UiContext::Chevron::Down : UiContext::Chevron::Right);
    else (expanded ? down : right).draw(p, c, inset(slot, 5.f, 5.f), ink);
}

void TreeView::paintRow(Painter& p, UiContext& c, std::size_t index) {
    const auto& t = c.theme;
    const auto& row = flat_[index];
    RectF box = rowBounds(index);
    if (row.separator) {
        c.fill(p, {box.x, box.y + (box.height - 1.f) * 0.5f, box.width, 1.f}, t.divider);
        return;
    }
    const bool selected = row.id == selectedId_;
    paintTreeRowBackground(p, c, box, selected, hovered && index == hoveredRow_);
    paintIndentGuides(p, c, row, box);
    const Color fg = selected ? ensureContrast(t.onSelection, t.selection) : t.text;
    RectF chev = chevronBounds(index);
    if (row.hasChildren)
        treeChevron(p, c, chev, fg, row.expanded, chevronDownMask_, chevronRightMask_);
    float textX = chev.right() + 4.f;
    if (iconProvider_ && !row.iconKey.empty()) {
        const auto revision = modelRevision_;
        paintIcon(p, c, row.iconKey, {textX, box.y + (box.height - 16.f) * 0.5f, 16.f, 16.f}, fg);
        if (revision != modelRevision_) return;
        textX += 22.f;
    }
    const float rightInset = row.badgeText.empty() ? 8.f : 10.f;
    const float availW = std::max(0.f, box.right() - textX - rightInset);
    paintTreeRowText(p, c, row, {textX, box.y, availW, box.height}, fg, selected);
}

void TreeView::paint(Painter& p, UiContext& c) {
    c.fill(p, bounds, c.theme.surface, c.surfaceRadius(6.f));
    auto [lo, hi] = visibleRange();
    const auto revision = modelRevision_;
    for (std::size_t i = lo; i < hi; ++i) {
        paintRow(p, c, i);
        if (revision != modelRevision_) return;
    }
    const double maxY = maxYExact();
    if (maxY > 0.f && bounds.height > 20.f) {
        if (c.compactDesktop()) {
            treeVerticalBar(*this).paint(p, c, scrollGrab_ >= 0.f);
        } else {
            float thumbH = std::min(bounds.height, std::max(20.f, bounds.height * bounds.height /
                                                                      (float(flat_.size()) * rowHeight_)));
            const double ratio = std::clamp(scrollYExact_ / maxY, 0., 1.);
            float thumbY = float(bounds.y + (bounds.height - thumbH) * ratio);
            c.fill(p, {bounds.right() - kScrollbarThickness - 2.f, thumbY, kScrollbarThickness, thumbH},
                   c.theme.scrollbar, c.itemRadius(3.f));
        }
    }
    c.outline(p, bounds, c.theme.border, c.surfaceRadius(6.f));
    paintDropIndicator(p, c);
}

void TreeView::activateRow(const std::string& id, bool hasChildren) {
    WeakRef<TreeView> self(*this);
    if (hasChildren) toggleExpanded(id);
    if (!self.alive()) return;
    activated.emit(id);
}

bool TreeView::onPointer(const PointerButtonEvent& e, UiContext&) {
    dragPress_.reset();
    if (handleVerticalScrollPointer(e)) return true;
    if (!e.pressed) return false;
    std::size_t idx = rowAt(e.x, e.y);
    if (idx == kNone) return false;
    if (e.button == MouseButton::Right) {
        contextMenuRequested.emit(flat_[idx].id, e.x, e.y);
        return true;
    }
    if (e.button != MouseButton::Left) return false;
    return pressNode(idx, e);
}

bool TreeView::pressNode(std::size_t idx, const PointerButtonEvent& e) {
    std::string id = flat_[idx].id;
    bool hasChildren = flat_[idx].hasChildren;
    WeakRef<TreeView> self(*this);
    if (hasChildren && contains(chevronBounds(idx), e.x, e.y)) {
        toggleExpanded(id);
        selectId(id);
        return true;
    }
    if (dragProvider_ && flat_[idx].draggable) dragPress_ = detail::DragPress{idx, e.x, e.y};
    const auto revision = modelRevision_;
    selectFlatIndex(idx);
    if (!self.alive() || revision != modelRevision_) return true;
    if (e.clickCount >= 2) activateRow(id, hasChildren);
    return true;
}

void TreeView::scrollFromVerticalBar(float y) {
    const auto bar = treeVerticalBar(*this);
    scrollTo(bar.offsetAt(y, scrollGrab_));
}

bool TreeView::handleVerticalScrollPointer(const PointerButtonEvent& e) {
    if (e.button != MouseButton::Left) return false;
    const auto bar = treeVerticalBar(*this);
    if (!bar.pointer(e, scrollGrab_)) return false;
    if (e.pressed) {
        states.pressed = true;
        scrollFromVerticalBar(e.y);
    } else states.pressed = false;
    return true;
}

void TreeView::setNodeDragProvider(NodeDragProvider provider) {
    dragPress_.reset();
    dragProvider_ = std::move(provider);
}

void TreeView::startNodeDrag(UiContext& ctx) {
    const auto id = flat_[dragPress_->row].id;
    dragPress_.reset();
    auto provider = dragProvider_;
    const auto revision = modelRevision_;
    WeakRef<TreeView> self(*this);
    auto payload = provider(id);
    if (!payload || !self.alive() || revision != modelRevision_) return;
    if (ctx.captured() != this) return;
    ctx.beginDrag(*this, std::move(*payload));
}

bool TreeView::onMove(const PointerMoveEvent& e, UiContext& ctx) {
    if (scrollGrab_ >= 0.f) {
        scrollFromVerticalBar(e.y);
        return true;
    }
    if (ctx.captured() != this) dragPress_.reset();
    if (dragPress_ && dragPress_->reached(e)) {
        startNodeDrag(ctx);
        return true;
    }
    auto prev = std::exchange(hoveredRow_, rowAt(e.x, e.y));
    return prev != hoveredRow_;
}

bool TreeView::canConsumeScroll(float, float dy) const {
    return axisRoom(dy, scrollYExact_, maxYExact());
}

bool TreeView::onScroll(const ScrollEvent& e, UiContext& ctx) {
    double prev = scrollYExact_;
    scrollExact(scrollYExact_ + e.deltaY);
    if (scrollYExact_ == prev) return false;
    ctx.drag_.refresh(*this);
    return true;
}

bool TreeView::selectFirstChild(std::size_t parent) {
    for (auto i = parent + 1; i < flat_.size() && flat_[i].depth > flat_[parent].depth; ++i) {
        if (flat_[i].parentFlatIndex != parent || flat_[i].separator) continue;
        selectFlatIndex(i);
        return true;
    }
    return false;
}

bool TreeView::handleHorizontalKey(Key key, std::size_t cur) {
    if (cur >= flat_.size()) return false;
    const auto row = flat_[cur];
    if (key == Key::Right) {
        if (!row.hasChildren) return false;
        if (!row.expanded) return setExpanded(row.id, true);
        return selectFirstChild(cur);
    }
    if (key != Key::Left) return false;
    if (row.hasChildren && row.expanded) return setExpanded(row.id, false);
    if (row.parentFlatIndex == kNone) return false;
    selectFlatIndex(row.parentFlatIndex);
    return true;
}

bool TreeView::handleVerticalKey(Key key, std::size_t cur) {
    if (key != Key::Home && key != Key::End && key != Key::Up && key != Key::Down) return false;
    auto target = *computeTableTarget(cur, flat_.size(), 1, key);
    const bool backward = key == Key::Up || key == Key::End;
    while (target < flat_.size() && flat_[target].separator) {
        if (backward) --target;
        else ++target;
    }
    selectFlatIndex(target);
    return true;
}

bool TreeView::onKey(const KeyEvent& e, UiContext&) {
    if (!e.pressed) return false;
    if (flat_.empty()) return false;
    std::size_t cur = selectedId_.empty() ? kNone : findFlatIndex(selectedId_);
    if (isContextMenuKey(e) && cur != kNone) {
        revealIndex(cur);
        auto box = rowBounds(cur);
        contextMenuRequested.emit(selectedId_, box.x, box.bottom());
        return true;
    }
    if (e.key == Key::Return && cur != kNone) {
        activated.emit(flat_[cur].id);
        return true;
    }
    if (handleVerticalKey(e.key, cur)) return true;
    return handleHorizontalKey(e.key, cur);
}

void TreeView::onCancel() {
    dragPress_.reset();
    scrollGrab_ = -1.f;
    clearDrop();
    hoveredRow_ = kNone;
    Widget::onCancel();
}

TreeView::~TreeView() {
    detachLifetime();
    clearDrop();
}

void TreeView::setDropValidator(DropValidator validator) {
    clearDrop();
    validator_ = std::move(validator);
}

void TreeView::setDropHandler(DropHandler handler) {
    clearDrop();
    dropHandler_ = std::move(handler);
}

void TreeView::stopTimer(EventLoop::TimerId& timer) {
    if (timer) dragLoop_->cancelTimer(std::exchange(timer, 0));
}

void TreeView::clearDrop() {
    ++dropRevision_;
    dropTarget_.reset();
    dropAction_ = window::DragAction::None;
    springId_.clear();
    auto* loop = std::exchange(dragLoop_, nullptr);
    const auto spring = std::exchange(springTimer_, 0);
    const auto scroll = std::exchange(scrollTimer_, 0);
    if (spring) loop->cancelTimer(spring);
    if (scroll) loop->cancelTimer(scroll);
}

float TreeView::scrollDirection() const {
    const float top = dragY_ - bounds.y;
    const float bottom = bounds.bottom() - dragY_;
    if (std::min(top, bottom) >= 24.f) return 0.f;
    const float dir = top < bottom ? -1.f : 1.f;
    return canConsumeScroll(0, dir) ? dir : 0.f;
}

void TreeView::startTimer(UiContext& ctx, bool scroll) {
    WeakRef<TreeView> self(*this);
    WeakRef<UiContext> context(ctx);
    auto* loop = ctx.loop;
    const auto revision = dropRevision_;
    auto id = loop->addTimer(scroll ? 50 : 450, scroll, [self, context, scroll] {
        self.invoke([&](TreeView& tree) {
            context.invoke([&](UiContext& c) { tree.timerTick(c, scroll); });
        });
    });
    // Registering a deadline can synchronously notify the host.
    if (!self.alive() || revision != dropRevision_) loop->cancelTimer(id);
    else (scroll ? scrollTimer_ : springTimer_) = id;
}

namespace {
bool collapsedFolder(const TreeView::FlatRow* item) {
    return item && item->hasChildren && !item->expanded;
}
} // namespace

void TreeView::updateTimers(UiContext& ctx, std::size_t row) {
    const auto revision = dropRevision_;
    const auto current = [self = WeakRef<TreeView>(*this), this, revision] {
        return self.alive() && dropRevision_ == revision;
    };
    const auto* item = row == kNone ? nullptr : &flat_[row];
    if (collapsedFolder(item)) {
        if (springId_ != item->id) stopTimer(springTimer_);
        if (!current()) return;
        springId_ = item->id;
        if (!springTimer_) startTimer(ctx, false);
    } else stopTimer(springTimer_);
    if (!current()) return;
    if (!scrollDirection()) stopTimer(scrollTimer_);
    else if (!scrollTimer_) startTimer(ctx, true);
}

void TreeView::timerTick(UiContext& ctx, bool scroll) {
    if (!ctx.isDragging()) ctx.cancelDrag();
    if (!ctx.drag_.hovering(*this) || ctx.loop != dragLoop_) return clearDrop();
    if (scroll) {
        scrollExact(scrollYExact_ + scrollDirection() * rowHeight_ * 0.5f);
    } else {
        springTimer_ = 0;
        const auto row = rowAt(dragX_, dragY_);
        if (row != kNone && flat_[row].id == springId_) setExpanded(springId_, true);
    }
    ctx.drag_.refresh(*this);
}

namespace {
using window::DragAction;

DropPosition dropPosition(float offset, float rowHeight) {
    if (offset < rowHeight * .25f) return DropPosition::AboveItem;
    if (offset >= rowHeight * .75f) return DropPosition::BelowItem;
    return DropPosition::OnItem;
}

DragAction preferredAction(DragAction mask) {
    for (const auto action : {DragAction::Move, DragAction::Copy, DragAction::Link})
        if (window::hasAction(mask, action)) return action;
    return DragAction::None;
}

bool validDropMime(const window::DragMoveEvent& e) {
    return !e.chosenMime || (!e.chosenMime->empty() &&
           std::ranges::find(e.mimeTypes, *e.chosenMime) != e.mimeTypes.end());
}
} // namespace

DragAction TreeView::validateDrop(TreeDropTarget target, const window::DragMoveEvent& e) {
    WeakRef<TreeView> self(*this);
    const auto revision = dropRevision_;
    auto validator = validator_;
    auto choice = validator ? validator(target, e) : preferredAction(e.allowedActions);
    if (!self.alive() || revision != dropRevision_) return DragAction::None;
    if (!validDropMime(e)) {
        dropTarget_.reset();
        dropAction_ = DragAction::None;
        return DragAction::None;
    }
    if (choice == DragAction::None && target.position != DropPosition::OnItem && validator) {
        target.position = DropPosition::OnItem;
        return validateDrop(std::move(target), e);
    }
    if (!window::hasAction(e.allowedActions, choice) || preferredAction(choice) != choice)
        return DragAction::None;
    dropTarget_ = std::move(target);
    dropAction_ = choice;
    return choice;
}

DragAction TreeView::onDragEnter(const window::DragEnterEvent& e, UiContext& ctx) {
    return onDragMove({e.x, e.y, e.mimeTypes, e.allowedActions, e.chosenAction, e.chosenMime}, ctx);
}

DragAction TreeView::onDragMove(const window::DragMoveEvent& e, UiContext& ctx) {
    if (dragLoop_ != ctx.loop) clearDrop();
    const auto revision = ++dropRevision_;
    dropTarget_.reset();
    dropAction_ = DragAction::None;
    if (!dropHandler_) return DragAction::None;
    dragX_ = e.x;
    dragY_ = e.y;
    const auto row = rowAt(e.x, e.y);
    dragLoop_ = ctx.loop;
    WeakRef<TreeView> self(*this);
    if (ctx.loop && ctx.isDragging()) updateTimers(ctx, row);
    if (!self.alive() || revision != dropRevision_) return DragAction::None;
    if (row == kNone || !flat_[row].droppable) return DragAction::None;
    return validateDrop({flat_[row].id, dropPosition(e.y - rowBounds(row).y, rowHeight_)}, e);
}

DragAction TreeView::onDragLeave(UiContext&) {
    clearDrop();
    return DragAction::None;
}

DragAction TreeView::onDragDrop(const window::DragDropEvent& e, UiContext&) {
    auto target = std::move(dropTarget_);
    auto action = dropAction_;
    auto handler = dropHandler_;
    clearDrop();
    const auto row = rowAt(e.x, e.y);
    if (!handler || !target || row == kNone || flat_[row].id != target->targetId ||
        !window::hasAction(e.allowedActions, action)) return DragAction::None;
    handler(*target, e);
    return action;
}

void TreeView::paintDropIndicator(Painter& p, UiContext& c) const {
    if (!dropTarget_) return;
    const auto row = rowAt(dragX_, dragY_);
    if (row == kNone || flat_[row].id != dropTarget_->targetId) return;
    const auto box = rowBounds(row);
    const auto accent = c.theme.accent;
    if (dropTarget_->position == DropPosition::OnItem) {
        Color tint = accent;
        tint.a = 44;
        c.surface(p, inset(box, 2.f, 1.f), tint, c.itemRadius(), accent, 2.f);
        return;
    }
    const float edge = dropTarget_->position == DropPosition::AboveItem ? box.y : box.bottom();
    const float y = std::clamp(edge, bounds.y + 1.f, std::max(bounds.y + 1.f, bounds.bottom() - 1.f));
    c.fill(p, {box.x + 6.f, y - 1.f, std::max(0.f, box.width - 12.f), 2.f}, accent);
    c.fill(p, {box.x + 3.f, y - 3.f, 6.f, 6.f}, accent, c.itemRadius(3.f));
}

} // namespace nuski::ui
