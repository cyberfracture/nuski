// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <stdexcept>
#include <utility>
#include <vector>

#include <nuski/core/weak_ref.h>

namespace nuski {

class ScopedConnection {
public:
    using Id = std::uint64_t;

    ScopedConnection() = default;
    ScopedConnection(const ScopedConnection&) = delete;
    ScopedConnection& operator=(const ScopedConnection&) = delete;

    ScopedConnection(ScopedConnection&& other) noexcept { swap(other); }

    ScopedConnection& operator=(ScopedConnection&& other) noexcept {
        ScopedConnection previous(std::move(other));
        swap(previous);
        return *this;
    }

    ~ScopedConnection() { disconnect(); }

    void disconnect() noexcept {
        auto disconnect = std::exchange(disconnect_, nullptr);
        id_ = 0;
        if (disconnect) {
            disconnect();
        }
    }

    [[nodiscard]] Id id() const noexcept { return id_; }

private:
    template<class... Args>
    friend class Signal;

    ScopedConnection(Id id, std::function<void()> disconnect)
        : id_(id), disconnect_(std::move(disconnect)) {}

    void swap(ScopedConnection& other) noexcept {
        std::swap(id_, other.id_);
        disconnect_.swap(other.disconnect_);
    }

    Id id_ = 0;
    std::function<void()> disconnect_;
};

// Connect, disconnect and emit on the owning thread. Value arguments are copied
// for each slot, so every slot receives the same emission.
template<class... Args>
class Signal {
    using Callback = std::function<void(Args...)>;
    using Id = ScopedConnection::Id;

    struct Slot {
        Id id;
        std::shared_ptr<Callback> callback;
    };

    struct State {
        void compact() {
            if (emitting_depth_ == 0 && hasTombstones) {
                std::erase_if(slots, [](const Slot& slot) { return !slot.callback; });
                hasTombstones = false;
            }
        }

        void disconnect(Id id) {
            const auto it = std::lower_bound(slots.begin(), slots.end(), id,
                [](const Slot& slot, Id sought) { return slot.id < sought; });
            if (it != slots.end() && it->id == id) {
                auto removed = std::move(it->callback);
                hasTombstones = true;
                compact();
            }
        }

        void close() noexcept {
            open = false;
            auto removed = std::move(slots);
        }

        std::vector<Slot> slots;
        Id lastId = 0;
        std::size_t emitting_depth_ = 0;
        bool hasTombstones = false;
        bool open = true;
    };

    struct Emission {
        explicit Emission(State& state) : state(state) { ++state.emitting_depth_; }
        ~Emission() {
            --state.emitting_depth_;
            state.compact();
        }

        State& state;
    };

public:
    Signal() = default;
    Signal(const Signal&) = delete;
    Signal& operator=(const Signal&) = delete;
    ~Signal() { state_->close(); }

    [[nodiscard]] ScopedConnection connect(Callback callback) {
        const auto state = state_;
        if (!callback || !state->open) {
            return {};
        }
        if (state->lastId == std::numeric_limits<Id>::max()) {
            throw std::overflow_error("Signal connection IDs exhausted");
        }
        const auto id = ++state->lastId;
        auto slot = std::make_shared<Callback>(std::move(callback));
        ScopedConnection connection(id, [weak = std::weak_ptr<State>(state), id] {
            if (const auto owner = weak.lock()) {
                owner->disconnect(id);
            }
        });
        state->slots.push_back({id, std::move(slot)});
        return connection;
    }

    template<class T, class Fn>
    [[nodiscard]] ScopedConnection connect(WeakRef<T> receiver, Fn&& callback) {
        return connect([receiver, fn = std::forward<Fn>(callback)](Args... args) mutable {
            receiver.invoke([&](T& target) {
                std::invoke(fn, target, std::forward<Args>(args)...);
            });
        });
    }

    void emit(Args... args) const {
        const auto state = state_;
        const auto lastId = state->lastId;
        const Emission guard(*state);
        for (std::size_t i = 0; state->open && i < state->slots.size(); ++i) {
            const auto& slot = state->slots[i];
            if (slot.id > lastId) {
                break;
            }
            if (const auto callback = slot.callback) {
                (*callback)(args...);
            }
        }
    }

private:
    const std::shared_ptr<State> state_ = std::make_shared<State>();
};

} // namespace nuski
