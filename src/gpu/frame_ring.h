#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <functional>
#include <utility>
#include <vector>

namespace nuski::gpu {

// Single producer, one ordered queue. The presenter waits for fence(index())
// before acquiring a slot, and for the whole queue before calling drainAll().
template<std::size_t Slots = 2>
class FrameRing {
    static_assert(Slots > 0);
    using Callback = std::function<void()>;
    std::array<std::uint64_t, Slots> slotFences{};
    std::array<std::vector<Callback>, Slots> retired;
    std::size_t current{};

public:
    std::size_t index() const noexcept { return current; }
    std::uint64_t fence(std::size_t slot) const noexcept { return slotFences[slot]; }

    void retire(std::size_t slot, Callback fn) {
        retired[slot].push_back(std::move(fn));
    }

    void drainSlot(std::size_t slot) {
        auto items = std::exchange(retired[slot], {});
        slotFences[slot] = 0;
        std::exception_ptr failure;
        for (auto& fn : items) {
            try {
                fn();
            } catch (...) {
                if (!failure) failure = std::current_exception();
            }
        }
        if (failure) std::rethrow_exception(failure);
    }

    void drainAll() {
        for (std::size_t i = 0; i < Slots; ++i) drainSlot((current + i) % Slots);
    }

    class Submission {
        FrameRing& ring;
        bool committed{};

    public:
        explicit Submission(FrameRing& owner) : ring(owner) { ring.drainSlot(ring.current); }
        Submission(const Submission&) = delete;
        Submission& operator=(const Submission&) = delete;

        // The previous submission may still reference resources replaced while recording.
        ~Submission() {
            if (committed || ring.retired[ring.current].empty()) return;
            const auto previous = (ring.current + Slots - 1) % Slots;
            auto items = std::exchange(ring.retired[ring.current], {});
            auto& pending = ring.retired[previous];
            if (pending.empty()) pending = std::move(items);
            else for (auto& fn : items) pending.push_back(std::move(fn));
        }

        void commit(std::uint64_t serial) noexcept {
            if (committed) return;
            ring.slotFences[ring.current] = serial;
            ring.current = (ring.current + 1) % Slots;
            committed = true;
        }
    };

    [[nodiscard]] Submission acquire() { return Submission(*this); }
};

} // namespace nuski::gpu
