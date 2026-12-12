#include <nuski/core/event_loop.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <deque>
#include <limits>
#include <map>
#include <mutex>
#include <stdexcept>
#include <system_error>
#include <vector>

#ifdef _WIN32
#include <condition_variable>
#else
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>
#endif

namespace nuski {
namespace {

using Time = Clock::Time;

Time deadlineAfter(Time now, Time delay) noexcept {
    return now + std::min(delay, Time::max() - now);
}

class SteadyClock final : public Clock {
public:
    Time now() const noexcept override {
        return std::chrono::duration_cast<Time>(std::chrono::steady_clock::now() - start_);
    }

private:
    const std::chrono::steady_clock::time_point start_ = std::chrono::steady_clock::now();
};

std::uint64_t nextId(std::uint64_t& id) {
    if (id == std::numeric_limits<std::uint64_t>::max()) {
        throw std::overflow_error("EventLoop registration IDs exhausted");
    }
    return ++id;
}

#ifndef _WIN32

class WakePipe {
public:
    explicit WakePipe(bool enabled) {
        if (!enabled) {
            return;
        }
        if (::pipe(fds_) == -1) {
            throw std::system_error(errno, std::generic_category(), "pipe");
        }
        try {
            configure(fds_[0]);
            configure(fds_[1]);
        } catch (...) {
            close();
            throw;
        }
    }

    ~WakePipe() { close(); }

    void wake() noexcept {
        if (fds_[1] == -1) {
            return;
        }
        const char byte = 0;
        while (::write(fds_[1], &byte, 1) == -1 && errno == EINTR) {
        }
    }

    void drain() noexcept {
        char bytes[256];
        while (::read(fds_[0], bytes, sizeof(bytes)) == -1 && errno == EINTR) {
        }
    }

    [[nodiscard]] int readFd() const noexcept { return fds_[0]; }

private:
    static void configure(int fd) {
        if (::fcntl(fd, F_SETFL, O_NONBLOCK) == -1 ||
            ::fcntl(fd, F_SETFD, FD_CLOEXEC) == -1) {
            throw std::system_error(errno, std::generic_category(), "fcntl");
        }
    }

    void close() noexcept {
        for (const int fd : fds_) {
            if (fd != -1) {
                ::close(fd);
            }
        }
    }

    int fds_[2] = {-1, -1};
};

#endif

} // namespace

struct EventLoop::Impl {
    struct Timer {
        Time due;
        Time interval;
        std::shared_ptr<Callback> callback;
    };

    struct Watch {
        int fd;
        short events;
        std::shared_ptr<Callback> callback;
    };

    explicit Impl(std::shared_ptr<Clock> clock, bool headless)
        : clock(std::move(clock)), headless(headless)
#ifndef _WIN32
        , wakePipe(!headless)
#endif
    {}

    bool post(Callback callback) {
        if (!callback) {
            return false;
        }
        {
            std::lock_guard lock(postMutex);
            if (stopped) {
                return false;
            }
            posts.push_back(std::move(callback));
        }
        wake();
        return true;
    }

    void wake() noexcept {
#ifdef _WIN32
        {
            std::lock_guard lock(wakeMutex);
            pendingWake = true;
        }
        wakeCondition.notify_one();
#else
        wakePipe.wake();
#endif
    }

    void quit() noexcept {
        {
            std::lock_guard lock(postMutex);
            stopped = true;
        }
        wake();
    }

    int waitTimeout(int requested) {
        {
            std::lock_guard lock(postMutex);
            if (!posts.empty()) {
                return 0;
            }
        }
        const auto now = clock->now();
        auto delay = requested < 0 ? Time::max() : Time(requested);
        for (const auto& [id, timer] : timers) {
            delay = std::min(delay, std::max(Time::zero(), timer.due - now));
        }
        if (delay == Time::max()) {
            return -1;
        }
        return static_cast<int>(std::min(delay, Time(std::numeric_limits<int>::max())).count());
    }

    std::size_t postCount() {
        std::lock_guard lock(postMutex);
        return posts.size();
    }

