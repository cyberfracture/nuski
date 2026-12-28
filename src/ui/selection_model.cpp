// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/ui/selection_model.h>

#include <algorithm>
#include <atomic>
#include <utility>

namespace nuski::ui {

// Own a packed, sorted key dictionary independent of any view or model lifetime.
// Copies share the dictionary and only duplicate one membership bit per key.
struct KeyedSelectionModel::CompactKeys {
    std::string data;
    std::vector<std::size_t> offsets{0};

    explicit CompactKeys(std::vector<std::string>& keys) {
        std::sort(keys.begin(), keys.end());
        offsets.reserve(keys.size() + 1);
        const auto end = std::unique(keys.begin(), keys.end());
        for (auto it = keys.begin(); it != end; ++it) {
            data += *it;
            offsets.push_back(data.size());
        }
    }

    std::string_view at(std::size_t i) const {
        return std::string_view(data).substr(offsets[i], offsets[i + 1] - offsets[i]);
    }

    bool operator==(const CompactKeys&) const = default;

    std::size_t find(std::string_view key) const {
        std::size_t lo = 0, hi = offsets.size() - 1;
        while (lo < hi) {
            const auto mid = lo + (hi - lo) / 2;
            if (at(mid) < key) lo = mid + 1;
            else hi = mid;
        }
        return lo + 1 < offsets.size() && at(lo) == key ? lo : std::string::npos;
    }
};

void KeyedSelectionModel::changed() {
    static std::atomic<std::uint64_t> next{1};
    identity_ = next.fetch_add(1, std::memory_order_relaxed);
    ++revision_;
    selectionChanged.emit();
}

bool KeyedSelectionModel::matchesCompact(const CompactKeys& packed, std::size_t count) const {
    return compact_ && count == includedCount_ && selected_.empty() && packed == *compact_;
}

void KeyedSelectionModel::selectCompactRange(std::vector<std::string> keys, bool reverse,
                                             std::size_t universe) {
    std::erase_if(keys, [](const auto& key) { return key.empty(); });
    std::string anchor, focus;
    if (!keys.empty()) {
        anchor = keys.front();
        focus = keys.back();
        if (reverse) std::swap(anchor, focus);
    }
    if (keys.size() <= 4096) {
        KeySet explicitKeys(keys.begin(), keys.end());
        return replace(std::move(explicitKeys), std::move(anchor), std::move(focus), universe);
    }
    auto packed = std::make_shared<CompactKeys>(keys);
    const auto count = packed->offsets.size() - 1;
    if (matchesCompact(*packed, count) && total_ == universe && anchor == anchor_ && focus == focus_) return;
    included_.assign(count, true);
    includedCount_ = count;
    compact_ = std::move(packed);
    frozen_ = false;
    total_ = universe;
    selected_.clear();
    excluded_.clear();
    anchor_ = std::move(anchor);
    focus_ = std::move(focus);
    changed();
}

bool KeyedSelectionModel::isSelected(std::string_view key) const {
    if (key.empty()) return false;
    if (frozen_) return effectiveSelectedCount() != 0 && !excluded_.contains(key);
    if (!compact_) return selected_.contains(key);
    auto i = compact_->find(key);
    return i == std::string::npos ? selected_.contains(key) : included_[i];
}

std::size_t KeyedSelectionModel::effectiveSelectedCount() const noexcept {
    if (!frozen_) return selected_.size() + includedCount_;
    return total_ - std::min(total_, excluded_.size());
}

void KeyedSelectionModel::replace(KeySet keys, std::string anchor, std::string focus, std::size_t universe) {
    if (total_ == universe && !compact_ && !frozen_ && anchor_ == anchor && focus_ == focus && selected_ == keys) return;
    frozen_ = false;
    compact_.reset();
    included_.clear();
    includedCount_ = 0;
    total_ = universe;
    excluded_.clear();
    selected_ = std::move(keys);
    anchor_ = std::move(anchor);
    focus_ = std::move(focus);
    changed();
}

void KeyedSelectionModel::selectOnly(std::string_view key) {
    if (key.empty()) return;
    std::string id(key);
    replace({id}, id, id);
}

bool KeyedSelectionModel::toggleCompact(const std::string& id) {
    if (!compact_) return false;
    const auto i = compact_->find(id);
    if (i == std::string::npos) return false;
    if (included_[i]) --includedCount_;
    else ++includedCount_;
    included_[i] = !included_[i];
    return true;
}

void KeyedSelectionModel::toggleKey(std::string_view key) {
    if (key.empty()) return;
    const std::string id(key);
    if (frozen_) {
        if (!total_) return;
        if (!excluded_.erase(id)) {
            if (excluded_.size() == total_) return;
            excluded_.insert(id);
        }
    } else if (!toggleCompact(id) && !selected_.erase(id)) {
        selected_.insert(id);
    }
    anchor_ = focus_ = id;
    changed();
}

void KeyedSelectionModel::selectRange(std::string_view fromKey, std::string_view toKey,
                                      const std::vector<std::string>& orderedKeys) {
    auto a = std::find(orderedKeys.begin(), orderedKeys.end(), fromKey);
    auto b = std::find(orderedKeys.begin(), orderedKeys.end(), toKey);
    if (a == orderedKeys.end() || b == orderedKeys.end() || a->empty() || b->empty()) return;
    const auto first = std::min(a, b);
    const auto last = std::max(a, b) + 1;
    if (last - first > 4096) return selectCompactRange({first, last}, a > b);
    KeySet keys(first, last);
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
    if (identity_ == other.identity_) {
        // Non-frozen universe edits can change the count without changing selection.
        total_ = other.total_;
        return;
    }
    if (compact_ == other.compact_ && included_ == other.included_ &&
        selected_ == other.selected_ && excluded_ == other.excluded_ &&
        anchor_ == other.anchor_ && focus_ == other.focus_ &&
        total_ == other.total_ && frozen_ == other.frozen_) {
        identity_ = other.identity_;
        return;
    }
    compact_ = other.compact_;
    included_ = other.included_;
    includedCount_ = other.includedCount_;
    selected_ = other.selected_;
    excluded_ = other.excluded_;
    anchor_ = other.anchor_;
    focus_ = other.focus_;
    total_ = other.total_;
    frozen_ = other.frozen_;
    identity_ = other.identity_;
    ++revision_;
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
    compact_.reset();
    included_.clear();
    includedCount_ = 0;
    total_ = totalCount;
    frozen_ = true;
    selected_.clear();
    excluded_.clear();
    anchor_.clear();
    focus_.clear();
    changed();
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
    for (std::size_t i = 0; i < included_.size(); ++i) {
        if (!included_[i] || !gone(compact_->at(i))) continue;
        included_[i] = false;
        --includedCount_;
        ++removed;
    }
    if (removed) changed();
}

void KeyedSelectionModel::onUniverseInserted(std::string_view key) {
    if (!frozen_ && !total_) return;
    if (frozen_) excluded_.emplace(key);
    ++total_;
    if (frozen_) changed();
}

bool KeyedSelectionModel::discard(std::string_view key) {
    const auto i = compact_ ? compact_->find(key) : std::string::npos;
    if (i == std::string::npos || !included_[i]) return false;
    included_[i] = false;
    --includedCount_;
    return true;
}

void KeyedSelectionModel::onUniverseErased(const KeySet& removed) {
    const auto previous = total_;
    total_ -= std::min(total_, removed.size());
    std::size_t edits = frozen_ ? previous - total_ : 0;
    for (const auto& key : removed) {
        edits += selected_.erase(key) + excluded_.erase(key);
        if (discard(key)) ++edits;
    }
    if (removed.contains(anchor_)) {
        anchor_.clear();
        ++edits;
    }
    if (removed.contains(focus_)) {
        focus_.clear();
        ++edits;
    }
    if (edits) changed();
}

} // namespace nuski::ui
