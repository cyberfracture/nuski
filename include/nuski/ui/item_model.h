// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/core/task_scope.h>
#include <nuski/ui/data_views.h>
#include <nuski/ui/virtual_list.h>
#include <unordered_map>

namespace nuski::ui {

struct ItemRow {
    std::string key;
    std::vector<std::string> cells;
    std::string parent{};
    std::string_view cell(std::size_t column) const noexcept;
};

enum class ItemChangeKind { Insert, Remove, Move, Update, Page };
// Page changes cover the inclusive range of updated rows, with an empty key.
struct ItemChange {
    ItemChangeKind kind;
    std::string key;
    std::size_t from{}, to{};
};

// An ordered forest. Keys survive reordering, filtering and page loads.
// Insert parents before children. Erasing a parent removes its subtree.
class ItemModel : public WeakAnchor {
public:
    using Keys = std::vector<std::string>;
    using Page = std::vector<std::vector<std::string>>;
    using Loader = std::function<Page(std::stop_token, const Keys&)>;

    const Keys& keys() const noexcept { return order_; }
    std::size_t indexOf(std::string_view key) const noexcept;
    const ItemRow* find(std::string_view key) const noexcept;
    bool insert(ItemRow row, std::size_t index = std::string::npos);
    bool move(std::string_view key, std::size_t destination);
    bool update(std::string_view key, std::vector<std::string> cells);
    bool erase(std::string_view key);
    // Load cells for existing keys. Newer requests, edits and removal win.
    [[nodiscard]] TaskHandle load(std::size_t first, std::size_t count, ThreadPool& pool,
                                  EventLoop& loop, Loader loader, TaskScope::Failure failed);
    KeyedSelectionModel& selection() noexcept { return selection_; }
    Signal<ItemChange> changed;

private:
    struct Record { ItemRow row; std::uint64_t version{}; std::size_t index{}; };
    using Records = std::unordered_map<std::string, Record, KeyedSelectionModel::StringHash,
                                       KeyedSelectionModel::StringEq>;
    Keys order_;
    Records rows_;
    std::uint64_t version_{};
    KeyedSelectionModel selection_;
    TaskScope loads_;
    void reindex(std::size_t first, std::size_t end);
    bool validParent(std::string_view parent) const;
    void applyPage(const Keys&, Page, std::uint64_t);
};

// Keep a binding alive for each view. Sorting and filtering are per binding,
// while the model owns selection. A filter retains ancestors of matching rows.
class ItemBinding : public WeakAnchor {
public:
    using Filter = std::function<bool(const ItemRow&)>;
    using Less = std::function<bool(const ItemRow&, const ItemRow&)>;
    ItemBinding(std::shared_ptr<ItemModel>, TableView&);
    ItemBinding(std::shared_ptr<ItemModel>, TreeView&);
    ItemBinding(std::shared_ptr<ItemModel>, VirtualList&);
    ~ItemBinding();
    void setFilter(Filter);
    void setSort(Less);
    const ItemModel::Keys& keys() const noexcept { return keys_; }

private:
    explicit ItemBinding(std::shared_ptr<ItemModel>);
    void refresh(const ItemChange* change = nullptr);
    void filterKeys();
    void project(const ItemChange*);
    void refreshTable(TableView&, const ItemChange*);
    void refreshList(VirtualList&, const ItemChange*);
    void refreshTree(TreeView&, const ItemChange*);
    void syncSelection();
    void select(const std::string&);
    void sortColumn(std::size_t, SortOrder);
    std::size_t index(std::string_view) const;
    const ItemRow& at(std::size_t) const;
    std::shared_ptr<ItemModel> model_;
    ItemModel::Keys keys_;
    WeakRef<TableView> table_;
    WeakRef<TreeView> tree_;
    WeakRef<VirtualList> list_;
    Filter filter_;
    Less less_;
    bool syncing_{};
    std::vector<ScopedConnection> connections_;
};
} // namespace nuski::ui
