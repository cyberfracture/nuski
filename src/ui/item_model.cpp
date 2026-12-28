// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/ui/item_model.h>
#include <array>
#include <limits>

namespace nuski::ui {
namespace {
using Keys = ItemModel::Keys;

struct Guard {
    WeakRef<bool> flag;
    bool saved;
    Guard(ItemBinding& owner, bool& value) : flag(owner, value), saved(std::exchange(value, true)) {}
    ~Guard() { flag.invoke([&](bool& value) { value = saved; }); }
};

struct ScrollAnchor {
    std::array<std::string, 4> candidates;
    std::size_t first{std::string::npos};
    double insetPx{};

    template<class KeyAt>
    ScrollAnchor(const Widget& view, std::pair<std::size_t, std::size_t> range, std::size_t count,
                 double inset, KeyAt keyAt) {
        if (view.bounds.empty() || view.clippedBounds.empty() || range.first >= range.second) return;
        first = range.first;
        insetPx = inset;
        std::size_t slot = 0;
        for (auto i : {first, first + 1, first + 2, first - 1})
            if (i < count) candidates[slot++] = keyAt(i);
    }

    template<class Find>
    std::size_t resolve(std::size_t count, Find find) const {
        if (first == std::string::npos || !count) return std::string::npos;
        for (const auto& key : candidates) {
            if (key.empty()) break;
            auto pos = find(key);
            if (pos < count) return pos;
        }
        return std::min(first, count - 1);
    }
};

VirtualList::Item listItem(const ItemRow& row) {
    return {row.key, std::string(row.cell(0)), std::string(row.cell(1))};
}

void moveKey(Keys& keys, std::size_t from, std::size_t to) {
    auto key = std::move(keys[from]);
    keys.erase(keys.begin() + from);
    keys.insert(keys.begin() + to, std::move(key));
}
} // namespace

std::string_view ItemRow::cell(std::size_t column) const noexcept {
    return column < cells.size() ? std::string_view(cells[column]) : std::string_view{};
}

const ItemRow* ItemModel::find(std::string_view key) const noexcept {
    auto it = rows_.find(key);
    return it == rows_.end() ? nullptr : &it->second.row;
}

std::size_t ItemModel::indexOf(std::string_view key) const noexcept {
    auto it = rows_.find(key);
    return it == rows_.end() ? std::string::npos : it->second.index;
}

void ItemModel::reindex(std::size_t first, std::size_t end) {
    for (auto i = first; i < end; ++i) rows_.at(order_[i]).index = i;
}

bool ItemModel::validParent(std::string_view parent) const {
    for (unsigned depth = 0; !parent.empty(); ++depth) {
        const auto* row = find(parent);
        if (!row || depth >= 127) return false;
        parent = row->parent;
    }
    return true;
}

void ItemModel::linkChild(const ItemRow& row) {
    if (row.parent.empty()) return;
    childrenByParent_[row.parent].insert(row.key);
    ++rows_.at(row.parent).childCount;
}

void ItemModel::unlinkChild(const ItemRow& row) {
    if (row.parent.empty()) return;
    auto it = childrenByParent_.find(row.parent);
    if (it == childrenByParent_.end()) return;
    if (it->second.erase(row.key)) --rows_.at(row.parent).childCount;
    if (it->second.empty()) childrenByParent_.erase(it);
}

bool ItemModel::insert(ItemRow row, std::size_t index) {
    if (index == std::string::npos) index = order_.size();
    if (row.key.empty() || find(row.key) || index > order_.size() || !validParent(row.parent)) return false;
    auto key = row.key;
    auto it = rows_.emplace(key, Record{std::move(row), ++version_, index, nextRowId_++}).first;
    try {
        linkChild(it->second.row);
        order_.insert(order_.begin() + index, key);
    } catch (...) {
        unlinkChild(it->second.row);
        rows_.erase(it);
        throw;
    }
    reindex(index, order_.size());
    ++changeEpoch_;
    WeakRef<ItemModel> self(*this);
    selection_.onUniverseInserted(key);
    if (self.alive()) changed.emit({ItemChangeKind::Insert, key, std::string::npos, index});
    return true;
}

bool ItemModel::move(std::string_view key, std::size_t destination) {
    auto from = indexOf(key);
    if (from == std::string::npos || destination >= order_.size()) return false;
    if (from == destination) return true;
    ++changeEpoch_;
    moveKey(order_, from, destination);
    reindex(std::min(from, destination), std::max(from, destination) + 1);
    changed.emit({ItemChangeKind::Move, order_[destination], from, destination});
    return true;
}

bool ItemModel::update(std::string_view key, std::vector<std::string> cells) {
    auto it = rows_.find(key);
    if (it == rows_.end()) return false;
    it->second.row.cells = std::move(cells);
    it->second.version = ++version_;
    auto i = it->second.index;
    ++changeEpoch_;
    changed.emit({ItemChangeKind::Update, it->first, i, i});
    return true;
}

void ItemModel::collect(const Record& record, KeyedSelectionModel::KeySet& removed,
                        std::size_t& minRemoved) const {
    removed.insert(record.row.key);
    minRemoved = std::min(minRemoved, record.index);
    if (!record.childCount) return;
    for (const auto& child : childrenByParent_.at(record.row.key))
        collect(rows_.at(child), removed, minRemoved);
}

bool ItemModel::erase(std::string_view key) {
    auto it = rows_.find(key);
    if (it == rows_.end()) return false;
    const auto root = it->first;
    const auto old = it->second.index;
    auto minRemoved = old;
    KeyedSelectionModel::KeySet removed;
    collect(it->second, removed, minRemoved);
    unlinkChild(it->second.row);
    auto first = order_.begin() + minRemoved;
    if (removed.size() == 1) order_.erase(first);
    else order_.erase(std::remove_if(first, order_.end(), [&](const auto& id) {
        return removed.contains(id);
    }), order_.end());
    ++eraseEpoch_;
    ++changeEpoch_;
    for (const auto& id : removed) {
        if (rows_.at(id).childCount) childrenByParent_.erase(id);
        rows_.erase(id);
    }
    reindex(minRemoved, order_.size());
    WeakRef<ItemModel> self(*this);
    selection_.onUniverseErased(removed);
    if (self.alive()) changed.emit({ItemChangeKind::Remove, root, old, std::string::npos});
    return true;
}

void ItemModel::applyPage(const Keys& keys, Page page, std::uint64_t version) {
    auto first = std::string::npos;
    std::size_t last{};
    for (std::size_t i = 0; i < keys.size(); ++i) {
        auto it = rows_.find(keys[i]);
        if (it == rows_.end() || it->second.version != version) continue;
        auto& record = it->second;
        record.row.cells = std::move(page[i]);
        record.version = ++version_;
        first = std::min(first, record.index);
        last = std::max(last, record.index);
    }
    if (first == std::string::npos) return;
    ++changeEpoch_;
    changed.emit({ItemChangeKind::Page, {}, first, last});
}

TaskHandle ItemModel::load(std::size_t first, std::size_t count, ThreadPool& pool,
                           EventLoop& loop, Loader loader, TaskScope::Failure failed) {
    return load(first, count, pool, loop, std::move(loader), std::move(failed), {});
}

TaskHandle ItemModel::load(std::size_t first, std::size_t count, ThreadPool& pool,
                           EventLoop& loop, Loader loader, TaskScope::Failure failed,
                           std::string_view supersedeKey) {
    if (first > order_.size() || count > order_.size() - first) throw std::out_of_range("Item page");
    auto keys = std::make_shared<const Keys>(order_.begin() + first, order_.begin() + first + count);
    auto version = ++version_;
    auto work = [keys, loader = std::move(loader)](TaskStopToken token, const auto&) {
        auto page = loader(token, *keys);
        if (page.size() != keys->size()) throw std::runtime_error("Wrong item page size");
        return page;
    };
    auto done = [weak = WeakRef<ItemModel>(*this), keys, version](Page page) {
        weak.invoke([&](ItemModel& m) { m.applyPage(*keys, std::move(page), version); });
    };
    // Distinct ranges can overlap. Per-record versions also handle edits,
    // reordering and delete/reinsert while a worker owns an older key list.
    WeakRef<ItemModel> self(*this);
    auto task = loads_.run(pool, loop, std::string(supersedeKey),
                           std::move(work), std::move(done), std::move(failed));
    if (!self.alive()) return task;
    // Requesting stop may synchronously run a callback that edits the model.
    for (const auto& key : *keys) {
        auto it = rows_.find(key);
        if (it != rows_.end() && it->second.version < version) it->second.version = version;
    }
    return task;
}

ItemBinding::ItemBinding(std::shared_ptr<ItemModel> model) : model_(std::move(model)) {
    if (!model_) throw std::invalid_argument("Missing item model");
    auto self = WeakRef<ItemBinding>(*this);
    connections_.push_back(model_->changed.connect(self, [](auto& b, const ItemChange& c) { b.refresh(&c); }));
    connections_.push_back(model_->selection().selectionChanged.connect(self, [](auto& b) { b.syncSelection(); }));
}

ItemBinding::~ItemBinding() { detachLifetime(); }

ItemBinding::ItemBinding(std::shared_ptr<ItemModel> model, TableView& view) : ItemBinding(std::move(model)) {
    table_ = WeakRef<TableView>(view);
    auto self = WeakRef<ItemBinding>(*this);
    view.setRowKeyProvider([self](std::size_t i) {
        std::string result;
        self.invoke([&](auto& b) { if (i < b.keys_.size()) result = b.keys_[i]; });
        return result;
    });
    view.setRowIndexProvider([self](std::string_view key) {
        auto i = std::string::npos;
        self.invoke([&](auto& b) { i = b.index(key); });
        return i;
    });
    connections_.push_back(view.selectionModel().selectionChanged.connect(self, [](auto& b) {
        if (!b.syncing_) b.table_.invoke([&](auto& v) { b.model_->selection().copyFrom(v.selectionModel()); });
    }));
    connections_.push_back(view.sortChanged.connect(self, [](auto& b, auto column, auto order) {
        b.sortColumn(column, order);
    }));
    sortColumn(view.sortColumn(), view.sortOrder());
}

ItemBinding::ItemBinding(std::shared_ptr<ItemModel> model, VirtualList& view) : ItemBinding(std::move(model)) {
    list_ = WeakRef<VirtualList>(view);
    auto self = WeakRef<ItemBinding>(*this);
    connections_.push_back(view.selectionChanged.connect(self, [](auto& b, const auto& key) { b.select(key); }));
    connections_.push_back(view.reorderRequested.connect(self, [](auto& b, auto key, auto before) {
        if (b.less_ || b.filter_) return;
        auto next = before.empty() ? b.keys_.size() : b.index(before);
        if (b.index(key) < next) --next;
        b.model_->move(key, next);
    }));
    refresh();
}

ItemBinding::ItemBinding(std::shared_ptr<ItemModel> model, TreeView& view) : ItemBinding(std::move(model)) {
    tree_ = WeakRef<TreeView>(view);
    connections_.push_back(view.selectionChanged.connect(WeakRef<ItemBinding>(*this),
        [](auto& b, const auto& key) { b.select(key); }));
    refresh();
}

void ItemBinding::setFilter(Filter filter) {
    filter_ = std::move(filter);
    refresh();
}

void ItemBinding::setSort(Less less) {
    less_ = std::move(less);
    refresh();
}

void ItemBinding::sortColumn(std::size_t column, SortOrder order) {
    if (order == SortOrder::None) return setSort({});
    setSort([column, order](const ItemRow& a, const ItemRow& b) {
        auto comparison = a.cell(column).compare(b.cell(column));
        return order == SortOrder::Ascending ? comparison < 0 : comparison > 0;
    });
}

constexpr std::uint32_t kEmptyPos = std::numeric_limits<std::uint32_t>::max();

std::size_t positionTableCapacity(std::size_t count) noexcept {
    constexpr std::size_t kHalf = std::size_t(-1) >> 1;
    const std::size_t target = count < kHalf ? count * 2 + 1 : std::size_t(-1);
    std::size_t cap = 16;
    while (cap < target && cap <= kHalf) cap <<= 1;
    return cap;
}

void insertPosition(std::vector<std::uint32_t>& table, const Keys& keys, std::size_t index) {
    const std::string_view key = keys[index];
    if (key.empty() || table.empty()) return;
    const std::size_t mask = table.size() - 1;
    std::size_t slot = std::hash<std::string_view>{}(key) & mask;
    while (table[slot] != kEmptyPos && keys[table[slot]] != key) slot = (slot + 1) & mask;
    table[slot] = static_cast<std::uint32_t>(index);
}

void ItemBinding::rebuildIndex() const {
    indexValid_ = true;
    if (keys_.empty() || keys_.size() >= kEmptyPos) {
        std::vector<std::uint32_t>{}.swap(positions_);
        return;
    }
    const std::size_t cap = positionTableCapacity(keys_.size());
    if (positions_.capacity() > cap * 4) std::vector<std::uint32_t>(cap, kEmptyPos).swap(positions_);
    else positions_.assign(cap, kEmptyPos);
    for (std::size_t i = 0; i < keys_.size(); ++i) insertPosition(positions_, keys_, i);
}

std::size_t ItemBinding::index(std::string_view key) const {
    if (key.empty()) return std::string::npos;
    if (!filter_ && !less_) return model_->indexOf(key);
    if (!indexValid_) rebuildIndex();
    if (positions_.empty()) return std::string::npos;
    const std::size_t mask = positions_.size() - 1;
    std::size_t slot = std::hash<std::string_view>{}(key) & mask;
    while (positions_[slot] != kEmptyPos) {
        const auto idx = positions_[slot];
        if (keys_[idx] == key) return idx;
        slot = (slot + 1) & mask;
    }
    return std::string::npos;
}

const ItemRow& ItemBinding::at(std::size_t i) const { return model_->rows_.at(keys_.at(i)).row; }

void ItemBinding::select(const std::string& key) {
    if (syncing_) return;
    if (key.empty()) model_->selection().clear();
    else model_->selection().selectOnly(key);
}

void ItemBinding::syncListSelection(VirtualList& v, const std::string& key) {
    v.requestFrame();
    auto i = index(key);
    if (i != std::string::npos) return v.select(i, false);
    if (key.empty()) return v.clearSelection();
    v.desiredKey_ = key;
    v.current_ = VirtualList::none;
    v.value.clear();
}

void ItemBinding::syncSelection(bool remap) {
    // Structural changes notify selection listeners before the projection is updated.
    if (projectedEpoch_ != model_->changeEpoch_) return;
    Guard guard(*this, syncing_);
    auto& selection = model_->selection();
    syncedRevision_ = selection.revision();
    auto key = selection.focusKey();
    const auto table = table_;
    if (table.invoke([&](TableView& v) {
        v.requestFrame();
        const auto before = v.selectionModel().revision();
        v.selectionModel().copyFrom(selection);
        // Only a changed selection remaps rows through its synchronous signal.
        if (remap && table.alive() && v.selectionModel().revision() == before) v.syncSelection();
    })) return;
    if (list_.invoke([&](VirtualList& v) { syncListSelection(v, key); })) return;
    tree_.invoke([&](TreeView& v) {
        v.requestFrame();
        if (index(key) == std::string::npos) return v.clearSelection();
        if (key == v.selectedId()) return;
        auto i = v.findFlatIndex(key);
        if (i == TreeView::kNone) return v.clearSelection();
        v.selectFlatIndex(i, false);
    });
}

void ItemBinding::filterKeys() {
    keys_.clear();
    if (model_->childrenByParent_.empty()) {
        for (const auto& id : model_->keys())
            if (filter_(*model_->find(id))) keys_.push_back(id);
        return;
    }
    KeyedSelectionModel::KeySet keep;
    for (const auto& key : model_->keys()) {
        auto* row = model_->find(key);
        if (!filter_(*row)) continue;
        while (row && keep.insert(row->key).second) row = model_->find(row->parent);
    }
    for (const auto& key : model_->keys())
        if (keep.contains(key)) keys_.push_back(key);
}

bool ItemBinding::projectDirect(const ItemChange& change) {
    indexValid_ = false;
    switch (change.kind) {
    case ItemChangeKind::Update:
    case ItemChangeKind::Page:
        return false;
    case ItemChangeKind::Insert:
        keys_.insert(keys_.begin() + change.to, change.key);
        break;
    case ItemChangeKind::Move:
        moveKey(keys_, change.from, change.to);
        break;
    case ItemChangeKind::Remove:
        if (keys_.size() == model_->keys().size() + 1) keys_.erase(keys_.begin() + change.from);
        else std::erase_if(keys_, [&](const auto& key) { return !model_->find(key); });
        break;
    }
    return true;
}

// Equal sort keys retain their order in the model, including across page merges.
bool ItemBinding::precedes(const ItemRow& a, const ItemRow& b) const {
    if (less_) {
        if (less_(a, b)) return true;
        if (less_(b, a)) return false;
    }
    return model_->indexOf(a.key) < model_->indexOf(b.key);
}

bool ItemBinding::fits(std::size_t i) const {
    if (!less_) return true;
    if (i && precedes(at(i), at(i - 1))) return false;
    return i + 1 == keys_.size() || !precedes(at(i + 1), at(i));
}

void ItemBinding::mergePage(const ItemChange& change, std::vector<const ItemRow*>& page) {
    if (less_) std::stable_sort(page.begin(), page.end(), [&](auto* a, auto* b) {
        return less_(*a, *b);
    });
    std::vector<const ItemRow*> merged;
    merged.reserve(keys_.size() + page.size());
    auto next = page.begin();
    for (const auto& key : keys_) {
        const auto& record = model_->rows_.at(key);
        if (record.index >= change.from && record.index <= change.to) continue;
        while (next != page.end() && precedes(**next, record.row)) merged.push_back(*next++);
        merged.push_back(&record.row);
    }
    merged.insert(merged.end(), next, page.end());
    keys_.resize(merged.size());
    for (std::size_t i = 0; i < merged.size(); ++i) keys_[i] = merged[i]->key;
    indexValid_ = false;
}

bool ItemBinding::projectPage(const ItemChange& change) {
    bool stable = true;
    std::vector<const ItemRow*> page;
    page.reserve(change.to - change.from + 1);
    for (auto i = change.from; i <= change.to; ++i) {
        auto* row = model_->find(model_->keys()[i]);
        bool keep = !filter_ || filter_(*row);
        if (keep) page.push_back(row);
        auto pos = index(row->key);
        if (keep != (pos != std::string::npos)) stable = false;
        if (stable && keep && !fits(pos)) stable = false;
    }
    if (!stable) mergePage(change, page);
    return !stable;
}

bool ItemBinding::project(const ItemChange* change) {
    projectedEpoch_ = model_->changeEpoch_;
    if (change && !filter_ && !less_) return projectDirect(*change);
    if (change && model_->childrenByParent_.empty() &&
        (change->kind == ItemChangeKind::Update || change->kind == ItemChangeKind::Page))
        return projectPage(*change);

    rebuildProjection();
    return true;
}

void ItemBinding::rebuildProjection() {
    indexValid_ = false;
    if (!filter_ && !less_) std::vector<std::uint32_t>{}.swap(positions_);
    if (filter_) filterKeys();
    else keys_ = model_->keys();
    if (!less_) return;
    std::vector<const ItemRow*> rows;
    rows.reserve(keys_.size());
    for (const auto& key : keys_) rows.push_back(model_->find(key));
    std::stable_sort(rows.begin(), rows.end(), [&](auto* a, auto* b) { return less_(*a, *b); });
    for (std::size_t i = 0; i < rows.size(); ++i) keys_[i] = rows[i]->key;
}

void ItemBinding::refresh(const ItemChange* change) {
    Guard guard(*this, syncing_);
    if (change && projectedEpoch_ == model_->changeEpoch_) return;
    // A nested edit can overtake the outer notification. Reproject once in that case.
    if (projectedEpoch_ + 1 != model_->changeEpoch_) change = nullptr;
    if (table_.invoke([&](TableView& v) { refreshTable(v, change); })) return;
    if (list_.invoke([&](VirtualList& v) { refreshList(v, change); })) return;
    tree_.invoke([&](TreeView& v) { refreshTree(v, change); });
}

void ItemBinding::updateTablePage(TableView& v, const ItemChange& change) {
    if (!filter_ && !less_) return v.rowsUpdated(change.from, change.to);
    auto first = std::string::npos;
    std::size_t last = 0;
    for (auto i = change.from; i <= change.to; ++i) {
        auto pos = index(model_->keys()[i]);
        if (pos == std::string::npos) continue;
        first = std::min(first, pos);
        last = std::max(last, pos);
    }
    v.rowsUpdated(first, last);
}

void ItemBinding::refreshTable(TableView& v, const ItemChange* change) {
    const auto range = v.visibleRowRange();
    ScrollAnchor anchor(v, range, keys_.size(), v.scrollYExact_ - double(range.first) * v.rowHeight(),
                        [&](auto i) -> const auto& { return keys_[i]; });
    if (!project(change)) {
        updateTablePage(v, *change);
        // An earlier change listener may have selected a row during delivery.
        if (syncedRevision_ != model_->selection().revision()) syncSelection();
        return;
    }
    v.filteredUniverse_ = filter_ ? std::optional(model_->keys().size()) : std::nullopt;
    WeakRef<ItemBinding> self(*this);
    v.replaceVirtualModel(keys_.size(), [self](auto row, auto col) {
        std::string result;
        self.invoke([&](auto& b) {
            if (row >= b.keys_.size()) return;
            if (auto* item = b.model_->find(b.keys_[row])) result = item->cell(col);
        });
        return result;
    }, true);
    auto i = anchor.resolve(keys_.size(), [&](const auto& key) { return index(key); });
    if (i != std::string::npos) v.scrollExact(v.scrollXExact_, double(i) * v.rowHeight() + anchor.insetPx);
    syncSelection(true);
}

void ItemBinding::updateListPage(VirtualList& v, const ItemChange& change) {
    if (!filter_ && !less_) {
        std::vector<VirtualList::Item> page;
        constexpr std::size_t batch = 256;
        page.reserve(std::min(batch, change.to - change.from + 1));
        for (auto first = change.from; first <= change.to; first += page.size()) {
            page.clear();
            const auto count = std::min(batch, change.to - first + 1);
            for (std::size_t i = 0; i < count; ++i) page.push_back(listItem(at(first + i)));
            v.updateRange(first, page);
        }
        return;
    }
    for (auto i = change.from; i <= change.to; ++i) {
        auto pos = index(model_->keys()[i]);
        if (pos == std::string::npos) continue;
        const auto& row = at(pos);
        v.updateItem(pos, std::string(row.cell(0)), std::string(row.cell(1)));
    }
}

// Permute surviving items in place. Only newly visible keys need new cell strings.
void ItemBinding::reorderList(VirtualList& v) {
    auto& items = v.items_;
    auto before = v.before_ < items.size() ? items[v.before_].key : std::string{};
    const bool append = v.before_ == items.size();
    if (items.size() < keys_.size()) items.resize(keys_.size());
    for (std::size_t i = 0; i < items.size(); ++i) {
        auto dest = index(items[i].key);
        while (dest < keys_.size() && dest != i && items[dest].key != items[i].key) {
            std::swap(items[i], items[dest]);
            dest = index(items[i].key);
        }
    }
    items.resize(keys_.size());
    for (std::size_t i = 0; i < items.size(); ++i)
        if (items[i].key != keys_[i]) items[i] = listItem(at(i));
    v.remapItems(std::move(before), append);
}

void ItemBinding::patchList(VirtualList& v, const ItemChange& change) {
    if (!filter_ && !less_) {
        if (change.kind == ItemChangeKind::Insert) return v.spliceItems(change.to, 0, {listItem(at(change.to))});
        if (change.kind == ItemChangeKind::Move) return v.moveItem(change.from, change.to);
        if (change.kind == ItemChangeKind::Remove && v.items().size() == keys_.size() + 1)
            return v.spliceItems(change.from, 1, {});
    }
    reorderList(v);
    if (change.kind == ItemChangeKind::Page || change.kind == ItemChangeKind::Update)
        updateListPage(v, change);
}

void ItemBinding::refreshList(VirtualList& v, const ItemChange* change) {
    const auto range = v.visibleRange();
    ScrollAnchor anchor(v, range, keys_.size(), v.offsetExact_ - v.itemTop(range.first),
                        [&](auto i) -> const auto& { return keys_[i]; });
    const bool reordering = projectedEpoch_ == model_->changeEpoch_ && projectedEpoch_ != 0;
    if (!project(change)) {
        updateListPage(v, *change);
        if (syncedRevision_ != model_->selection().revision()) syncSelection();
        return;
    }
    if (change) patchList(v, *change);
    else if (reordering) reorderList(v);
    else {
        std::vector<VirtualList::Item> items;
        items.reserve(keys_.size() + keys_.size() / 16);
        for (const auto& id : keys_) items.push_back(listItem(*model_->find(id)));
        v.setItems(std::move(items));
    }
    auto i = anchor.resolve(keys_.size(), [&](const auto& key) { return index(key); });
    if (i != std::string::npos) v.scrollExact(v.itemTop(i) + anchor.insetPx);
    syncSelection();
}

namespace {
using Branches = std::unordered_map<std::string, std::vector<const ItemRow*>>;
std::vector<TreeView::Node> branch(const Branches& branches, const std::string& key) {
    std::vector<TreeView::Node> nodes;
    auto it = branches.find(key);
    if (it == branches.end()) return nodes;
    for (auto* row : it->second) {
        TreeView::Node node;
        node.id = row->key;
        node.label = row->cell(0);
        node.detail = row->cell(1);
        node.children = branch(branches, row->key);
        node.expanded = true;
        nodes.push_back(std::move(node));
    }
    return nodes;
}
} // namespace

void ItemBinding::refreshTree(TreeView& v, const ItemChange* change) {
    const auto range = v.visibleRange();
    ScrollAnchor anchor(v, range, v.visibleRowCount(), v.scrollYExact_ - double(range.first) * v.rowHeight(),
                        [&](auto i) -> const auto& { return v.visibleRows()[i].id; });
    project(change);
    Branches branches;
    for (const auto& id : keys_) {
        auto* row = model_->find(id);
        branches[row->parent].push_back(row);
    }
    v.replaceRoots(branch(branches, {}));
    auto i = anchor.resolve(v.visibleRowCount(), [&](const auto& key) { return v.findFlatIndex(key); });
    if (i != std::string::npos) v.scrollExact(double(i) * v.rowHeight() + anchor.insetPx);
    syncSelection();
}
} // namespace nuski::ui
