#pragma once

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <type_traits>
#include <utility>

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

class EventLoop {
    struct Impl;

public:
    using Callback = std::function<void()>;
    using TimerId = std::uint64_t;
    using FdWatchId = std::uint64_t;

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

    template<class T, class Fn>
    bool post(WeakRef<T> receiver, Fn&& callback) {
        return poster().post(receiver, std::forward<Fn>(callback));
    }

    // Timer and descriptor registration and dispatch belong to the loop thread.
    // Repeating timers coalesce missed ticks and require a positive interval.
    TimerId addTimer(int ms, bool repeating, Callback callback);
    bool cancelTimer(TimerId id);
    // On POSIX, readable selects read readiness, otherwise write readiness.
    // Remove the watch before closing the caller-owned descriptor.
    FdWatchId addFdWatch(int fd, bool readable, Callback callback);
    bool removeFdWatch(FdWatchId id);

    // wake(), quit() and post() may be called from other threads.
    void wake() noexcept;
    // Zero polls without blocking, negative waits indefinitely when idle.
    // Returns true if at least one callback ran. Dispatch is non-reentrant.
    bool runOnce(int timeoutMs = 0);
    void run();
    // Request terminal shutdown. Callbacks still queued are discarded on destruction.
    void quit() noexcept;

protected:
    explicit EventLoop(std::shared_ptr<Clock> headlessClock);

private:
    const std::shared_ptr<Impl> impl_;
};

class HeadlessEventLoop final : public EventLoop {
public:
    HeadlessEventLoop();
    explicit HeadlessEventLoop(std::shared_ptr<VirtualClock> clock);

    // Time only changes via advance(). run() drains ready work and returns.
    void advance(Clock::Time elapsed) { clock_->advance(elapsed); }

private:
    const std::shared_ptr<VirtualClock> clock_;
};

} // namespace nuski