    Callback takePost() {
        std::lock_guard lock(postMutex);
        auto callback = std::move(posts.front());
        posts.pop_front();
        return callback;
    }

    bool dispatchPosts() {
        bool ran = false;
        for (auto count = postCount(); count > 0 && !stopped; --count) {
            takePost()();
            ran = true;
        }
        return ran;
    }

    bool dispatchTimer(TimerId id, Time now) {
        const auto it = timers.find(id);
        if (it == timers.end()) {
            return false;
        }
        const auto callback = it->second.callback;
        const auto next = deadlineAfter(now, it->second.interval);
        if (next == now) {
            timers.erase(it);
        } else {
            it->second.due = next;
        }
        (*callback)();
        return true;
    }

    bool dispatchTimers() {
        const auto now = clock->now();
        std::vector<std::pair<Time, TimerId>> ready;
        for (const auto& [id, timer] : timers) {
            if (timer.due <= now) {
                ready.emplace_back(timer.due, id);
            }
        }
        std::sort(ready.begin(), ready.end());
        bool ran = false;
        for (const auto& [due, id] : ready) {
            if (stopped) {
                break;
            }
            ran |= dispatchTimer(id, now);
        }
        return ran;
    }

#ifdef _WIN32
    void wait(int timeoutMs) {
        std::unique_lock lock(wakeMutex);
        const auto woken = [this] { return pendingWake; };
        if (timeoutMs < 0) {
            wakeCondition.wait(lock, woken);
        } else if (timeoutMs > 0) {
            wakeCondition.wait_for(lock, Time(timeoutMs), woken);
        }
        pendingWake = false;
    }
#else
    struct PollEntry {
        FdWatchId id;
        std::size_t pollIndex;
        short events;
    };

    struct PollSet {
        std::vector<pollfd> fds;
        std::vector<PollEntry> entries;
    };

    static std::size_t registerPollFd(std::vector<pollfd>& fds, int fd, short events) {
        for (std::size_t i = 1; i < fds.size(); ++i) {
            if (fds[i].fd == fd) {
                fds[i].events |= events;
                return i;
            }
        }
        fds.push_back({fd, events, 0});
        return fds.size() - 1;
    }

    PollSet pollWatches(int timeoutMs) {
        PollSet ready{{{wakePipe.readFd(), POLLIN, 0}}, {}};
        for (const auto& [id, watch] : watches) {
            const auto idx = registerPollFd(ready.fds, watch.fd, watch.events);
            ready.entries.push_back({id, idx, watch.events});
        }
        const int result = ::poll(ready.fds.data(), ready.fds.size(), timeoutMs);
        if (result == -1 && errno != EINTR) {
            throw std::system_error(errno, std::generic_category(), "poll");
        }
        if (result <= 0) {
            return {};
        }
        if (ready.fds.front().revents != 0) {
            wakePipe.drain();
        }
        return ready;
    }

    bool dispatchWatch(FdWatchId id, short events) {
        const auto it = watches.find(id);
        if (it == watches.end() || events == 0) {
            return false;
        }
        if ((events & POLLNVAL) != 0) {
            removeFdWatch(id);
            return false;
        }
        const auto callback = it->second.callback;
        (*callback)();
        return true;
    }

    bool dispatchWatches(const PollSet& ready) {
        bool ran = false;
        for (const auto& entry : ready.entries) {
            if (stopped) {
                break;
            }
            const short revents = static_cast<short>(
                ready.fds[entry.pollIndex].revents & (entry.events | POLLERR | POLLHUP | POLLNVAL));
            ran |= dispatchWatch(entry.id, revents);
        }
        return ran;
    }
#endif

    bool removeFdWatch(FdWatchId id) {
        // Destroy callback captures after the map has been updated.
        return !watches.extract(id).empty();
    }

