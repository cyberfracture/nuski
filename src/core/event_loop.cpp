// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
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
#include <unordered_map>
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

constexpr bool hasValidInterest(ReadinessMask interest) noexcept {
    return hasAny(interest & (ReadinessMask::Readable | ReadinessMask::Writable));
}

constexpr bool matchesInterest(ReadinessMask interest, ReadinessMask ready) noexcept {
    constexpr ReadinessMask alwaysDelivered =
        ReadinessMask::Error | ReadinessMask::Hangup | ReadinessMask::Invalid;
    return hasAny(ready & (interest | alwaysDelivered));
}

#ifndef _WIN32

short toPollEvents(ReadinessMask interest) noexcept {
    short events = 0;
    if (hasAny(interest & ReadinessMask::Readable)) {
        events = static_cast<short>(events | POLLIN);
    }
    if (hasAny(interest & ReadinessMask::Writable)) {
        events = static_cast<short>(events | POLLOUT);
    }
    return events;
}

ReadinessMask fromPollRevents(short revents) noexcept {
    ReadinessMask mask = ReadinessMask::None;
    if ((revents & POLLIN) != 0) {
        mask |= ReadinessMask::Readable;
    }
    if ((revents & POLLOUT) != 0) {
        mask |= ReadinessMask::Writable;
    }
    if ((revents & POLLERR) != 0) {
        mask |= ReadinessMask::Error;
    }
    if ((revents & POLLHUP) != 0) {
        mask |= ReadinessMask::Hangup;
    }
    if ((revents & POLLNVAL) != 0) {
        mask |= ReadinessMask::Invalid;
    }
    return mask;
}

class WakePipe {
public:
    explicit WakePipe(bool enabled) {
        if (!enabled) {
            return;
        }
#if defined(__linux__) || defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__NetBSD__)
        if (::pipe2(fds_, O_NONBLOCK | O_CLOEXEC) == -1) {
            throw std::system_error(errno, std::generic_category(), "pipe2");
        }
#else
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
#endif
    }

    ~WakePipe() { close(); }

    void wake() noexcept {
        if (fds_[1] == -1) {
            return;
        }
        const char byte = 0;
        for (;;) {
            const auto written = ::write(fds_[1], &byte, 1);
            if (written == 1 || (written == -1 && errno != EINTR)) {
                break;
            }
        }
    }

    void drain() noexcept {
        if (fds_[0] == -1) {
            return;
        }
        char bytes[256];
        for (;;) {
            const auto count = ::read(fds_[0], bytes, sizeof(bytes));
            if (count == -1 && errno == EINTR) {
                continue;
            }
            if (count <= 0) {
                break;
            }
        }
    }

    [[nodiscard]] int readFd() const noexcept { return fds_[0]; }

private:
#if !(defined(__linux__) || defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__NetBSD__))
    static void configure(int fd) {
        const int flags = ::fcntl(fd, F_GETFL, 0);
        if (flags == -1 ||
            ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) == -1 ||
            ::fcntl(fd, F_SETFD, FD_CLOEXEC) == -1) {
            throw std::system_error(errno, std::generic_category(), "fcntl");
        }
    }
#endif

    void close() noexcept {
        for (const int fd : fds_) {
            if (fd != -1) {
                ::close(fd);
            }
        }
    }

    int fds_[2] = {-1, -1};
};

int remainingPollMs(std::chrono::steady_clock::time_point deadline) noexcept {
    const auto now = std::chrono::steady_clock::now();
    if (now >= deadline) {
        return 0;
    }
    const auto left = std::chrono::ceil<std::chrono::milliseconds>(deadline - now).count();
    return static_cast<int>(
        std::clamp<decltype(left)>(left, 1, std::numeric_limits<int>::max()));
}

int pollWithRetry(std::vector<pollfd>& fds, int timeoutMs) {
    const bool bounded = timeoutMs > 0;
    const auto deadline =
        bounded ? std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs)
                : std::chrono::steady_clock::time_point{};
    int currentTimeout = timeoutMs;
    for (;;) {
        const int result = ::poll(fds.data(), fds.size(), currentTimeout);
        if (result >= 0 || errno != EINTR) {
            return result;
        }
        if (timeoutMs == 0) {
            return 0;
        }
        if (bounded) {
            currentTimeout = remainingPollMs(deadline);
            if (currentTimeout == 0) {
                return 0;
            }
        }
    }
}

