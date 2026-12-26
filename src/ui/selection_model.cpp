// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/ui/selection_model.h>

#include <algorithm>
#include <utility>

namespace nuski::ui {

bool KeyedSelectionModel::isSelected(std::string_view key) const {
    if (key.empty()) return false;
    if (frozen_) return effectiveSelectedCount() != 0 && !excluded_.contains(key);
    return selected_.contains(key);
}

std::size_t KeyedSelectionModel::effectiveSelectedCount() const noexcept {
    if (!frozen_) return selected_.size();
    return total_ - std::min(total_, excluded_.size());
}

void KeyedSelectionModel::replace(KeySet keys, std::string anchor, std::string focus) {
    if (!frozen_ && anchor_ == anchor && focus_ == focus && selected_ == keys) return;
    frozen_ = false;
    total_ = 0;
    excluded_.clear();
    selected_ = std::move(keys);
    anchor_ = std::move(anchor);
    focus_ = std::move(focus);
    selectionChanged.emit();
}

void KeyedSelectionModel::selectOnly(std::string_view key) {
    if (key.empty()) return;
    std::string id(key);
    replace({id}, id, id);
}

void KeyedSelectionModel::toggleKey(std::string_view key) {
    if (key.empty() || (frozen_ && !total_)) return;
    std::string id(key);
    auto& keys = frozen_ ? excluded_ : selected_;
    if (!keys.erase(id)) {
        if (frozen_ && keys.size() == total_) return;
        keys.insert(id);
    }
    anchor_ = focus_ = id;
    selectionChanged.emit();
}

void KeyedSelectionModel::selectRange(std::string_view fromKey, std::string_view toKey,
                                      const std::vector<std::string>& orderedKeys) {
    auto a = std::find(orderedKeys.begin(), orderedKeys.end(), fromKey);
    auto b = std::find(orderedKeys.begin(), orderedKeys.end(), toKey);
    if (a == orderedKeys.end() || b == orderedKeys.end() || a->empty() || b->empty()) return;
    KeySet keys(std::min(a, b), std::max(a, b) + 1);
    keys.erase("");
    replace(std::move(keys), *a, *b);
}

void KeyedSelectionModel::selectAll(const std::vector<std::string>& orderedKeys) {
    KeySet keys;
    std::string first, last;
    for (const auto& key : orderedKeys) {
        if (key.empty()) continue;
        if (keys.empty()) first = key;
        keys.insert(key);
        last = key;
    }
    replace(std::move(keys), std::move(first), std::move(last));
}

void KeyedSelectionModel::copyFrom(const KeyedSelectionModel& other) {
    if (selected_ == other.selected_ && excluded_ == other.excluded_ &&
        anchor_ == other.anchor_ && focus_ == other.focus_ &&
        total_ == other.total_ && frozen_ == other.frozen_) return;
    selected_ = other.selected_;
    excluded_ = other.excluded_;
    anchor_ = other.anchor_;
    focus_ = other.focus_;
    total_ = other.total_;
    frozen_ = other.frozen_;
    selectionChanged.emit();
}

void KeyedSelectionModel::clear() {
    replace({}, {}, {});
}

void KeyedSelectionModel::setSelectAllMode(bool active, std::size_t totalCount) {
    if (!active) {
        if (frozen_) clear();
        return;
    }
    if (frozen_ && total_ == totalCount && excluded_.empty() &&
        anchor_.empty() && focus_.empty()) return;
    total_ = totalCount;
    frozen_ = true;
    selected_.clear();
    excluded_.clear();
    anchor_.clear();
    focus_.clear();
    selectionChanged.emit();
}

void KeyedSelectionModel::reconcile(const std::vector<std::string>& orderedKeys) {
    std::unordered_set<std::string_view> valid(orderedKeys.begin(), orderedKeys.end());
    removeInvalid([&](std::string_view key) { return !valid.contains(key); });
}

void KeyedSelectionModel::removeInvalid(const std::function<bool(std::string_view)>& gone) {
    auto removed = std::erase_if(selected_, gone) + std::erase_if(excluded_, gone);
    if (!anchor_.empty() && gone(anchor_)) {
        anchor_.clear();
        ++removed;
    }
    if (!focus_.empty() && gone(focus_)) {
        focus_.clear();
        ++removed;
    }
    if (removed) selectionChanged.emit();
}

} // namespace nuski::ui
