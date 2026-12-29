// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <span>
#include <vector>

namespace nuski::richtext {

// Height index for a virtual document. Start with estimates, then replace
// individual extents as pages/blocks are measured. Preserve a scroll anchor
// by adding the change in top(anchor) to the scroll position after an update.
// A zero extent hides a folded block. All coordinates use logical pixels.
class BlockViewport {
public:
    struct Range {
        std::size_t first{}, end{}; // half open
    };

    void reset(std::span<const double> estimates) {
        values_.assign(estimates.begin(), estimates.end());
        tree_.assign(size() + 1, 0);
        for (std::size_t i = 1; i <= size(); ++i) {
            auto& value = values_[i - 1];
            value = valid(value);
            tree_[i] += value;
            if (const auto next = i + step(i); next <= size()) tree_[next] += tree_[i];
        }
    }

    std::size_t size() const noexcept { return values_.size(); }
    double height() const noexcept { return top(size()); }
    double extent(std::size_t index) const noexcept { return index < size() ? values_[index] : 0; }

    // O(log n) point update. Ignore invalid indices and non-finite measurements.
    void measure(std::size_t index, double pixels) noexcept {
        if (index >= size() || !std::isfinite(pixels) || pixels < 0) return;
        const double delta = pixels - values_[index];
        values_[index] = pixels;
        for (auto i = index + 1; i <= size(); i += step(i)) tree_[i] += delta;
    }

    double top(std::size_t index) const noexcept {
        double sum = 0;
        for (auto i = std::min(index, size()); i; i -= step(i)) sum += tree_[i];
        return sum;
    }

    // The first block whose bottom lies strictly after y. Returns size() at EOF.
    std::size_t blockAt(double y) const noexcept {
        y = std::max(0.0, y);
        std::size_t index = 0;
        for (auto bit = std::bit_floor(size()); bit; bit >>= 1) {
            auto next = index + bit;
            if (next <= size() && tree_[next] <= y) {
                index = next;
                y -= tree_[index];
            }
        }
        return index;
    }

    Range visible(double y, double height, double extra = 0) const noexcept {
        extra = valid(extra);
        auto first = blockAt(y - extra);
        double limit = y + height + extra;
        if (!(height > 0) || !(limit > 0)) return {first, first};
        auto end = blockAt(std::nextafter(limit, 0.0));
        return {first, end < size() ? end + 1 : size()};
    }

private:
    static std::size_t step(std::size_t n) noexcept { return n & (~n + 1); }
    static double valid(double x) noexcept { return std::isfinite(x) && x > 0 ? x : 0; }
    std::vector<double> values_, tree_;
};

} // namespace nuski::richtext
