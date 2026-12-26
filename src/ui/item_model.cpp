// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/ui/item_model.h>

namespace nuski::ui {
namespace {
using Keys = ItemModel::Keys;

std::size_t position(const Keys& keys, std::string_view key) {
    const auto it = std::find(keys.begin(), keys.end(), key);
    return it == keys.end() ? std::string::npos : std::size_t(it - keys.begin());
}

struct Guard {
    bool& value;
    bool saved;
    explicit Guard(bool& flag) : value(flag), saved(std::exchange(flag, true)) {}
    ~Guard() { value = saved; }
};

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

bool ItemModel::insert(ItemRow row, std::size_t index) {
    if (index == std::string::npos) index = order_.size();
    if (row.key.empty() || find(row.key) || index > order_.size() || !validParent(row.parent)) return false;
    auto key = row.key;
    rows_.emplace(key, Record{std::move(row), ++version_});
    try {
        order_.insert(order_.begin() + index, key);
    } catch (...) {
        rows_.erase(key);
        throw;
    }
    reindex(index, order_.size());
    changed.emit({ItemChangeKind::Insert, key, std::string::npos, index});
    return true;
}

bool ItemModel::move(std::string_view key, std::size_t destination) {
    auto from = indexOf(key);
    if (from == std::string::npos || destination >= order_.size()) return false;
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
    changed.emit({ItemChangeKind::Update, it->first, i, i});
    return true;
}

bool ItemModel::erase(std::string_view key) {
    if (!find(key)) return false;
    const std::string root(key);
    auto old = indexOf(root);
    KeyedSelectionModel::KeySet removed{root};
    for (const auto& candidate : order_) {
        auto* p = find(candidate);
        while (p && !removed.contains(p->key)) p = find(p->parent);
        if (p) removed.insert(candidate);
    }
    std::erase_if(order_, [&](const auto& id) { return removed.contains(id); });
    for (const auto& id : removed) rows_.erase(id);
    reindex(0, order_.size());
    selection_.reconcile(order_);
    changed.emit({ItemChangeKind::Remove, root, old, std::string::npos});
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
    if (first != std::string::npos) changed.emit({ItemChangeKind::Page, {}, first, last});
}

TaskHandle ItemModel::load(std::size_t first, std::size_t count, ThreadPool& pool,
                           EventLoop& loop, Loader loader, TaskScope::Failure failed) {
    if (first > order_.size() || count > order_.size() - first) throw std::out_of_range("Item page");
    Keys keys(order_.begin() + first, order_.begin() + first + count);
    auto version = ++version_;
    auto work = [keys, loader = std::move(loader)](std::stop_token token, const auto&) {
        auto page = loader(token, keys);
        if (page.size() != keys.size()) throw std::runtime_error("Wrong item page size");
        return page;
    };
    auto done = [weak = WeakRef<ItemModel>(*this), keys, version](Page page) {
        weak.invoke([&](ItemModel& m) { m.applyPage(keys, std::move(page), version); });
    };
    // Distinct ranges can overlap. Per-record versions also handle edits,
    // reordering and delete/reinsert while a worker owns an older key list.
    auto task = loads_.run(pool, loop, {},
                           std::move(work), std::move(done), std::move(failed));
    for (const auto& key : keys) rows_.at(key).version = version;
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

std::size_t ItemBinding::index(std::string_view key) const {
    if (filter_ || less_) return position(keys_, key);
    return model_->indexOf(key);
}
const ItemRow& ItemBinding::at(std::size_t i) const { return *model_->find(keys_.at(i)); }

void ItemBinding::select(const std::string& key) {
    if (syncing_) return;
    if (key.empty()) model_->selection().clear();
    else model_->selection().selectOnly(key);
}

void ItemBinding::syncSelection() {
    Guard guard(syncing_);
    auto& selection = model_->selection();
    auto key = selection.focusKey();
    table_.invoke([&](TableView& v) {
        v.selectionModel().copyFrom(selection);
        v.requestFrame();
    });
    list_.invoke([&](VirtualList& v) {
        v.requestFrame();
        auto i = index(key);
        if (i == std::string::npos) v.clearSelection();
        else if (i != v.currentIndex()) v.select(i);
    });
    tree_.invoke([&](TreeView& v) {
        v.requestFrame();
        if (key == v.selectedId()) return;
        if (index(key) == std::string::npos) v.clearSelection();
        else v.selectId(key);
    });
}

void ItemBinding::filterKeys() {
    KeyedSelectionModel::KeySet keep;
    for (const auto& key : keys_) {
        auto* row = model_->find(key);
        if (!filter_(*row)) continue;
        while (row && keep.insert(row->key).second) row = model_->find(row->parent);
    }
    std::erase_if(keys_, [&](const auto& key) { return !keep.contains(key); });
}

void ItemBinding::project(const ItemChange* change) {
    if (change && !filter_ && !less_) {
        if (change->kind == ItemChangeKind::Update) return;
        if (change->kind == ItemChangeKind::Insert) {
            keys_.insert(keys_.begin() + change->to, change->key);
            return;
        }
        if (change->kind == ItemChangeKind::Move) return moveKey(keys_, change->from, change->to);
    }
    keys_ = model_->keys();
    if (filter_) filterKeys();
    if (less_) std::stable_sort(keys_.begin(), keys_.end(), [&](const auto& a, const auto& b) {
        return less_(*model_->find(a), *model_->find(b));
    });
}

void ItemBinding::refresh(const ItemChange* change) {
    Guard guard(syncing_);
    table_.invoke([&](TableView& v) { refreshTable(v, change); });
    list_.invoke([&](VirtualList& v) { refreshList(v, change); });
    tree_.invoke([&](TreeView& v) { refreshTree(v, change); });
}

void ItemBinding::refreshTable(TableView& v, const ItemChange* change) {
    if (change && change->kind == ItemChangeKind::Update && !filter_ && !less_)
        return v.rowUpdated(change->to);
    auto first = v.visibleRowRange().first;
    auto key = first < keys_.size() ? keys_[first] : std::string{};
    float inset = v.scrollY() - float(first) * v.rowHeight();
    project(change);
    v.setVirtualModel(keys_.size(), [self = WeakRef<ItemBinding>(*this)](auto row, auto col) {
        std::string result;
        self.invoke([&](auto& b) { if (row < b.keys_.size()) result = b.at(row).cell(col); });
        return result;
    });
    syncSelection();
    auto i = index(key);
    if (i != std::string::npos) v.scrollTo(v.scrollX(), float(i) * v.rowHeight() + inset);
}

void ItemBinding::refreshList(VirtualList& v, const ItemChange* change) {
    auto first = v.visibleRange().first;
    auto key = first < keys_.size() ? keys_[first] : std::string{};
    auto top = v.itemBounds(first).y;
    project(change);
    if (change && change->kind == ItemChangeKind::Update && !filter_ && !less_) {
        const auto& row = at(change->to);
        return v.updateItem(change->to, std::string(row.cell(0)), std::string(row.cell(1)));
    }
    std::vector<VirtualList::Item> items;
    items.reserve(keys_.size());
    for (const auto& id : keys_) {
        const auto& row = *model_->find(id);
        items.push_back({id, std::string(row.cell(0)), std::string(row.cell(1))});
    }
    v.setItems(std::move(items));
    syncSelection();
    auto i = index(key);
    if (i != std::string::npos) v.scrollTo(v.offset() + v.itemBounds(i).y - top);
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
    auto first = v.visibleRange().first;
    auto key = first < v.visibleRowCount() ? v.visibleRows()[first].id : std::string{};
    auto inset = v.scrollY() - float(first) * v.rowHeight();
    project(change);
    Branches branches;
    for (const auto& id : keys_) {
        auto* row = model_->find(id);
        branches[row->parent].push_back(row);
    }
    v.reconcileRoots(branch(branches, {}));
    syncSelection();
    for (std::size_t i = 0; i < v.visibleRowCount(); ++i)
        if (v.visibleRows()[i].id == key) v.scrollTo(float(i) * v.rowHeight() + inset);
}
} // namespace nuski::ui
