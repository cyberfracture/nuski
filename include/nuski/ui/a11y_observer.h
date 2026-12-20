// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/ui/semantics.h>

#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <vector>

namespace nuski::ui {

enum class A11yUpdateKind {
    Created,
    Removed,
    NameChanged,
    ValueChanged,
    StateChanged,
    BoundsChanged,
    FocusChanged,
    Announcement
};

struct A11yUpdate {
    A11yUpdateKind kind{A11yUpdateKind::Created};
    std::string semanticId;
    SemanticRole role{SemanticRole::Panel};
    std::string name;
    std::string value;
    SemanticStates states{};
    RectF bounds{};
    RectF clippedBounds{};
    bool polite{true};
};

class AccessibilityObserver : public WeakAnchor {
public:
    virtual ~AccessibilityObserver() = default;
    virtual void onUpdates(const std::vector<A11yUpdate>& updates) = 0;
};

class BufferedA11yObserver : public AccessibilityObserver {
public:
    static constexpr std::size_t kDefaultCapacity = 4096;

    explicit BufferedA11yObserver(std::size_t capacity = kDefaultCapacity) noexcept
        : capacity_(capacity == 0 ? 1 : capacity) {}

    void onUpdates(const std::vector<A11yUpdate>& updates) override;
    std::vector<A11yUpdate> drain();
    bool takeOverflowed() noexcept;
    bool overflowed() const noexcept { return overflowed_; }
    std::size_t pendingCount() const noexcept { return queue_.size(); }
    void clear() noexcept {
        queue_.clear();
        overflowed_ = false;
    }

private:
    std::size_t capacity_{kDefaultCapacity};
    std::deque<A11yUpdate> queue_;
    bool overflowed_{false};
};

namespace detail {
struct QueuedA11yBatch {
    std::shared_ptr<const SemanticSnapshot> snapshot;
    SemanticDelta delta;
    std::vector<A11yUpdate> initUpdates;
    std::vector<A11yUpdate> diffUpdates;
    std::vector<std::uint64_t> initTokens;
    std::uint64_t tokenLimit{};
};
} // namespace detail

} // namespace nuski::ui
