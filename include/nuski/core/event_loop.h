// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <type_traits>
#include <utility>
#include <vector>

#include <nuski/core/weak_ref.h>

namespace nuski {

class Clock {
public:
    using Time = std::chrono::milliseconds;
    virtual ~Clock() = default;
    // A nonnegative, monotonic timestamp.
    [[nodiscard]] virtual Time now() const noexcept = 0;
};

class VirtualClock final : public Clock {
public:
    [[nodiscard]] Time now() const noexcept override { return now_; }
    void advance(Time elapsed);

private:
    Time now_{};
};

// Coalesces concurrent cross-thread wake requests onto a single pending edge
// until the owning loop consumes the latch before entering a blocking wait.
class WakeCoalescer {
public:
    // Marks a wake pending. Returns true only on the false -> true transition.
    bool request() noexcept {
        return !pending_.exchange(true, std::memory_order_acq_rel);
    }

    // Consumes any pending wake latch, returning true if a wake was pending.
    bool consume() noexcept {
        return pending_.exchange(false, std::memory_order_acq_rel);
    }

    [[nodiscard]] bool pending() const noexcept {
        return pending_.load(std::memory_order_acquire);
    }

    void reset() noexcept {
        pending_.store(false, std::memory_order_release);
    }

private:
    std::atomic<bool> pending_{false};
};

enum class ReadinessMask : std::uint8_t {
    None = 0,
    Readable = 1u << 0,
    Writable = 1u << 1,
    Error = 1u << 2,
    Hangup = 1u << 3,
    Invalid = 1u << 4,
};

[[nodiscard]] constexpr ReadinessMask operator|(ReadinessMask a, ReadinessMask b) noexcept {
    return static_cast<ReadinessMask>(
        static_cast<std::uint8_t>(a) | static_cast<std::uint8_t>(b));
}

[[nodiscard]] constexpr ReadinessMask operator&(ReadinessMask a, ReadinessMask b) noexcept {
    return static_cast<ReadinessMask>(
        static_cast<std::uint8_t>(a) & static_cast<std::uint8_t>(b));
}

constexpr ReadinessMask& operator|=(ReadinessMask& a, ReadinessMask b) noexcept {
    a = a | b;
    return a;
}

[[nodiscard]] constexpr bool hasAny(ReadinessMask mask) noexcept {
    return static_cast<std::uint8_t>(mask) != 0;
}

struct ReadinessWatch {
    std::uint64_t id = 0;
    int fd = -1;
    bool readable = true;
    ReadinessMask interest = ReadinessMask::Readable;
};

struct ReadinessEvent {
    // Registered watch ID to notify, or 0 to match all watches on fd whose
    // interest mask matches ready (Error/Hangup/Invalid always match).
    std::uint64_t id = 0;
    int fd = -1;
    ReadinessMask ready = ReadinessMask::None;
};

// Portable readiness polling seam for native wait hooks, non-POSIX platforms,
// and deterministic headless testing.
class ReadinessSource {
public:
    virtual ~ReadinessSource() = default;
    virtual void onWatchAdded(const ReadinessWatch&) {}
    virtual void onWatchRemoved(std::uint64_t) {}
    // Polls registered watches for up to timeoutMs (0 = non-blocking, <0 = unbounded),
    // appending ready events to out. Returns true if any event was appended.
    virtual bool poll(int timeoutMs, std::vector<ReadinessEvent>& out) = 0;
    // Invoked on cross-thread wake(), empty-to-nonempty post(), and quit().
    virtual void wake() noexcept {}
};

class EventLoop {
    struct Impl;

public:
    using Callback = std::function<void()>;
    using TimerId = std::uint64_t;
    using FdWatchId = std::uint64_t;
    // A native integration may wait up to timeoutMs and should return promptly
    // once hasPending() reports queued posted work. It replaces the default wait.
    using WaitHook = std::function<void(int timeoutMs, std::function<bool()> hasPending)>;
    // Invoked on cross-thread wake(), empty-to-nonempty post(), and quit() to
    // interrupt an active WaitHook. Must not throw.
    using WakeHook = std::function<void()>;

