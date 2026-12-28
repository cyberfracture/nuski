// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/core/signal.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace nuski::ui {

enum class SelectionMode { Single, Multi, Extended };

// Keys are unique and nonempty. In frozen mode the caller owns the universe
// of keys. Only exceptions are stored, never a list of unloaded rows.
class KeyedSelectionModel {
public:
    struct StringHash {
        using is_transparent = void;
        std::size_t operator()(std::string_view key) const noexcept {
            return std::hash<std::string_view>{}(key);
        }
    };
    using StringEq = std::equal_to<>;
    using KeySet = std::unordered_set<std::string, StringHash, StringEq>;

    const std::string& anchorKey() const noexcept { return anchor_; }
    const std::string& focusKey() const noexcept { return focus_; }
    std::uint64_t revision() const noexcept { return revision_; }
    bool isSelected(std::string_view key) const;
    // Explicit keys only. For compact spans use isSelected() and effectiveSelectedCount().
    const KeySet& selectedKeys() const noexcept { return selected_; }
    void selectOnly(std::string_view key);
    void toggleKey(std::string_view key);
    void selectRange(std::string_view fromKey, std::string_view toKey,
                     const std::vector<std::string>& orderedKeys);
    void selectAll(const std::vector<std::string>& orderedKeys);
    void clear();
    void copyFrom(const KeyedSelectionModel& source);

    void setSelectAllMode(bool active, std::size_t totalCount);
    bool selectAllActive() const noexcept { return frozen_; }
    std::size_t frozenTotalCount() const noexcept { return total_; }
    const KeySet& excludedKeys() const noexcept { return excluded_; }
    std::size_t effectiveSelectedCount() const noexcept;
    // Supply the full surviving key set, not just the visible page.
    void reconcile(const std::vector<std::string>& orderedKeys);

    Signal<> selectionChanged;

private:
    friend class TableView;
    friend class ItemModel;
    struct CompactKeys;
    void selectCompactRange(std::vector<std::string> keys, bool reverse, std::size_t universe = 0);
    bool toggleCompact(const std::string& id);
    void onUniverseInserted(std::string_view key);
    void onUniverseErased(const KeySet& removed);
    void changed();
    bool discard(std::string_view key);
    std::uint64_t revision_{}, identity_{};
    std::shared_ptr<const CompactKeys> compact_;
    std::vector<bool> included_;
    std::size_t includedCount_{};
    void removeInvalid(const std::function<bool(std::string_view)>& gone);
    void replace(KeySet keys, std::string anchor, std::string focus, std::size_t universe = 0);
    bool matchesCompact(const CompactKeys&, std::size_t count) const;
    KeySet selected_, excluded_;
    std::string anchor_, focus_;
    std::size_t total_{};
    bool frozen_{};
};

} // namespace nuski::ui