#endif

} // namespace

struct EventLoop::Impl {
    struct Timer {
        Time interval;
        std::shared_ptr<Callback> callback;
    };

    struct Watch {
        int fd;
        ReadinessMask interest;
        std::shared_ptr<Callback> callback;
    };

    static ReadinessWatch toReadinessWatch(FdWatchId id, const Watch& watch) noexcept {
        return ReadinessWatch{
            id,
            watch.fd,
            hasAny(watch.interest & ReadinessMask::Readable),
            watch.interest,
        };
    }

    using TimerKey = std::pair<Time, TimerId>;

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
        bool first = false;
        {
            std::lock_guard lock(postMutex);
            if (stopped) {
                return false;
            }
            first = posts.empty();
            posts.push_back(std::move(callback));
        }
        if (first) {
            wake();
        }
        return true;
    }

    bool hasPendingPosts() {
        std::lock_guard lock(postMutex);
        return !posts.empty();
    }

    bool hasPendingWork(bool wasWoken) {
        return wasWoken || wakeCoalescer.pending() ||
               stopped.load(std::memory_order_acquire) || hasPendingPosts();
    }

    void invokeWakeHook() noexcept {
        std::shared_ptr<WakeHook> hook;
        std::shared_ptr<ReadinessSource> source;
        {
            std::lock_guard lock(wakeHookMutex);
            hook = wakeHook;
            source = wakeReadinessSource;
        }
        if (hook) {
            (*hook)();
        }
        if (source) {
            source->wake();
        }
    }

    void setWaitHook(WaitHook hook, WakeHook nextWakeHook) {
        auto replacement = nextWakeHook
            ? std::make_shared<WakeHook>(std::move(nextWakeHook))
            : std::shared_ptr<WakeHook>{};
        waitHook.swap(hook);
        {
            std::lock_guard lock(wakeHookMutex);
            wakeHook.swap(replacement);
        }
    }

    void drainWakePipe() noexcept {
#ifndef _WIN32
        wakePipe.drain();
#endif
    }

    void notifyWatchesRemoved(const std::shared_ptr<ReadinessSource>& source) const {
        if (!source || watches.empty()) {
            return;
        }
        std::vector<FdWatchId> ids;
        ids.reserve(watches.size());
        for (const auto& [id, watch] : watches) {
            (void)watch;
            ids.push_back(id);
        }
        for (const auto id : ids) {
            source->onWatchRemoved(id);
        }
    }

    void detachReadinessSource() noexcept {
        readinessSource.reset();
        std::lock_guard lock(wakeHookMutex);
        wakeReadinessSource.reset();
    }

    void rollbackWatchesAdded(const std::shared_ptr<ReadinessSource>& source,
                              const std::vector<FdWatchId>& notified) const noexcept {
        for (auto it = notified.rbegin(); it != notified.rend(); ++it) {
            if (!watches.contains(*it)) {
                continue;
            }
            try {
                source->onWatchRemoved(*it);
            } catch (...) {
            }
        }
    }

    void notifyWatchesAdded(const std::shared_ptr<ReadinessSource>& source) {
        if (!source || watches.empty()) {
            return;
        }
        const auto snapshot = readinessWatches();
        std::vector<FdWatchId> notified;
        notified.reserve(snapshot.size());
        try {
            for (const auto& watch : snapshot) {
                if (watches.contains(watch.id)) {
                    source->onWatchAdded(watch);
                    notified.push_back(watch.id);
                }
            }
        } catch (...) {
            detachReadinessSource();
            rollbackWatchesAdded(source, notified);
            throw;
        }
    }

    void setReadinessSource(std::shared_ptr<ReadinessSource> source) {
        if (readinessSource == source) {
            return;
        }
        const auto previous = std::move(readinessSource);
        {
            std::lock_guard lock(wakeHookMutex);
            wakeReadinessSource.reset();
        }
        notifyWatchesRemoved(previous);
        auto wakeCopy = source;
        readinessSource = source;
        {
            std::lock_guard lock(wakeHookMutex);
            wakeReadinessSource.swap(wakeCopy);
        }
        notifyWatchesAdded(source);
    }

    void teardown() noexcept {
        quit();
        timerChangedHook.reset();
        std::shared_ptr<ReadinessSource> source;
        source.swap(readinessSource);
        {
            std::lock_guard lock(wakeHookMutex);
            wakeReadinessSource.reset();
        }
        if (source && !watches.empty()) {
            try {
                notifyWatchesRemoved(source);
            } catch (...) {
            }
        }
        watches.clear();
    }

    void wakeInternal(bool force) noexcept {
#ifdef _WIN32
        {
            std::lock_guard lock(wakeMutex);
            if (!wakeCoalescer.request() && !force) {
                return;
            }
        }
        wakeCondition.notify_one();
#else
        if (!wakeCoalescer.request() && !force) {
            return;
        }
        wakePipe.wake();
#endif
        invokeWakeHook();
    }

    void wake() noexcept { wakeInternal(false); }

    void quit() noexcept {
        bool alreadyStopped = false;
        {
            std::lock_guard lock(postMutex);
            alreadyStopped = stopped.exchange(true, std::memory_order_acq_rel);
        }
        if (!alreadyStopped) {
            wakeInternal(true);
        }
    }

    std::optional<Time> nextTimerDeadline() const noexcept {
        if (timers.empty()) {
            return std::nullopt;
        }
        return timers.begin()->first.first;
    }

    std::optional<int> nextTimerDelayMs() const noexcept {
        const auto due = nextTimerDeadline();
        if (!due) {
            return std::nullopt;
        }
        const auto delay = std::clamp(*due - clock->now(), Time::zero(),
                                      Time(std::numeric_limits<int>::max()));
        return static_cast<int>(delay.count());
    }

    int waitTimeout(int requested) const noexcept {
        const auto delay = nextTimerDelayMs();
        if (requested < 0) {
            return delay.value_or(-1);
        }
        return std::min(requested, delay.value_or(requested));
    }

    bool notifyTimerChanged(std::optional<Time> previous) {
        if (!timerChangedHook || previous == nextTimerDeadline() || stopped) {
            return false;
        }
        // The hook may replace or detach itself while observing the new deadline.
        const auto hook = timerChangedHook;
        (*hook)();
        return true;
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

    void scheduleTimer(TimerId id, Time due, Time interval, std::shared_ptr<Callback> callback) {
        timerDeadlines.emplace(id, due);
        timers.emplace(TimerKey{due, id}, Timer{interval, std::move(callback)});
    }

    bool eraseTimer(TimerId id) {
        const auto deadline = timerDeadlines.find(id);
        if (deadline == timerDeadlines.end()) {
            return false;
        }
        const auto previous = nextTimerDeadline();
        // Captures may cancel other timers when the extracted callback is destroyed.
        auto removed = timers.extract(TimerKey{deadline->second, id});
        timerDeadlines.erase(deadline);
        notifyTimerChanged(previous);
        return true;
    }

    bool dispatchTimer(TimerId id, Time now) {
        const auto deadline = timerDeadlines.find(id);
        if (deadline == timerDeadlines.end()) {
            return false;
        }
        const auto previous = nextTimerDeadline();
        const auto it = timers.find(TimerKey{deadline->second, id});
        const auto callback = it->second.callback;
        const auto interval = it->second.interval;
        timers.erase(it);
        timerDeadlines.erase(deadline);
        if (interval != Time::zero()) {
            scheduleTimer(id, deadlineAfter(now, interval), interval, callback);
        }
        const bool notified = notifyTimerChanged(previous);
        if (stopped) {
            return notified;
        }
        (*callback)();
        return true;
    }

    bool dispatchTimers() {
        const auto now = clock->now();
        std::vector<TimerId> ready;
        for (auto it = timers.begin(); it != timers.end() && it->first.first <= now; ++it) {
            ready.push_back(it->first.second);
        }
        bool ran = false;
        for (const auto id : ready) {
            if (stopped) {
                break;
            }
            ran |= dispatchTimer(id, now);
        }
        return ran;
    }

    bool pollNonBlockingWatches(std::vector<ReadinessEvent>& readyEvents) {
        if (readinessSource) {
            readinessSource->poll(0, readyEvents);
            return false;
        }
#ifndef _WIN32
        if (!watches.empty()) {
            return pollWatches(0, readyEvents);
        }
#endif
        return false;
    }

    bool invokeWaitHook(int timeoutMs, std::vector<ReadinessEvent>& readyEvents) {
        if (!waitHook) {
            return false;
        }
        const bool pollWoke = pollNonBlockingWatches(readyEvents);
        const auto hook = waitHook;
        const bool wasWoken = pollWoke || wakeCoalescer.consume() || !readyEvents.empty();
        if (hasPendingWork(wasWoken)) {
            timeoutMs = 0;
        }
        hook(timeoutMs, [this, wasWoken] { return hasPendingWork(wasWoken); });
        wakeCoalescer.consume();
        drainWakePipe();
        if (readyEvents.empty()) {
            pollNonBlockingWatches(readyEvents);
        }
        return true;
    }

#ifdef _WIN32
    void wait(int timeoutMs) {
        std::unique_lock lock(wakeMutex);
        const auto woken = [this] { return wakeCoalescer.pending(); };
        if (timeoutMs < 0) {
            wakeCondition.wait(lock, woken);
        } else if (timeoutMs > 0) {
            wakeCondition.wait_for(lock, Time(timeoutMs), woken);
        }
        wakeCoalescer.consume();
    }
#else
    struct PollEntry {
        FdWatchId id;
        std::size_t pollIndex;
        short events;
    };

    void rebuildPollSet() {
        std::unordered_map<int, std::size_t> indices;
        indices.reserve(watches.size());
        pollFds.clear();
        pollEntries.clear();
        pollFds.push_back({wakePipe.readFd(), POLLIN, 0});
        for (const auto& [id, watch] : watches) {
            const short events = toPollEvents(watch.interest);
            const auto [it, inserted] = indices.try_emplace(watch.fd, pollFds.size());
            const auto index = it->second;
            if (inserted) pollFds.push_back({watch.fd, events, 0});
            else pollFds[index].events |= events;
            pollEntries.push_back({id, index, events});
        }
        builtWatchRevision = watchRevision;
    }

    void collectPollEvents(std::vector<ReadinessEvent>& out) const {
        for (const auto& entry : pollEntries) {
            const short revents = static_cast<short>(
                pollFds[entry.pollIndex].revents & (entry.events | POLLERR | POLLHUP | POLLNVAL));
            if (revents != 0) {
                out.push_back(ReadinessEvent{
                    entry.id,
                    pollFds[entry.pollIndex].fd,
                    fromPollRevents(revents),
                });
            }
        }
    }

    bool pollWatches(int timeoutMs, std::vector<ReadinessEvent>& out) {
        if (builtWatchRevision != watchRevision) {
            rebuildPollSet();
        }
        const int result = pollWithRetry(pollFds, timeoutMs);
        if (result == -1) {
            throw std::system_error(errno, std::generic_category(), "poll");
        }
        if (result <= 0) {
            return false;
        }
        bool woke = false;
        if (pollFds.front().revents != 0) {
            woke = true;
            wakeCoalescer.consume();
            wakePipe.drain();
        }
        collectPollEvents(out);
        return woke;
    }
#endif

    void validateWatch(int fd, ReadinessMask interest, const Callback& callback) const {
        if (fd < 0 || !callback || !hasValidInterest(interest)) {
            throw std::invalid_argument("Invalid EventLoop descriptor watch");
        }
#ifdef _WIN32
        if (!headless && !readinessSource) {
            throw std::logic_error("Native descriptor watches require a ReadinessSource");
        }
#endif
    }

    FdWatchId addWatch(int fd, ReadinessMask interest, Callback callback) {
        validateWatch(fd, interest, callback);
        const auto id = nextId(lastId);
        const auto [it, inserted] = watches.emplace(
            id, Watch{fd, interest, std::make_shared<Callback>(std::move(callback))});
        (void)inserted;
        if (readinessSource) {
            try {
                readinessSource->onWatchAdded(toReadinessWatch(id, it->second));
            } catch (...) {
                watches.erase(id);
                throw;
            }
        }
#ifndef _WIN32
        ++watchRevision;
#endif
        return id;
    }

    bool dispatchWatch(FdWatchId id, ReadinessMask ready) {
        const auto it = watches.find(id);
        if (it == watches.end() || !matchesInterest(it->second.interest, ready)) {
            return false;
        }
        if (hasAny(ready & ReadinessMask::Invalid)) {
            removeFdWatch(id);
            return false;
        }
        const auto callback = it->second.callback;
        (*callback)();
        return true;
    }

    bool dispatchByFd(int fd, ReadinessMask ready) {
        std::vector<FdWatchId> ids;
        for (const auto& [id, watch] : watches) {
            if (watch.fd == fd && matchesInterest(watch.interest, ready)) {
                ids.push_back(id);
            }
        }
        bool ran = false;
        for (const auto id : ids) {
            if (stopped) {
                break;
            }
            ran |= dispatchWatch(id, ready);
        }
        return ran;
    }

    bool dispatchReadinessEvents(const std::vector<ReadinessEvent>& events) {
        bool ran = false;
        for (const auto& event : events) {
            if (stopped) {
                break;
            }
            if (event.id != 0) {
                ran |= dispatchWatch(event.id, event.ready);
            } else {
                ran |= dispatchByFd(event.fd, event.ready);
            }
        }
        return ran;
    }

    bool queueScriptedReadiness(int fd, ReadinessMask events) {
        if (fd < 0 || !hasAny(events)) {
            return false;
        }
        bool matched = false;
        for (const auto& [id, watch] : watches) {
            if (watch.fd == fd && matchesInterest(watch.interest, events)) {
                scriptedReady.push_back(ReadinessEvent{id, fd, events});
                matched = true;
            }
        }
        return matched;
    }

    std::vector<ReadinessWatch> readinessWatches() const {
        std::vector<ReadinessWatch> list;
        list.reserve(watches.size());
        for (const auto& [id, watch] : watches) {
            list.push_back(toReadinessWatch(id, watch));
        }
        return list;
    }

    bool removeFdWatch(FdWatchId id) {
        // Destroy callback captures after the map has been updated.
        auto extracted = watches.extract(id);
        const bool removed = !extracted.empty();
        if (removed) {
#ifndef _WIN32
            ++watchRevision;
#endif
            if (readinessSource) {
                readinessSource->onWatchRemoved(id);
            }
        }
        return removed;
    }

    void collectHeadlessReadiness(std::vector<ReadinessEvent>& readyEvents) {
        if (!scriptedReady.empty()) {
            readyEvents.swap(scriptedReady);
        }
        if (readinessSource) {
            readinessSource->poll(0, readyEvents);
        }
    }

    void pollReadinessSource(int timeoutMs, std::vector<ReadinessEvent>& readyEvents) {
        if (hasPendingWork(wakeCoalescer.consume())) {
            timeoutMs = 0;
        }
        if (stopped.load(std::memory_order_acquire)) {
            wakeCoalescer.consume();
            drainWakePipe();
            return;
        }
        if (timeoutMs != 0 && hasPendingWork(false)) {
            timeoutMs = 0;
        }
        readinessSource->poll(timeoutMs, readyEvents);
        wakeCoalescer.consume();
        drainWakePipe();
    }

    void waitForWork(int timeoutMs, std::vector<ReadinessEvent>& readyEvents) {
        if (invokeWaitHook(timeoutMs, readyEvents)) {
            return;
        }
        if (readinessSource) {
            pollReadinessSource(timeoutMs, readyEvents);
            return;
        }
        if (hasPendingWork(wakeCoalescer.consume())) {
            timeoutMs = 0;
        }
#ifdef _WIN32
        wait(timeoutMs);
#else
        pollWatches(timeoutMs, readyEvents);
#endif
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

        std::vector<ReadinessEvent> readyEvents;
        if (headless) {
            collectHeadlessReadiness(readyEvents);
        } else {
            waitForWork(waitTimeout(timeoutMs), readyEvents);
        }
        bool ran = dispatchPosts();
        ran |= dispatchTimers();
        if (!readyEvents.empty()) {
            ran |= dispatchReadinessEvents(readyEvents);
        }
        return ran;
    }

    const std::shared_ptr<Clock> clock;
    const bool headless;
    std::atomic<bool> stopped{false};
    bool dispatching = false;
    std::mutex postMutex;
    std::deque<Callback> posts;
    std::map<TimerKey, Timer> timers;
    std::map<TimerId, Time> timerDeadlines;
    std::shared_ptr<Callback> timerChangedHook;
    std::map<FdWatchId, Watch> watches;
    std::vector<ReadinessEvent> scriptedReady;
    std::shared_ptr<ReadinessSource> readinessSource;
    WaitHook waitHook;
    std::mutex wakeHookMutex;
    std::shared_ptr<WakeHook> wakeHook;
    std::shared_ptr<ReadinessSource> wakeReadinessSource;
    WakeCoalescer wakeCoalescer;
    std::uint64_t lastId = 0;
#ifdef _WIN32
    std::mutex wakeMutex;
    std::condition_variable wakeCondition;
#else
    WakePipe wakePipe;
    std::vector<pollfd> pollFds;
    std::vector<PollEntry> pollEntries;
    std::uint64_t watchRevision = 1;
    std::uint64_t builtWatchRevision = 0;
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

EventLoop::~EventLoop() { impl_->teardown(); }

bool EventLoop::Poster::post(Callback callback) const {
    const auto impl = impl_.lock();
    return impl && impl->post(std::move(callback));
}

bool EventLoop::post(Callback callback) {
    return poster().post(std::move(callback));
}

Clock::Time EventLoop::now() const noexcept { return impl_->clock->now(); }

EventLoop::TimerId EventLoop::addTimer(int ms, bool repeating, Callback callback) {
    if (ms < 0 || (ms == 0 && repeating) || !callback) {
        throw std::invalid_argument("Invalid EventLoop timer");
    }
    const auto impl = impl_;
    const auto id = nextId(impl->lastId);
    const auto delay = Time(ms);
    const auto due = deadlineAfter(impl->clock->now(), delay);
    const auto previous = impl->nextTimerDeadline();
    impl->scheduleTimer(id, due, repeating ? delay : Time::zero(),
                        std::make_shared<Callback>(std::move(callback)));
    impl->notifyTimerChanged(previous);
    return id;
}

bool EventLoop::cancelTimer(TimerId id) {
    const auto impl = impl_;
    return impl->eraseTimer(id);
}

std::size_t EventLoop::activeTimerCount() const noexcept { return impl_->timers.size(); }

std::optional<int> EventLoop::nextTimerDelayMs() const noexcept {
    return impl_->nextTimerDelayMs();
}

void EventLoop::setTimerChangedHook(Callback hook) {
    impl_->timerChangedHook = hook ? std::make_shared<Callback>(std::move(hook)) : nullptr;
}

void EventLoop::setWaitHook(WaitHook hook, WakeHook wakeHook) {
    impl_->setWaitHook(std::move(hook), std::move(wakeHook));
}

void EventLoop::setReadinessSource(std::shared_ptr<ReadinessSource> source) {
    impl_->setReadinessSource(std::move(source));
}

EventLoop::FdWatchId EventLoop::addFdWatch(int fd, bool readable, Callback callback) {
    return addReadinessWatch(
        fd, readable ? ReadinessMask::Readable : ReadinessMask::Writable, std::move(callback));
}

EventLoop::FdWatchId EventLoop::addReadinessWatch(
    int fd, ReadinessMask interest, Callback callback) {
    return impl_->addWatch(fd, interest, std::move(callback));
}

bool EventLoop::removeFdWatch(FdWatchId id) {
    const auto impl = impl_;
    return impl->removeFdWatch(id);
}

std::size_t EventLoop::activeFdWatchCount() const noexcept { return impl_->watches.size(); }

std::vector<ReadinessWatch> EventLoop::readinessWatches() const {
    return impl_->readinessWatches();
}

bool EventLoop::queueScriptedReadiness(int fd, ReadinessMask events) {
    return impl_->queueScriptedReadiness(fd, events);
}

void EventLoop::wake() noexcept { impl_->wake(); }

bool EventLoop::runOnce(int timeoutMs) {
    const auto impl = impl_;
    return impl->runOnce(timeoutMs);
}

bool EventLoop::pumpNonBlocking() { return runOnce(0); }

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

bool HeadlessEventLoop::triggerFdReady(int fd, bool readable) {
    return triggerFdReady(fd, readable ? ReadinessMask::Readable : ReadinessMask::Writable);
}

bool HeadlessEventLoop::triggerFdReady(int fd, ReadinessMask events) {
    return queueScriptedReadiness(fd, events);
}

} // namespace nuski