    // A thread-safe posting handle that expires with the loop.
    class Poster {
    public:
        bool post(Callback callback) const;

        template<class T, class Fn>
        bool post(WeakRef<T> receiver, Fn&& callback) const {
            auto fn = std::make_shared<std::decay_t<Fn>>(std::forward<Fn>(callback));
            return post([receiver, fn = std::move(fn)] { receiver.invoke(*fn); });
        }

    private:
        friend class EventLoop;
        explicit Poster(const std::shared_ptr<Impl>& impl) : impl_(impl) {}
        std::weak_ptr<Impl> impl_;
    };

    EventLoop();
    virtual ~EventLoop();
    EventLoop(const EventLoop&) = delete;
    EventLoop& operator=(const EventLoop&) = delete;

    [[nodiscard]] Poster poster() const noexcept { return Poster(impl_); }
    bool post(Callback callback);
    [[nodiscard]] Clock::Time now() const noexcept;

    template<class T, class Fn>
    bool post(WeakRef<T> receiver, Fn&& callback) {
        return poster().post(receiver, std::forward<Fn>(callback));
    }

    // Timer and descriptor registration and dispatch belong to the loop thread.
    // Repeating timers coalesce missed ticks and require a positive interval.
    TimerId addTimer(int ms, bool repeating, Callback callback);
    bool cancelTimer(TimerId id);
    [[nodiscard]] std::size_t activeTimerCount() const noexcept;
    // Loop-thread host timer delay, zero when due and nullopt when idle.
    [[nodiscard]] std::optional<int> nextTimerDelayMs() const noexcept;
    // Called synchronously on the loop thread when the earliest deadline changes.
    // Query nextTimerDelayMs() on installation and from the hook. Pass {} to detach.
    void setTimerChangedHook(Callback hook);
    // Timer registration and the wait/wake hooks belong to the loop thread.
    // The optional wakeHook may be invoked from any thread outside internal locks.
    void setWaitHook(WaitHook hook, WakeHook wakeHook = {});
    // Installs a portable readiness source for fd/readiness watches. Pass null to
    // restore the default platform poller (or scripted headless readiness).
    void setReadinessSource(std::shared_ptr<ReadinessSource> source);
    // On POSIX, readable selects read readiness, otherwise write readiness.
    // Also works with a custom ReadinessSource or inside HeadlessEventLoop.
    // Remove the watch before closing the caller-owned descriptor.
    FdWatchId addFdWatch(int fd, bool readable, Callback callback);
    FdWatchId addReadinessWatch(int fd, ReadinessMask interest, Callback callback);
    bool removeFdWatch(FdWatchId id);
    [[nodiscard]] std::size_t activeFdWatchCount() const noexcept;
    [[nodiscard]] std::vector<ReadinessWatch> readinessWatches() const;

    // wake(), quit() and post() may be called from other threads.
    void wake() noexcept;
    // Zero polls without blocking, negative waits indefinitely when idle.
    // Returns true if at least one callback ran. Dispatch is non-reentrant.
    bool runOnce(int timeoutMs = 0);
    // Run one non-blocking host iteration, equivalent to runOnce(0).
    bool pumpNonBlocking();
    void run();
    // Request terminal shutdown. Callbacks still queued are discarded on destruction.
    void quit() noexcept;

protected:
    explicit EventLoop(std::shared_ptr<Clock> headlessClock);
    bool queueScriptedReadiness(int fd, ReadinessMask events);

private:
    const std::shared_ptr<Impl> impl_;
};

class HeadlessEventLoop final : public EventLoop {
public:
    HeadlessEventLoop();
    explicit HeadlessEventLoop(std::shared_ptr<VirtualClock> clock);

    // Time only changes via advance(). run() drains ready work and returns.
    void advance(Clock::Time elapsed) { clock_->advance(elapsed); }
    // Enqueues deterministic readiness events for registered watches on fd.
    // Returns true if at least one matching watch was queued for dispatch.
    bool triggerFdReady(int fd, bool readable = true);
    bool triggerFdReady(int fd, ReadinessMask events);

private:
    const std::shared_ptr<VirtualClock> clock_;
};

} // namespace nuski
