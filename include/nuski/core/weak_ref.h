// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <utility>

namespace nuski {

template<class T>
class WeakRef;

class WeakAnchor {
    struct State {
        std::recursive_mutex mutex;
        // Odd generations are live, even generations are detached.
        std::atomic<std::uint64_t> generation{1};
    };

public:
    WeakAnchor() = default;
    WeakAnchor(const WeakAnchor&) = delete;
    WeakAnchor& operator=(const WeakAnchor&) = delete;
    ~WeakAnchor() { detachLifetime(); }

    // Call before tearing down any state that a weak callback can access.
    void detachLifetime() noexcept {
        std::lock_guard lock(state_->mutex);
        const auto generation = state_->generation.load(std::memory_order_relaxed);
        if (generation % 2 != 0) {
            state_->generation.store(generation + 1, std::memory_order_release);
        }
    }

    // Reuse a detached anchor after the new target has been initialized.
    void attachLifetime() {
        std::lock_guard lock(state_->mutex);
        const auto generation = state_->generation.load(std::memory_order_relaxed);
        if (generation % 2 != 0) {
            return;
        }
        if (generation == std::numeric_limits<std::uint64_t>::max() - 1) {
            throw std::overflow_error("WeakAnchor generation exhausted");
        }
        state_->generation.store(generation + 1, std::memory_order_release);
    }

private:
    template<class T>
    friend class WeakRef;

    const std::shared_ptr<State> state_ = std::make_shared<State>();
};

template<class T>
class WeakRef {
public:
    WeakRef() = default;
    explicit WeakRef(T& target) : WeakRef(target, target) {}
    WeakRef(const WeakAnchor& anchor, T& target) noexcept
        : state_(anchor.state_), target_(std::addressof(target)),
          generation_(anchor.state_->generation.load(std::memory_order_acquire)) {}

    // An observation only. Use invoke() to access the target.
    [[nodiscard]] bool alive() const noexcept {
        const auto state = state_.lock();
        return state && matches(*state);
    }

    // Synchronizes with detachLifetime(). The callback may detach or destroy
    // the target on this thread, and must then stop using the target reference.
    template<class Fn>
    bool invoke(Fn&& fn) const {
        const auto state = state_.lock();
        if (!state) {
            return false;
        }
        std::lock_guard lock(state->mutex);
        if (!matches(*state)) {
            return false;
        }
        std::invoke(std::forward<Fn>(fn), *target_);
        return true;
    }

private:
    bool matches(const WeakAnchor::State& state) const noexcept {
        return generation_ % 2 != 0 &&
               state.generation.load(std::memory_order_acquire) == generation_;
    }

    std::weak_ptr<WeakAnchor::State> state_;
    T* target_ = nullptr;
    std::uint64_t generation_ = 0;
};

} // namespace nuski