    bool runOnce(int timeoutMs) {
        if (stopped) {
            return false;
        }
        if (dispatching) {
            throw std::logic_error("EventLoop dispatch is non-reentrant");
        }
        dispatching = true;
        const struct ResetDispatch {
            bool& flag;
            ~ResetDispatch() { flag = false; }
        } reset{dispatching};

#ifdef _WIN32
        if (!headless) {
            wait(waitTimeout(timeoutMs));
        }
#else
        PollSet ready;
        if (!headless) {
            ready = pollWatches(waitTimeout(timeoutMs));
        }
#endif
        bool ran = dispatchPosts();
        ran |= dispatchTimers();
#ifndef _WIN32
        ran |= dispatchWatches(ready);
#endif
        return ran;
    }

    const std::shared_ptr<Clock> clock;
    const bool headless;
    std::atomic<bool> stopped{false};
    bool dispatching = false;
    std::mutex postMutex;
    std::deque<Callback> posts;
    std::map<TimerId, Timer> timers;
    std::map<FdWatchId, Watch> watches;
    std::uint64_t lastId = 0;
#ifdef _WIN32
    std::mutex wakeMutex;
    std::condition_variable wakeCondition;
    bool pendingWake = false;
#else
    WakePipe wakePipe;
#endif
};

void VirtualClock::advance(Time elapsed) {
    if (elapsed < Time::zero()) {
        throw std::invalid_argument("VirtualClock cannot go backwards");
    }
    now_ = deadlineAfter(now_, elapsed);
}

EventLoop::EventLoop() : impl_(std::make_shared<Impl>(std::make_shared<SteadyClock>(), false)) {}

EventLoop::EventLoop(std::shared_ptr<Clock> headlessClock)
    : impl_(std::make_shared<Impl>(std::move(headlessClock), true)) {
    if (!impl_->clock) {
        throw std::invalid_argument("Headless EventLoop requires a clock");
    }
}

EventLoop::~EventLoop() { quit(); }

bool EventLoop::Poster::post(Callback callback) const {
    const auto impl = impl_.lock();
    return impl && impl->post(std::move(callback));
}

bool EventLoop::post(Callback callback) {
    return poster().post(std::move(callback));
}

EventLoop::TimerId EventLoop::addTimer(int ms, bool repeating, Callback callback) {
    if (ms < 0 || (ms == 0 && repeating) || !callback) {
        throw std::invalid_argument("Invalid EventLoop timer");
    }
    const auto id = nextId(impl_->lastId);
    const auto delay = Time(ms);
    impl_->timers.emplace(id, Impl::Timer{deadlineAfter(impl_->clock->now(), delay),
        repeating ? delay : Time::zero(), std::make_shared<Callback>(std::move(callback))});
    return id;
}

bool EventLoop::cancelTimer(TimerId id) {
    const auto impl = impl_;
    return !impl->timers.extract(id).empty();
}

EventLoop::FdWatchId EventLoop::addFdWatch(int fd, bool readable, Callback callback) {
#ifdef _WIN32
    (void)fd;
    (void)readable;
    (void)callback;
    throw std::logic_error("POSIX descriptor watches are unavailable");
#else
    if (impl_->headless || fd < 0 || !callback) {
        throw std::invalid_argument("Invalid EventLoop descriptor watch");
    }
    const auto id = nextId(impl_->lastId);
    const short events = readable ? POLLIN : POLLOUT;
    impl_->watches.emplace(id, Impl::Watch{fd, events,
        std::make_shared<Callback>(std::move(callback))});
    return id;
#endif
}

bool EventLoop::removeFdWatch(FdWatchId id) {
    const auto impl = impl_;
    return impl->removeFdWatch(id);
}

void EventLoop::wake() noexcept { impl_->wake(); }

bool EventLoop::runOnce(int timeoutMs) {
    const auto impl = impl_;
    return impl->runOnce(timeoutMs);
}

void EventLoop::run() {
    const auto impl = impl_;
    while (!impl->stopped) {
        if (!impl->runOnce(-1) && impl->headless) {
            break;
        }
    }
}

void EventLoop::quit() noexcept { impl_->quit(); }

HeadlessEventLoop::HeadlessEventLoop() : HeadlessEventLoop(std::make_shared<VirtualClock>()) {}

HeadlessEventLoop::HeadlessEventLoop(std::shared_ptr<VirtualClock> clock)
    : EventLoop(clock), clock_(std::move(clock)) {}

} // namespace nuski
