// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/core/cli.h>
#include <nuski/core/event_loop.h>
#include <nuski/core/fs.h>
#include <nuski/core/ipc.h>
#include <nuski/core/reactive.h>
#include <nuski/core/signal.h>
#include <nuski/core/theme.h>
#include <nuski/core/thread_pool.h>
#include <nuski/core/weak_ref.h>

#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <iterator>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <source_location>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#endif

namespace {

using namespace nuski;
using namespace std::chrono_literals;

void check(bool condition, std::string_view message,
           std::source_location location = std::source_location::current()) {
    if (!condition) {
        throw std::runtime_error(std::string(location.file_name()) + ":" +
                                 std::to_string(location.line()) + ": " + std::string(message));
    }
}

template<class Exception, class Fn>
void throws(Fn&& fn, std::source_location location = std::source_location::current()) {
    try {
        fn();
    } catch (const Exception&) {
        return;
    }
    check(false, "Expected exception", location);
}

struct Receiver : WeakAnchor {
    ~Receiver() { detachLifetime(); }
    int value = 0;
};

void testWeakGeneration() {
    WeakAnchor anchor;
    std::optional<int> storage(1);
    const WeakRef first(anchor, *storage);
    check(first.alive(), "First generation is live");
    anchor.detachLifetime();
    const WeakRef detached(anchor, *storage);
    storage.reset();
    storage.emplace(2);
    anchor.attachLifetime();
    const WeakRef second(anchor, *storage);
    check(!first.alive(), "Recycling storage cannot revive an old reference");
    check(!first.invoke([](int&) {}), "Old callback is skipped");
    check(!detached.alive(), "Reference formed while detached stays dead");
    check(second.invoke([](int& value) { ++value; }), "Current generation is callable");
    check(*storage == 3, "Callback accessed the new generation");
    const auto expired = [] {
        const auto receiver = std::make_unique<Receiver>();
        return WeakRef(*receiver);
    }();
    check(!expired.alive(), "Reference expires when anchor is destroyed");
    check(!WeakRef<int>{}.invoke([](int&) {}), "Default reference is empty");
}

void testWeakConcurrentDetach() {
    Receiver receiver;
    const WeakRef weak(receiver);
    std::promise<void> entered;
    std::promise<void> release;
    auto released = release.get_future();
    std::promise<void> detaching;
    std::promise<void> detached;
    auto finished = detached.get_future();

    std::thread caller([&] {
        weak.invoke([&](Receiver& target) {
            entered.set_value();
            released.wait();
            ++target.value;
        });
    });
    entered.get_future().wait();
    std::thread destroyer([&] {
        detaching.set_value();
        receiver.detachLifetime();
        detached.set_value();
    });
    detaching.get_future().wait();
    const auto whileActive = finished.wait_for(20ms);
    release.set_value();
    finished.get();
    caller.join();
    destroyer.join();
    check(whileActive == std::future_status::timeout, "Detach waits for active callbacks");
    check(receiver.value == 1, "Active callback finished before detach");
    check(!weak.invoke([](Receiver&) {}), "No access is allowed after detach");
}

void testSignalConnections() {
    Signal<> signal;
    int calls = 0;
    auto first = signal.connect([&] { ++calls; });
    const auto firstId = first.id();
    auto owner = std::move(first);
    check(first.id() == 0, "Moved connection relinquishes its ID");
    {
        auto second = signal.connect([&] { ++calls; });
        check(second.id() > firstId, "Connection IDs increase");
        signal.emit();
    }
    signal.emit();
    owner.disconnect();
    signal.emit();
    check(calls == 3, "Connection ownership and scope control delivery");
    auto third = signal.connect([] {});
    check(third.id() > firstId + 1, "Disconnected IDs are never recycled");
}

void testSignalNestedEmit() {
    Signal<int> signal;
    ScopedConnection next;
    ScopedConnection late;
    std::vector<int> visits;
    const auto first = signal.connect([&](int depth) {
        visits.push_back(10 + depth);
        if (depth == 0) {
            next.disconnect();
            late = signal.connect([&](int value) { visits.push_back(40 + value); });
            signal.emit(1);
        }
    });
    next = signal.connect([&](int depth) { visits.push_back(20 + depth); });
    const auto last = signal.connect([&](int depth) { visits.push_back(30 + depth); });
    signal.emit(0);
    check(visits == std::vector{10, 11, 31, 41, 30},
          "Nested emit sees new connections and outer emit skips tombstones and new slots");
}

void testSignalDestroySender() {
    auto sender = std::make_unique<Signal<>>();
    bool finished = false;
    int skipped = 0;
    auto killer = sender->connect([&] {
        sender.reset();
        finished = true;
    });
    auto next = sender->connect([&] { ++skipped; });
    sender->emit();
    check(finished, "Active callback survives sender destruction");
    check(skipped == 0, "Sender destruction cancels remaining slots");
    killer.disconnect();
    next.disconnect();
}

void testSignalDestroyReceiver() {
    Signal<> signal;
    auto receiver = std::make_unique<Receiver>();
    const WeakRef weak(*receiver);
    int calls = 0;
    const auto connection = signal.connect(weak, [&](Receiver&) {
        ++calls;
        receiver.reset();
        signal.emit();
    });
    signal.emit();
    signal.emit();
    check(calls == 1, "Nested and future emissions skip a self-destroyed receiver");
    check(!weak.alive(), "Receiver weak reference expired");

    receiver = std::make_unique<Receiver>();
    const auto disconnect = signal.connect([&] { receiver.reset(); });
    const auto guarded = signal.connect(WeakRef(*receiver), [&](Receiver&) { ++calls; });
    signal.emit();
    check(calls == 1, "A receiver destroyed by an earlier slot is skipped");
}

void testSignalException() {
    Signal<> signal;
    ScopedConnection next;
    auto throwing = signal.connect([&] {
        next.disconnect();
        throw std::runtime_error("slot failure");
    });
    next = signal.connect([] { check(false, "Disconnected slot ran"); });
    throws<std::runtime_error>([&] { signal.emit(); });
    throwing.disconnect();
    int calls = 0;
    const auto fresh = signal.connect([&] { ++calls; });
    signal.emit();
    check(calls == 1, "Signal remains usable after unwinding");
}

void testCrossThreadPost() {
    EventLoop loop;
    Receiver receiver;
    const WeakRef weak(receiver);
    const auto owner = std::this_thread::get_id();
    auto producer = std::async(std::launch::async, [&] {
        return loop.post(weak, [&](Receiver& target) {
            check(std::this_thread::get_id() == owner, "Post runs on loop thread");
            target.value = 17;
        });
    });
    check(loop.runOnce(1000), "Cross-thread post wakes loop");
    check(producer.get(), "Loop accepted post");
    check(receiver.value == 17, "Posted result delivered");
    check(loop.post(weak, [](Receiver& target) { target.value = -1; }), "Second post queued");
    receiver.detachLifetime();
    loop.runOnce();
    check(receiver.value == 17, "Post skips an expired receiver");
}

void testLoopShutdown() {
    auto loop = std::make_unique<EventLoop>();
    const auto poster = loop->poster();
    auto stopper = std::async(std::launch::async, [&] { loop->quit(); });
    loop->run();
    stopper.get();
    check(!poster.post([] {}), "A stopped loop rejects new work");
    loop.reset();
    check(!poster.post([] {}), "Posting handle expires with loop");

    loop = std::make_unique<EventLoop>();
    check(loop->post([&] { loop.reset(); }), "Loop teardown callback queued");
    check(loop->post([] { check(false, "Callback ran after loop destruction"); }), "Second callback queued");
    loop->run();
    check(!loop, "Loop can be destroyed by its own callback");
}

void testVirtualTimers() {
    const auto clock = std::make_shared<VirtualClock>();
    HeadlessEventLoop loop(clock);
    std::vector<int> visits;
    check(!loop.runOnce(-1), "Idle headless dispatch does not block");
    const auto repeat = loop.addTimer(10, true, [&] { visits.push_back(10); });
    loop.addTimer(5, false, [&] { visits.push_back(5); });
    loop.addTimer(10, false, [&] { visits.push_back(11); });
    loop.advance(4ms);
    check(!loop.runOnce(), "Timer does not fire early");
    loop.advance(6ms);
    check(loop.runOnce(), "Due timers fire");
    check(visits == std::vector{5, 10, 11}, "Timers sort by deadline, then registration order");
    clock->advance(100ms);
    loop.run();
    check(visits == std::vector{5, 10, 11, 10}, "Repeating timer coalesces overdue ticks");
    check(loop.cancelTimer(repeat), "Repeating timer cancelled");
    check(!loop.cancelTimer(repeat), "Already cancelled timer is absent");
    loop.advance(10ms);
    check(!loop.runOnce(), "No periodic work remains");
    throws<std::invalid_argument>([&] { loop.addTimer(0, true, [] {}); });
    throws<std::invalid_argument>([&] { clock->advance(-1ms); });
}

void testTimerCancellation() {
    HeadlessEventLoop loop;
    EventLoop::TimerId next = 0;
    loop.addTimer(0, false, [&] {
        check(loop.activeTimerCount() == 1, "Expired one-shot timer is inactive");
        check(loop.cancelTimer(next), "Next due timer cancelled");
    });
    next = loop.addTimer(0, false, [] { check(false, "Cancelled timer ran"); });
    check(loop.activeTimerCount() == 2, "Both timers registered");
    loop.run();
    check(loop.activeTimerCount() == 0, "Cancelled timer was removed during dispatch");
    check(!loop.runOnce(), "Cancelled timer was removed during dispatch");
}

void testLoopClockAndTimerCount() {
    const auto clock = std::make_shared<VirtualClock>();
    HeadlessEventLoop loop(clock);
    check(loop.now() == Clock::Time::zero(), "Virtual clock starts at zero");
    loop.advance(7ms);
    check(loop.now() == Clock::Time(7), "EventLoop exposes clock time");
    const auto repeat = loop.addTimer(10, true, [] {});
    loop.addTimer(0, false, [] {});
    check(loop.activeTimerCount() == 2, "Timer count tracks registration");
    loop.run();
    check(loop.activeTimerCount() == 1, "One-shot timer expires");
    check(loop.cancelTimer(repeat), "Repeating timer cancellation");
    check(loop.activeTimerCount() == 0, "Timer count tracks cancellation");
}

void testNextTimerDelay() {
    const auto clock = std::make_shared<VirtualClock>();
    HeadlessEventLoop loop(clock);
    check(!loop.nextTimerDelayMs(), "Empty loop has no host deadline");
    const auto distant = loop.addTimer(std::numeric_limits<int>::max(), false, [] {});
    check(loop.nextTimerDelayMs() == std::numeric_limits<int>::max(), "Maximum timer delay fits");
    loop.addTimer(8, false, [] {});
    clock->advance(3ms);
    check(loop.nextTimerDelayMs() == 5, "Host delay tracks the earliest timer");
    check(!loop.pumpNonBlocking(), "Pumping leaves future timers pending");
    clock->advance(5ms);
    check(loop.nextTimerDelayMs() == 0, "Exact deadline is due");
    clock->advance(40ms);
    check(loop.nextTimerDelayMs() == 0, "Overdue timer has zero delay");
    check(loop.pumpNonBlocking(), "Pump fires overdue one-shot");
    check(loop.cancelTimer(distant), "Distant timer remains cancellable");
    check(!loop.nextTimerDelayMs(), "Last cancellation clears the deadline");
    clock->advance(Clock::Time::max() - loop.now() - 2ms);
    loop.addTimer(10, false, [] {});
    check(loop.nextTimerDelayMs() == 2, "Saturated deadline stays within the clock range");
}

void testTimerChangedHook() {
    HeadlessEventLoop loop;
    std::vector<std::optional<int>> delays;
    loop.setTimerChangedHook([&] { delays.push_back(loop.nextTimerDelayMs()); });
    const auto repeat = loop.addTimer(10, true, [] {});
    const auto later = loop.addTimer(30, false, [] {});
    const auto tied = loop.addTimer(10, false, [] {});
    check(loop.cancelTimer(tied), "Tied timer removed");
    check(loop.cancelTimer(later), "Later timer removed");
    check(!loop.cancelTimer(later), "Missing timer ignored");
    check(delays == std::vector<std::optional<int>>{10}, "Only the first add changes the deadline");

    const auto earlier = loop.addTimer(4, false, [] {});
    loop.advance(1ms);
    check(loop.cancelTimer(earlier), "Earlier timer cancelled");
    check(delays == std::vector<std::optional<int>>{10, 4, 9}, "Hook observes earlier add and cancel");
    loop.advance(25ms);
    check(loop.pumpNonBlocking(), "Overdue repeating timer fires once");
    check(delays == std::vector<std::optional<int>>{10, 4, 9, 10},
          "Hook sees one coalesced reschedule without a transient empty queue");
    check(loop.cancelTimer(repeat), "Repeating timer cancelled");
    loop.addTimer(0, false, [] {});
    check(loop.pumpNonBlocking(), "Immediate one-shot fires");
    check(delays == std::vector<std::optional<int>>{10, 4, 9, 10, std::nullopt, 0, std::nullopt},
          "Hook disarms the host on last cancellation and one-shot expiry");
}

void testTimerHookLifetime() {
    auto loop = std::make_unique<HeadlessEventLoop>();
    const auto later = loop->addTimer(20, false, [] {});
    int calls = 0;
    loop->setTimerChangedHook([&] {
        ++calls;
        loop->setTimerChangedHook({});
        check(loop->cancelTimer(later), "Detached hook can cancel another timer");
    });
    const auto earlier = loop->addTimer(5, false, [] {});
    check(loop->cancelTimer(earlier), "Earlier timer removed after hook detached");
    check(calls == 1, "Detached hook stays inactive");

    loop->addTimer(0, false, [] { check(false, "Timer ran after loop teardown"); });
    loop->setTimerChangedHook([&] { loop.reset(); });
    check(loop->pumpNonBlocking(), "Expiry hook ran during pump");
    check(!loop, "Hook can destroy the loop before timer dispatch");
}

void testWaitHook() {
    EventLoop loop;
    int calls = 0;
    int firstTimeout = -1;
    int secondTimeout = -1;
    bool firstPending = true;
    bool secondPending = false;
    loop.setWaitHook([&](int timeoutMs, std::function<bool()> hasPending) {
        ++calls;
        if (calls == 1) {
            firstTimeout = timeoutMs;
            firstPending = hasPending();
        } else {
            secondTimeout = timeoutMs;
            secondPending = hasPending();
        }
    });
    check(!loop.runOnce(5), "Empty wait hook dispatch has no work");
    check(loop.post([] {}), "Post accepted");
    check(loop.runOnce(5), "Posted callback dispatched after wait hook");
    check(calls == 2, "Wait hook invoked for each blocking dispatch");
    check(firstTimeout == 5 && !firstPending, "Wait hook receives timeout and empty state");
    check(secondTimeout == 0 && secondPending, "Wait hook observes pending post");
}

struct MockNativeWaiter {
    void signal() {
        {
            std::lock_guard lock(mutex);
            signaled = true;
        }
        ++wakeCalls;
        cv.notify_one();
    }

    void wait(int timeoutMs, const std::function<bool()>& hasPending) {
        std::unique_lock lock(mutex);
        if (timeoutMs == 0 || hasPending() || signaled) {
            signaled = false;
            return;
        }
        ++waitEntries;
        enteredCv.notify_all();
        const auto ready = [&] { return signaled; };
        if (timeoutMs < 0) {
            cv.wait(lock, ready);
        } else {
            cv.wait_for(lock, std::chrono::milliseconds(timeoutMs), ready);
        }
        signaled = false;
    }

    bool waitUntilWaiting(int targetEntries) {
        std::unique_lock lock(mutex);
        return enteredCv.wait_for(lock, 2s, [&] { return waitEntries >= targetEntries; });
    }

    std::mutex mutex;
    std::condition_variable cv;
    std::condition_variable enteredCv;
    bool signaled = false;
    int waitEntries = 0;
    std::atomic<int> wakeCalls{0};
};

void testWakeCoalescer() {
    WakeCoalescer coalescer;
    check(!coalescer.pending(), "WakeCoalescer starts clear");
    check(coalescer.request(), "First request triggers edge");
    check(!coalescer.request(), "Second request coalesces");
    check(coalescer.pending(), "Pending latch remains set");
    check(coalescer.consume(), "Consume returns latched state");
    check(!coalescer.consume(), "Second consume sees clear state");
    check(coalescer.request(), "Request triggers again after consume");
    coalescer.reset();
    check(!coalescer.pending(), "Reset clears pending state");
}

void testWakeHookScenarios() {
    MockNativeWaiter waiter;
    EventLoop loop;
    loop.setWaitHook(
        [&](int timeoutMs, std::function<bool()> hasPending) {
            waiter.wait(timeoutMs, hasPending);
        },
        [&] { waiter.signal(); });

    // Wake-before-wait: bare wake() must not sleep for 5,000 ms.
    loop.wake();
    auto start = std::chrono::steady_clock::now();
    check(!loop.runOnce(5000), "Bare wake before wait returns without callbacks");
    auto elapsed = std::chrono::steady_clock::now() - start;
    check(elapsed < 500ms, "Wake before wait did not sleep until timeout");

    // Bare wake() during blocking wait.
    bool enteredWakeWait = false;
    start = std::chrono::steady_clock::now();
    std::thread waker([&] {
        enteredWakeWait = waiter.waitUntilWaiting(1);
        loop.wake();
    });
    const bool wakeRan = loop.runOnce(5000);
    waker.join();
    check(enteredWakeWait, "Wait hook entered blocking wait for bare wake");
    check(!wakeRan, "Bare wake during wait unblocks promptly");
    check(std::chrono::steady_clock::now() - start < 500ms, "Bare wake interrupted wait hook");

    // Cross-thread post() during blocking wait.
    int ran = 0;
    bool enteredPostWait = false;
    bool postAccepted = false;
    start = std::chrono::steady_clock::now();
    std::thread poster([&] {
        enteredPostWait = waiter.waitUntilWaiting(2);
        postAccepted = loop.post([&] { ++ran; });
    });
    const bool postRan = loop.runOnce(5000);
    poster.join();
    check(enteredPostWait, "Wait hook entered blocking wait for cross-thread post");
    check(postAccepted, "Cross-thread post accepted");
    check(postRan, "Cross-thread post ran after interrupting wait hook");
    check(ran == 1, "Posted callback ran once");
    check(std::chrono::steady_clock::now() - start < 500ms, "Post interrupted wait hook");

    // quit() interrupting unbounded blocking wait.
    bool enteredQuitWait = false;
    start = std::chrono::steady_clock::now();
    std::thread quitter([&] {
        enteredQuitWait = waiter.waitUntilWaiting(3);
        loop.quit();
    });
    loop.run();
    quitter.join();
    check(enteredQuitWait, "Wait hook entered blocking wait for quit");
    check(std::chrono::steady_clock::now() - start < 500ms, "Quit interrupted wait hook");
    check(waiter.wakeCalls.load() >= 4, "WakeHook fired for wake, post, and quit");
}

void testPostAtWaitBoundary() {
    MockNativeWaiter waiter;
    EventLoop loop;
    std::promise<void> checked;
    auto ready = checked.get_future();
    std::promise<void> posted;
    auto done = posted.get_future();
    bool pending = false;
    bool ran = false;
    loop.setWaitHook([&](int timeoutMs, std::function<bool()> hasPending) {
        const bool before = hasPending();
        checked.set_value();
        done.wait();
        pending = !before && hasPending();
        // Simulate the gap after the native hook's last check and before sleep.
        waiter.wait(timeoutMs, [before] { return before; });
    }, [&] { waiter.signal(); });
    std::thread worker([&] {
        ready.wait();
        loop.post([&] { ran = true; });
        posted.set_value();
    });
    const auto start = std::chrono::steady_clock::now();
    loop.runOnce(5000);
    worker.join();
    check(pending && ran, "Post at the wait boundary is visible and dispatched");
    check(std::chrono::steady_clock::now() - start < 500ms, "Native wake survives the wait boundary");
    loop.setWaitHook({});
}

void testWakeHookMultiThreadStress() {
    constexpr int workerCount = 4;
    constexpr int postsPerWorker = 500;
    constexpr int totalPosts = workerCount * postsPerWorker;

    MockNativeWaiter waiter;
    EventLoop loop;
    loop.setWaitHook(
        [&](int timeoutMs, std::function<bool()> hasPending) {
            waiter.wait(timeoutMs, hasPending);
        },
        [&] { waiter.signal(); });

    std::atomic<int> completed{0};
    std::atomic<int> rejected{0};
    std::promise<void> go;
    const auto startSignal = go.get_future().share();
    const auto poster = loop.poster();
    std::vector<std::thread> workers;
    workers.reserve(workerCount);
    for (int w = 0; w < workerCount; ++w) {
        workers.emplace_back([&, startSignal] {
            startSignal.wait();
            for (int i = 0; i < postsPerWorker; ++i) {
                if (!poster.post([&] { completed.fetch_add(1, std::memory_order_relaxed); })) {
                    rejected.fetch_add(1, std::memory_order_relaxed);
                }
            }
        });
    }

    const auto start = std::chrono::steady_clock::now();
    go.set_value();
    while (completed.load(std::memory_order_relaxed) < totalPosts) {
        loop.runOnce(5000);
        check(std::chrono::steady_clock::now() - start < 2000ms,
              "Lost wakeup detected during multi-thread stress");
    }
    for (auto& worker : workers) worker.join();
    const auto elapsed = std::chrono::steady_clock::now() - start;
    check(rejected.load() == 0, "All stress posts accepted");
    check(completed.load() == totalPosts, "All stress posts executed");
    check(elapsed < 500ms, "Stress test completed well below 500 ms with zero lost wakeups");
    loop.setWaitHook({});
}

void testObservableAndBatch() {
    Observable<int> count{1};
    check(count.get() == 1 && count.version() == 0, "Observable initializes cleanly");

    std::vector<int> seen;
    const auto conn = count.subscribe([&](const int& value) { seen.push_back(value); });
    count.set(1);
    check(count.version() == 0 && seen.empty(), "Equal set suppresses version and notifications");

    count.set(2);
    check(count.version() == 1 && seen == std::vector{2}, "Distinct set notifies subscriber");

    {
        ReactiveBatch outer;
        count.set(3);
        {
            ReactiveBatch inner;
            count.set(4);
            count.set(5);
        }
        check(seen == std::vector{2}, "Nested batch defers notifications until outermost exit");
        count.set(6);
    }
    check(seen == std::vector{2, 6}, "Outermost ReactiveBatch coalesces writes into one flush");
    int calls = 0;
    auto other = count.subscribe([&] { ++calls; });
    count.set(7);
    other.disconnect();
    count.set(8);
    check(calls == 1 && seen == std::vector{2, 6, 7, 8},
          "Disconnecting one observer keeps the other subscribed");
}

void testComputedLazyAndCutoff() {
    Observable<int> source{2};
    int parityEvals = 0;
    int labelEvals = 0;
    auto parity = Computed<int>::make([&] {
        ++parityEvals;
        return source.get() % 2;
    }, source);
    auto label = makeComputed([&] {
        ++labelEvals;
        return parity.get() == 0 ? std::string("even") : std::string("odd");
    }, parity);

    check(parityEvals == 0, "Parity computed evaluates lazily");
    check(labelEvals == 0, "Label computed evaluates lazily");
    check(label.get() == "even", "First get evaluates chain");
    check(parityEvals == 1, "Parity evaluated once");
    check(labelEvals == 1, "Label evaluated once");
    check(label.get() == "even", "Cached get avoids recomputation");
    check(parityEvals == 1, "Cached get did not re-evaluate parity");
    check(labelEvals == 1, "Cached get did not re-evaluate label");

    std::vector<std::string> observed;
    auto conn = label.subscribe([&](const std::string& text) { observed.push_back(text); });
    const auto parityVer = parity.version();
    source.set(4);
    check(parityEvals == 2, "Parity recomputed on upstream change");
    check(parity.version() == parityVer, "Unchanged Computed value preserves version");
    check(labelEvals == 1, "Early cutoff skips downstream evaluation");
    check(observed.empty(), "Early cutoff suppresses downstream notification");

    source.set(5);
    check(parity.version() == parityVer + 1, "Changed Computed value advances version");
    check(label.get() == "odd", "Downstream value updated");
    check(labelEvals == 2, "Downstream evaluated once");
    check(observed == std::vector<std::string>{"odd"}, "Downstream notified once");

    conn.disconnect();
    source.set(6);
    check(parityEvals == 3, "Unsubscribed upstream does not eagerly evaluate");
    check(labelEvals == 2, "Unsubscribed Computed returns to lazy evaluation");
    check(label.get() == "even", "Lazy get refreshes after disconnect");
    check(labelEvals == 3, "Lazy get evaluated label once after disconnect");
}

void testComputedDiamondGlitchFree() {
    Observable<int> root{1};
    auto left = makeComputed([&] { return root.get() * 2; }, root);
    auto right = makeComputed([&] { return root.get() + 10; }, root);
    int sinkEvals = 0;
    auto sink = makeComputed([&] {
        ++sinkEvals;
        return left.get() + right.get();
    }, left, right);

    std::vector<int> values;
    const auto sinkConn = sink.subscribe([&](const int& value) { values.push_back(value); });
    check(sink.get() == 13, "Initial diamond value computed");
    check(sinkEvals == 1, "Initial diamond evaluated once");

    root.set(5);
    check(sink.get() == 25, "Diamond updated consistently");
    check(sinkEvals == 2, "Single write evaluates diamond sink exactly once");
    check(values == std::vector{25}, "Single write notifies diamond observer once without glitch");

    Observable<int> a{1};
    Observable<int> b{2};
    auto sum = makeComputed([&] { return a.get() + b.get(); }, a, b);
    auto diff = makeComputed([&] { return a.get() - b.get(); }, a, b);
    int combinedEvals = 0;
    auto combined = makeComputed([&] {
        ++combinedEvals;
        return sum.get() * 100 + diff.get();
    }, sum, diff);
    std::vector<int> batchValues;
    const auto combinedConn = combined.subscribe([&](const int& v) { batchValues.push_back(v); });
    check(combined.get() == 299, "Initial two-source diamond computed");
    check(combinedEvals == 1, "Initial two-source diamond evaluated once");

    {
        ReactiveBatch batch;
        a.set(10);
        b.set(4);
    }
    check(combined.get() == 1406, "Batched two-source diamond reflects both writes");
    check(combinedEvals == 2, "Diamond sink evaluates exactly once per ReactiveBatch");
    check(batchValues == std::vector{1406}, "Diamond observer fires once per ReactiveBatch");

    {
        ReactiveBatch batch;
        a.set(20);
        check(combined.get() == 2416, "In-batch get returns fresh value immediately");
    }
    check(batchValues == std::vector{1406, 2416},
          "In-batch get still notifies subscriber once on batch exit");
}

void testComputedCycleDetection() {
    Observable<int> trigger{1};
    Computed<int>* selfPtr = nullptr;
    auto selfCycle = Computed<int>::make([&] {
        return trigger.get() + selfPtr->get();
    }, trigger);
    selfPtr = &selfCycle;
    throws<std::logic_error>([&] { (void)selfCycle.get(); });

    bool enableCycle = true;
    Computed<int>* bPtr = nullptr;
    auto nodeA = Computed<int>::make([&] {
        return enableCycle ? (trigger.get() + bPtr->get()) : (trigger.get() * 3);
    }, trigger);
    auto nodeB = Computed<int>::make([&] {
        return nodeA.get() + 1;
    }, nodeA);
    bPtr = &nodeB;

    throws<std::logic_error>([&] { (void)nodeA.get(); });
    enableCycle = false;
    check(nodeB.get() == 4, "Computed recovers cleanly after cycle exception");
}

void testReactiveBindAndLifetime() {
    Observable<int> value{10};
    auto doubled = makeComputed([&] { return value.get() * 2; }, value);
    auto receiver = std::make_unique<Receiver>();
    const WeakRef weak(*receiver);

    const auto bindObs = bindObservable(value, weak, [](Receiver& target, int current) {
        target.value = current;
    });
    check(receiver->value == 10, "bindObservable invokes immediately with initial value");
    value.set(15);
    check(receiver->value == 15, "bindObservable updates target on change");

    int computedBound = 0;
    const auto bindComp = bindObservable(doubled, weak, [&](Receiver&, int current) {
        computedBound = current;
    });
    check(computedBound == 30, "bindObservable works on Computed initial value");
    value.set(20);
    check(computedBound == 40, "bindObservable updates on Computed change");

    // Observer disconnecting self and next slot during emission.
    ScopedConnection first;
    ScopedConnection second;
    int secondCalls = 0;
    first = value.subscribe([&](const int&) {
        first.disconnect();
        second.disconnect();
    });
    second = value.subscribe([&](const int&) { ++secondCalls; });
    value.set(21);
    check(secondCalls == 0, "Disconnected sibling observer skipped during emission");

    // WeakRef target destroyed by an earlier observer during emission.
    int guardedCalls = 0;
    const auto killer = value.subscribe([&](const int&) { receiver.reset(); });
    const auto guarded = value.subscribe(weak, [&](Receiver&, const int&) { ++guardedCalls; });
    value.set(22);
    check(!weak.alive() && guardedCalls == 0, "Destroyed WeakRef skipped with zero UAF");

    // Queued Computed destroyed by upstream observer before its turn in flush.
    auto ephemeral = std::make_unique<Computed<int>>(
        Computed<int>::make([&] { return value.get() + 1; }, value));
    int ephemeralCalls = 0;
    const auto ephConn = ephemeral->subscribe([&](const int&) { ++ephemeralCalls; });
    const auto destroyEph = value.subscribe([&](const int&) { ephemeral.reset(); });
    value.set(23);
    check(!ephemeral && ephemeralCalls == 0,
          "Queued Computed destroyed mid-flush is skipped cleanly");
}

std::int64_t expectedFanOutSum(int rootValue, std::size_t midCount, std::size_t leafCount) {
    std::int64_t total = 0;
    for (std::size_t i = 0; i < leafCount; ++i) {
        const auto mid = static_cast<std::int64_t>(rootValue) + static_cast<std::int64_t>(i % midCount);
        total += mid * 2 + static_cast<std::int64_t>(i);
    }
    return total;
}

void testReactive10kFanOut() {
    constexpr std::size_t midCount = 100;
    constexpr std::size_t leafCount = 10000;
    Observable<int> root{1};
    std::vector<Computed<int>> midLayer;
    midLayer.reserve(midCount);
    for (std::size_t i = 0; i < midCount; ++i) {
        midLayer.push_back(makeComputed([&root, i] {
            return root.get() + static_cast<int>(i);
        }, root));
    }
    std::vector<Computed<int>> leaves;
    std::vector<ScopedConnection> conns;
    leaves.reserve(leafCount);
    conns.reserve(leafCount);
    std::size_t evalCount = 0;
    std::size_t notifyCount = 0;
    std::int64_t sum = 0;
    for (std::size_t i = 0; i < leafCount; ++i) {
        const auto& parent = midLayer[i % midCount];
        leaves.push_back(makeComputed([&parent, &evalCount, i] {
            ++evalCount;
            return parent.get() * 2 + static_cast<int>(i);
        }, parent));
        conns.push_back(leaves.back().subscribe([&](const int& value) {
            ++notifyCount;
            sum += value;
        }));
    }

    root.set(2);
    check(evalCount == leafCount, "10k fan-out evaluates every leaf once");
    check(notifyCount == leafCount, "10k fan-out notifies every subscriber once");
    check(sum == expectedFanOutSum(2, midCount, leafCount), "10k fan-out computes exact sum");

    sum = 0;
    {
        ReactiveBatch batch;
        root.set(3);
        root.set(4);
        root.set(5);
    }
    check(evalCount == leafCount * 2, "Batched 10k fan-out evaluates once per batch");
    check(notifyCount == leafCount * 2, "Batched 10k fan-out notifies once per batch");
    check(sum == expectedFanOutSum(5, midCount, leafCount), "Batched 10k fan-out sum matches");
}

void testReactiveDeepOrderAndThreadLocal() {
    constexpr std::size_t depthCount = 64;
    Observable<int> root{0};
    std::vector<Computed<int>> chain;
    chain.reserve(depthCount);
    chain.push_back(makeComputed([&] { return root.get() + 1; }, root));
    for (std::size_t i = 1; i < depthCount; ++i) {
        const auto& prev = chain[i - 1];
        chain.push_back(makeComputed([&prev] { return prev.get() + 1; }, prev));
    }

    std::vector<std::size_t> order;
    std::vector<ScopedConnection> conns;
    conns.reserve(depthCount + 1);
    for (std::size_t i = depthCount; i > 0; --i) {
        const auto depth = i;
        conns.push_back(chain[depth - 1].subscribe([&, depth](const int&) {
            order.push_back(depth);
        }));
    }
    conns.push_back(root.subscribe([&](const int&) { order.push_back(0); }));

    root.set(7);
    check(order.size() == depthCount + 1, "All deep chain depths notified");
    for (std::size_t i = 0; i <= depthCount; ++i) {
        check(order[i] == i, "Depth-bucket scheduler dispatches strictly by ascending depth");
    }

    // Re-entrant lower-depth mutation scheduled mid-flush runs before higher-depth nodes.
    Observable<int> primary{1};
    Observable<int> secondary{1};
    auto mid = makeComputed([&] { return primary.get() * 2; }, primary);
    auto leaf = makeComputed([&] { return mid.get() + 1; }, mid);
    std::vector<int> trace;
    const auto cMid = mid.subscribe([&](const int&) {
        trace.push_back(1);
        secondary.set(2);
    });
    const auto cSec = secondary.subscribe([&](const int&) { trace.push_back(0); });
    const auto cLeaf = leaf.subscribe([&](const int&) { trace.push_back(2); });
    primary.set(2);
    check(trace == std::vector{1, 0, 2},
          "Lower-depth node scheduled mid-flush preempts higher-depth queued node");

    // Per-thread thread_local scheduler isolates concurrent batches across threads.
    Observable<int> mainObs{1};
    int mainSeen = 0;
    const auto mainConn = mainObs.subscribe([&](const int& v) { mainSeen = v; });
    {
        ReactiveBatch mainBatch;
        mainObs.set(10);
        int workerImmediate = 0;
        int workerBatched = 0;
        std::thread worker([&] {
            Observable<int> workerObs{1};
            auto workerComp = makeComputed([&] { return workerObs.get() * 3; }, workerObs);
            int workerLatest = 0;
            const auto wc = workerComp.subscribe([&](const int& v) { workerLatest = v; });
            workerObs.set(4);
            workerImmediate = workerLatest;
            {
                ReactiveBatch workerBatch;
                workerObs.set(5);
                workerObs.set(6);
            }
            workerBatched = workerLatest;
        });
        worker.join();
        check(workerImmediate == 12, "Worker thread flushed independently during main batch");
        check(workerBatched == 18, "Worker thread batch flushed independently");
        check(mainSeen == 0, "Main thread batch remained deferred across worker flush");
    }
    check(mainSeen == 10, "Main thread batch flushed on exit");
}

void testPostBurst() {
    EventLoop loop;
    constexpr int total = 10000;
    int count = 0;
    for (int i = 0; i != total; ++i) {
        check(loop.post([&] { ++count; }), "Burst post accepted");
    }
    check(loop.runOnce(0), "Burst posts dispatch in one turn");
    check(count == total, "Burst posts dispatch exactly once");
    check(!loop.runOnce(0), "Wake pipe drained with no remaining work");
}

#ifndef _WIN32
struct Pipe {
    Pipe() { check(::pipe(fds) == 0, "Pipe created"); }
    ~Pipe() {
        ::close(fds[0]);
        ::close(fds[1]);
    }
    int fds[2]{};
};

void testFdWatch() {
    const Pipe pipe;
    EventLoop loop;
    EventLoop::FdWatchId readWatch = 0;
    EventLoop::FdWatchId skipped = 0;
    EventLoop::FdWatchId writeWatch = 0;
    readWatch = loop.addFdWatch(pipe.fds[0], true, [&] {
        char byte = 0;
        check(::read(pipe.fds[0], &byte, 1) == 1, "Descriptor can be read");
        check(byte == 'n', "Descriptor delivers the written byte");
        check(loop.removeFdWatch(readWatch), "Callback removed its own watch");
        check(loop.removeFdWatch(skipped), "Callback removed the next watch");
    });
    skipped = loop.addFdWatch(pipe.fds[0], true, [] { check(false, "Removed watch ran"); });
    check(!loop.runOnce(), "Empty pipe is not ready for reads");
    writeWatch = loop.addFdWatch(pipe.fds[1], false, [&] {
        check(loop.removeFdWatch(writeWatch), "Pipe is ready for writes");
        check(::write(pipe.fds[1], "n", 1) == 1, "Byte written");
    });
    check(loop.runOnce(100), "Writable watch ran");
    check(loop.runOnce(100), "Readable watch ran");
    check(!loop.runOnce(), "Removed watches stay inactive");
}

void testFdWatchWithWaitHook() {
    const Pipe pipe;
    EventLoop loop;
    int lastTimeout = -1;
    bool lastPending = false;
    bool writeDuringWait = false;
    loop.setWaitHook([&](int timeoutMs, std::function<bool()> hasPending) {
        lastTimeout = timeoutMs;
        lastPending = hasPending();
        if (writeDuringWait) {
            writeDuringWait = false;
            check(::write(pipe.fds[1], "b", 1) == 1, "Byte written during wait hook");
        }
    });

    std::string received;
    const auto watch = loop.addFdWatch(pipe.fds[0], true, [&] {
        char byte = 0;
        check(::read(pipe.fds[0], &byte, 1) == 1, "Watch read byte under wait hook");
        received.push_back(byte);
    });
    check(loop.activeFdWatchCount() == 1, "Watch registered under wait hook");

    check(::write(pipe.fds[1], "a", 1) == 1, "Byte written before wait hook");
    check(loop.runOnce(5000), "Pre-ready fd watch dispatched under wait hook");
    check(lastTimeout == 0, "Pre-ready fd watch avoids blocking wait hook");
    check(lastPending, "Wait hook observes pending readiness");
    check(received == "a", "Pre-ready byte delivered");

    writeDuringWait = true;
    check(loop.runOnce(100), "Fd watch becoming ready during wait hook dispatched");
    check(received == "ab", "Post-wait ready byte delivered");

    check(loop.removeFdWatch(watch), "Watch removed under wait hook");
    check(loop.activeFdWatchCount() == 0, "No watches remain");
    check(::write(pipe.fds[1], "c", 1) == 1, "Byte written after watch removal");
    check(!loop.runOnce(0), "Removed watch does not fire under wait hook");
}
#endif

struct ScriptedReadinessSource final : ReadinessSource {
    void onWatchAdded(const ReadinessWatch& watch) override {
        if (onAddedHook) {
            onAddedHook(watch);
        }
        added.push_back(watch.id);
    }

    void onWatchRemoved(std::uint64_t id) override {
        if (onRemovedHook) {
            onRemovedHook(id);
        }
        removed.push_back(id);
    }

    bool poll(int timeoutMs, std::vector<ReadinessEvent>& out) override {
        lastTimeout = timeoutMs;
        ++pollCalls;
        if (batches.empty()) {
            return false;
        }
        auto batch = std::move(batches.front());
        batches.pop_front();
        const bool any = !batch.empty();
        for (const auto& ev : batch) {
            out.push_back(ev);
        }
        return any;
    }

    void wake() noexcept override { ++wakeCalls; }

    std::function<void(const ReadinessWatch&)> onAddedHook;
    std::function<void(std::uint64_t)> onRemovedHook;
    std::vector<std::uint64_t> added;
    std::vector<std::uint64_t> removed;
    std::deque<std::vector<ReadinessEvent>> batches;
    int lastTimeout = -1;
    int pollCalls = 0;
    std::atomic<int> wakeCalls{0};
};

void testPumpNonBlocking() {
    auto source = std::make_shared<ScriptedReadinessSource>();
    EventLoop loop;
    loop.setReadinessSource(source);
    check(!loop.pumpNonBlocking(), "Idle pump returns false");
    check(source->lastTimeout == 0, "Idle pump polls readiness without waiting");

    std::vector<int> visits;
    const auto watch = loop.addFdWatch(42, true, [&] { visits.push_back(3); });
    source->batches.push_back({ReadinessEvent{watch, 42, ReadinessMask::Readable}});
    loop.addTimer(0, false, [&] { visits.push_back(2); });
    check(loop.post([&] {
        visits.push_back(1);
        throws<std::logic_error>([&] { loop.pumpNonBlocking(); });
        check(loop.post([&] { visits.push_back(4); }), "Nested post queued");
    }), "Pump accepts posted work");
    check(loop.pumpNonBlocking(), "Pump reports dispatched work");
    check(visits == std::vector{1, 2, 3}, "One pump dispatches posts, due timers and ready watches");
    check(loop.pumpNonBlocking(), "Next pump dispatches nested post");
    check(visits == std::vector{1, 2, 3, 4}, "Nested post runs exactly once");
    check(!loop.pumpNonBlocking(), "Drained pump is idle");
    check(loop.removeFdWatch(watch), "Host watch removed");
}

void testHeadlessReadinessWatches() {
    HeadlessEventLoop loop;
    check(loop.activeFdWatchCount() == 0, "Headless loop starts with zero watches");
    throws<std::invalid_argument>([&] { (void)loop.addFdWatch(-1, true, [] {}); });
    throws<std::invalid_argument>([&] { (void)loop.addFdWatch(1, true, {}); });
    throws<std::invalid_argument>([&] {
        (void)loop.addReadinessWatch(1, ReadinessMask::None, [] {});
    });

    std::vector<int> visits;
    EventLoop::FdWatchId r1 = 0;
    EventLoop::FdWatchId r2 = 0;
    bool removeOnFirst = false;
    r1 = loop.addFdWatch(42, true, [&] {
        visits.push_back(1);
        if (removeOnFirst) {
            check(loop.removeFdWatch(r1), "Watch removed itself in headless dispatch");
            check(loop.removeFdWatch(r2), "Watch removed sibling in headless dispatch");
        }
    });
    r2 = loop.addFdWatch(42, true, [&] { visits.push_back(2); });
    const auto w1 = loop.addFdWatch(42, false, [&] { visits.push_back(3); });
    const auto r3 = loop.addFdWatch(99, true, [&] { visits.push_back(4); });

    check(loop.activeFdWatchCount() == 4, "All four headless watches registered");
    check(loop.readinessWatches().size() == 4, "readinessWatches lists active watches");
    check(!loop.runOnce(), "Un-triggered headless watches do not fire");
    check(!loop.triggerFdReady(777, true), "Unregistered fd returns false");

    check(loop.triggerFdReady(42, true), "Readable trigger matched watches");
    check(loop.runOnce(), "Readable headless watches dispatched");
    check(visits == std::vector{1, 2}, "Only readable watches on fd 42 ran");
    check(!loop.runOnce(), "Scripted readiness is consumed after dispatch");

    check(loop.triggerFdReady(42, false), "Writable trigger matched watch");
    check(loop.runOnce(), "Writable headless watch dispatched");
    check(visits == std::vector{1, 2, 3}, "Writable watch on fd 42 ran");

    check(loop.triggerFdReady(42, ReadinessMask::Hangup), "Hangup trigger matched all fd 42 watches");
    check(loop.runOnce(), "Hangup woke readable and writable watches");
    check(visits == std::vector{1, 2, 3, 1, 2, 3}, "Hangup delivered to all watches on fd");

    check(loop.triggerFdReady(99, ReadinessMask::Invalid), "Invalid trigger matched fd 99 watch");
    check(!loop.runOnce(), "Invalid watch auto-removed without invoking callback");
    check(loop.activeFdWatchCount() == 3, "Invalid watch removed from table");

    removeOnFirst = true;
    check(loop.triggerFdReady(42, true), "Readable trigger queued for self-removal");
    check(loop.runOnce(), "First watch ran and cancelled sibling");
    check(visits == std::vector{1, 2, 3, 1, 2, 3, 1}, "Removed sibling was skipped");
    check(loop.removeFdWatch(w1), "Remaining writable watch removed");
    check(!loop.removeFdWatch(r3), "Auto-removed watch already gone");
    check(loop.activeFdWatchCount() == 0, "All headless watches cleared");
}

void testReadinessSourceHook() {
    auto source = std::make_shared<ScriptedReadinessSource>();
    HeadlessEventLoop headless;
    int hits = 0;
    const auto preWatch = headless.addFdWatch(11, true, [&] { hits += 1; });
    headless.setReadinessSource(source);
    const auto postWatch = headless.addReadinessWatch(
        12, ReadinessMask::Readable | ReadinessMask::Writable, [&] { hits += 10; });

    check(source->added == std::vector<std::uint64_t>{preWatch, postWatch},
          "ReadinessSource notified for pre-existing and newly added watches");
    source->batches.push_back({ReadinessEvent{preWatch, 11, ReadinessMask::Readable}});
    source->batches.push_back({ReadinessEvent{0, 12, ReadinessMask::Writable}});
    headless.run();
    check(hits == 11, "ReadinessSource delivered both id-addressed and fd-addressed events");
    check(headless.removeFdWatch(preWatch), "Watch removed from headless source");
    check(headless.removeFdWatch(postWatch), "Second watch removed from headless source");
    check(source->removed == std::vector<std::uint64_t>{preWatch, postWatch},
          "ReadinessSource notified of watch removals");

    auto liveSource = std::make_shared<ScriptedReadinessSource>();
    EventLoop liveLoop;
    int liveHits = 0;
    int waitTimeout = -1;
    liveLoop.setReadinessSource(liveSource);
    liveLoop.setWaitHook([&](int timeoutMs, std::function<bool()>) { waitTimeout = timeoutMs; });
    const auto liveWatch = liveLoop.addFdWatch(25, true, [&] { ++liveHits; });
    liveSource->batches.push_back({ReadinessEvent{liveWatch, 25, ReadinessMask::Readable}});
    check(liveLoop.runOnce(500), "Live loop dispatched custom ReadinessSource under WaitHook");
    check(liveHits == 1, "Live readiness watch callback invoked");
    check(waitTimeout == 0, "Ready custom ReadinessSource prevented WaitHook blocking");
    liveLoop.wake();
    check(liveSource->wakeCalls.load() >= 1, "EventLoop::wake notifies custom ReadinessSource");
    liveLoop.setReadinessSource({});
}

void testReadinessSourceEdgeCases() {
    auto teardownSource = std::make_shared<ScriptedReadinessSource>();
    EventLoop::FdWatchId t1 = 0;
    EventLoop::FdWatchId t2 = 0;
    {
        EventLoop scopedLoop;
        scopedLoop.setReadinessSource(teardownSource);
        t1 = scopedLoop.addFdWatch(31, true, [] {});
        t2 = scopedLoop.addFdWatch(32, false, [] {});
    }
    check(teardownSource->removed == std::vector<std::uint64_t>{t1, t2},
          "~EventLoop notifies ReadinessSource onWatchRemoved for active watches");

    HeadlessEventLoop rollbackLoop;
    auto failingSource = std::make_shared<ScriptedReadinessSource>();
    bool shouldThrow = true;
    failingSource->onAddedHook = [&](const ReadinessWatch&) {
        if (shouldThrow) {
            throw std::runtime_error("onWatchAdded rejected");
        }
    };
    rollbackLoop.setReadinessSource(failingSource);
    throws<std::runtime_error>([&] { (void)rollbackLoop.addFdWatch(50, true, [] {}); });
    check(rollbackLoop.activeFdWatchCount() == 0,
          "Throwing onWatchAdded rolls back watch insertion");
    check(rollbackLoop.readinessWatches().empty(), "No stale watch remains after throw");
    shouldThrow = false;
    const auto accepted = rollbackLoop.addFdWatch(51, true, [] {});
    check(rollbackLoop.activeFdWatchCount() == 1, "Subsequent watch succeeds after rollback");
    check(rollbackLoop.removeFdWatch(accepted), "Accepted watch removed cleanly");

    HeadlessEventLoop mutatingLoop;
    const auto m1 = mutatingLoop.addFdWatch(61, true, [] {});
    const auto m2 = mutatingLoop.addFdWatch(62, true, [] {});
    auto firstSource = std::make_shared<ScriptedReadinessSource>();
    firstSource->onAddedHook = [&](const ReadinessWatch& watch) {
        if (watch.id == m1) {
            check(mutatingLoop.removeFdWatch(m2),
                  "Removing sibling watch during notifyWatchesAdded succeeds");
        }
    };
    mutatingLoop.setReadinessSource(firstSource);
    check(firstSource->added == std::vector<std::uint64_t>{m1},
          "Removed sibling watch is not passed to onWatchAdded");
    const auto m3 = mutatingLoop.addFdWatch(63, true, [] {});
    firstSource->onRemovedHook = [&](std::uint64_t id) {
        if (id == m1) {
            check(mutatingLoop.removeFdWatch(m3),
                  "Removing sibling watch during notifyWatchesRemoved succeeds");
        }
    };
    mutatingLoop.setReadinessSource({});
    check(firstSource->removed == std::vector<std::uint64_t>{m2, m1, m3},
          "Snapshot iteration in notifyWatchesRemoved stays valid under mutation");
    check(mutatingLoop.activeFdWatchCount() == 1, "Only untouched watch remains after mutation");
}

void testSetReadinessSourceRollback() {
    auto initialSource = std::make_shared<ScriptedReadinessSource>();
    EventLoop loop;
    loop.setReadinessSource(initialSource);
    const auto w1 = loop.addFdWatch(71, true, [] {});
    const auto w2 = loop.addFdWatch(72, false, [] {});
    const auto w3 = loop.addFdWatch(73, true, [] {});

    auto partialFail = std::make_shared<ScriptedReadinessSource>();
    partialFail->onAddedHook = [&](const ReadinessWatch& watch) {
        if (watch.id == w3) {
            throw std::runtime_error("third watch rejected");
        }
    };
    throws<std::runtime_error>([&] { loop.setReadinessSource(partialFail); });
    check(initialSource->removed == std::vector<std::uint64_t>{w1, w2, w3},
          "Previous readiness source detached before installing replacement");
    check(partialFail->added == std::vector<std::uint64_t>{w1, w2},
          "Partial registration recorded watches before failure");
    check(partialFail->removed == std::vector<std::uint64_t>{w2, w1},
          "Throwing setReadinessSource rolled back already-notified watches");

    const int wakesBefore = partialFail->wakeCalls.load();
    const int initialWakesBefore = initialSource->wakeCalls.load();
    const int pollsBefore = partialFail->pollCalls;
    loop.wake();
    check(partialFail->wakeCalls.load() == wakesBefore,
          "Rolled-back readiness source no longer receives wake()");
    check(initialSource->wakeCalls.load() == initialWakesBefore,
          "Detached previous readiness source no longer receives wake()");
    check(loop.activeFdWatchCount() == 3, "Loop preserves watches after failed source install");

    auto healthy = std::make_shared<ScriptedReadinessSource>();
    loop.setReadinessSource(healthy);
    check(partialFail->pollCalls == pollsBefore, "Rolled-back source was not retained");
    check(healthy->added == std::vector<std::uint64_t>{w1, w2, w3},
          "Subsequent healthy readiness source receives all watches");
    loop.setReadinessSource({});
}

class BlockingReadinessSource final : public ReadinessSource {
public:
    bool poll(int timeoutMs, std::vector<ReadinessEvent>&) override {
        lastTimeout = timeoutMs;
        waiter.wait(timeoutMs, [] { return false; });
        return false;
    }

    void wake() noexcept override { waiter.signal(); }

    MockNativeWaiter waiter;
    int lastTimeout = -1;
};

void testReadinessSourceBlockingWake() {
    auto source = std::make_shared<BlockingReadinessSource>();
    EventLoop loop;
    loop.setReadinessSource(source);

    loop.wake();
    auto start = std::chrono::steady_clock::now();
    check(!loop.runOnce(5000), "Pending wake before ReadinessSource poll does not block");
    check(source->lastTimeout == 0, "Pending wake clamps ReadinessSource timeout to zero");
    check(std::chrono::steady_clock::now() - start < 500ms, "Pre-woken poll returned immediately");

    int ran = 0;
    bool enteredPostWait = false;
    start = std::chrono::steady_clock::now();
    std::thread poster([&] {
        enteredPostWait = source->waiter.waitUntilWaiting(1);
        check(loop.post([&] { ++ran; }), "Cross-thread post accepted during ReadinessSource wait");
    });
    check(loop.runOnce(5000), "Cross-thread post woke blocking ReadinessSource and ran");
    poster.join();
    check(enteredPostWait, "ReadinessSource entered blocking poll before post");
    check(ran == 1, "Posted callback executed once");
    check(std::chrono::steady_clock::now() - start < 500ms, "Post woke ReadinessSource promptly");

    bool enteredQuitWait = false;
    start = std::chrono::steady_clock::now();
    std::thread quitter([&] {
        enteredQuitWait = source->waiter.waitUntilWaiting(2);
        loop.quit();
    });
    loop.run();
    quitter.join();
    check(enteredQuitWait, "ReadinessSource entered blocking poll before quit");
    check(std::chrono::steady_clock::now() - start < 500ms, "Quit woke ReadinessSource promptly");
}

#ifndef _WIN32
void testReadinessSourceDrainsWakePipe() {
    auto source = std::make_shared<ScriptedReadinessSource>();
    EventLoop loop;
    loop.setReadinessSource(source);
    for (int i = 0; i < 8; ++i) {
        loop.wake();
        check(!loop.runOnce(0), "Custom readiness source runOnce drains wake pipe");
    }
    loop.setReadinessSource({});

    const Pipe pipe;
    const auto watch = loop.addFdWatch(pipe.fds[0], true, [] {});
    int observedTimeout = -1;
    loop.setWaitHook([&](int timeoutMs, std::function<bool()>) { observedTimeout = timeoutMs; });
    check(!loop.runOnce(250), "No stale wake byte remains after switching back to native poller");
    check(observedTimeout == 250, "Drained wake pipe does not force zero timeout");
    check(loop.removeFdWatch(watch), "Cleaned up probe watch");
}
#endif

struct ScopedTempDir {
    ScopedTempDir() {
        std::error_code ec;
        path = std::filesystem::temp_directory_path(ec) / ("nk-" + core::uuidV4().substr(0, 12));
        check(!ec, "Resolved system temp directory");
        check(std::filesystem::create_directories(path, ec) && !ec, "Created temp directory");
    }

    ~ScopedTempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }

    std::filesystem::path path;
};

class RawIpcClient {
public:
    RawIpcClient() = default;
    ~RawIpcClient() { close(); }
    RawIpcClient(const RawIpcClient&) = delete;
    RawIpcClient& operator=(const RawIpcClient&) = delete;

    bool connectTo(const std::filesystem::path& endpoint) {
#ifdef _WIN32
        const auto& wide = endpoint.native();
        const std::string_view bytes(reinterpret_cast<const char*>(wide.data()),
                                     wide.size() * sizeof(wchar_t));
        const auto digest = core::sha256(bytes);
        const auto name = L"\\\\.\\pipe\\nuski-" + std::wstring(digest.begin(), digest.end());
        handle_ = CreateFileW(name.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        return handle_ != INVALID_HANDLE_VALUE;
#else
        fd_ = ::socket(AF_UNIX, SOCK_STREAM, 0);
        if (fd_ < 0) return false;
#ifdef SO_NOSIGPIPE
        const int enabled = 1;
        (void)::setsockopt(fd_, SOL_SOCKET, SO_NOSIGPIPE, &enabled, sizeof(enabled));
#endif
        sockaddr_un address{};
        address.sun_family = AF_UNIX;
        const auto& path = endpoint.native();
        if (path.size() >= sizeof(address.sun_path)) {
            close();
            return false;
        }
        std::memcpy(address.sun_path, path.c_str(), path.size() + 1);
#ifdef __APPLE__
        address.sun_len = sizeof(address);
#endif
        if (::connect(fd_, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) != 0) {
            close();
            return false;
        }
        return true;
#endif
    }

    bool writeByte(char byte) { return writeAll(std::string_view(&byte, 1)); }

    bool writeAll(std::string_view bytes) {
        while (!bytes.empty()) {
#ifdef _WIN32
            DWORD written = 0;
            if (!WriteFile(handle_, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr))
                return false;
            const auto count = static_cast<std::size_t>(written);
#else
#ifdef MSG_NOSIGNAL
            constexpr int flags = MSG_NOSIGNAL;
#else
            constexpr int flags = 0;
#endif
            const auto written = ::send(fd_, bytes.data(), bytes.size(), flags);
            if (written < 0 && errno == EINTR) continue;
            if (written <= 0) return false;
            const auto count = static_cast<std::size_t>(written);
#endif
            if (count == 0) return false;
            bytes.remove_prefix(count);
        }
        return true;
    }

    void close() noexcept {
#ifdef _WIN32
        if (handle_ == INVALID_HANDLE_VALUE) return;
        CloseHandle(handle_);
        handle_ = INVALID_HANDLE_VALUE;
#else
        if (fd_ < 0) return;
        ::close(fd_);
        fd_ = -1;
#endif
    }

private:
#ifdef _WIN32
    HANDLE handle_ = INVALID_HANDLE_VALUE;
#else
    int fd_ = -1;
#endif
};

struct IpcTestEndpoint {
    IpcTestEndpoint() {
#ifndef _WIN32
        check(::chmod(dir.path.c_str(), 0700) == 0, "IPC test directory is private");
#endif
        endpoint = dir.path / "s";
    }

    ScopedTempDir dir;
    std::filesystem::path endpoint;
};

std::optional<core::LocalSocket> acceptRawClient(const std::filesystem::path& endpoint,
                                                 core::LocalServer& server, RawIpcClient& raw,
                                                 core::Framing framing = core::Framing::Newline) {
    std::string error;
    check(server.listen(endpoint, framing, &error), "IPC listener starts");
    check(error.empty(), "IPC listener success leaves error empty");
    check(raw.connectTo(endpoint), "Raw IPC client connects");
    auto peer = server.accept(1000, &error);
    check(peer.has_value(), "Raw IPC peer is accepted");
    check(error.empty(), "Same-user raw peer is accepted without error");
    return peer;
}

void connectLocalPair(const std::filesystem::path& endpoint, core::LocalServer& server,
                      core::LocalSocket& client, std::optional<core::LocalSocket>& peer) {
    std::string error;
    check(server.listen(endpoint, core::Framing::Newline, &error), "IPC listener starts");
    check(client.connect(endpoint, core::Framing::Newline, 1000, &error), "IPC client connects");
    peer = server.accept(1000, &error);
    check(peer.has_value(), "Same-user IPC peer is accepted");
    check(error.empty(), "Same-user IPC peer is accepted without error");
}

void testIpcTrickleReceive() {
    IpcTestEndpoint socketEndpoint;
    core::LocalServer server;
    RawIpcClient raw;
    auto peer = acceptRawClient(socketEndpoint.endpoint, server, raw);
    const std::string payload = "trickled";
    const auto idle = peer->receiveResult(10);
    check(idle.status == core::ReceiveStatus::Timeout && !idle.partial,
          "Idle timeout reports no partial buffered bytes");

    for (const char byte : payload) {
        check(raw.writeByte(byte), "Trickle byte written");
        const auto partial = peer->receiveResult(15);
        check(partial.status == core::ReceiveStatus::Timeout, "Incomplete fragment times out");
        check(partial.partial, "Mid-frame timeout reports partial buffered bytes");
        check(partial.payload.empty(), "Timeout returns no payload");
        check(partial.error.empty(), "Non-fatal timeout leaves error empty");
    }
    check(raw.writeByte('\n'), "Frame terminator written");
    const auto complete = peer->receiveResult(1000);
    check(complete.status == core::ReceiveStatus::Ok, "Completed trickle frame is received");
    check(complete.payload == payload, "Partial trickle bytes survive timeouts intact");
}

void testIpcLengthPrefixedReceiveResult() {
    IpcTestEndpoint socketEndpoint;
    core::LocalServer server;
    RawIpcClient raw;
    auto peer = acceptRawClient(socketEndpoint.endpoint, server, raw,
                                core::Framing::LengthPrefixed);

    check(raw.writeAll(std::string_view("\x03\x00", 2)), "Length header fragment written");
    const auto partialHeader = peer->receiveResult(15);
    check(partialHeader.status == core::ReceiveStatus::Timeout, "Incomplete length header times out");
    check(partialHeader.payload.empty(), "Length header timeout returns no payload");
    check(raw.writeAll(std::string_view("\x00\x00" "a", 3)),
          "Length header completes with payload fragment");
    const auto partialPayload = peer->receiveResult(15);
    check(partialPayload.status == core::ReceiveStatus::Timeout, "Incomplete length payload times out");
    check(partialPayload.error.empty(), "Length-prefixed timeout leaves error empty");
    check(raw.writeAll("bc"), "Remaining length payload written");
    const auto complete = peer->receiveResult(1000);
    check(complete.status == core::ReceiveStatus::Ok, "Completed length-prefixed frame is received");
    check(complete.payload == "abc", "Length-prefixed fragments survive timeouts intact");

    check(raw.writeAll(std::string_view("\x01\x00\x40\x00", 4)), "Oversized length header written");
    const auto tooLong = peer->receiveResult(1000);
    check(tooLong.status == core::ReceiveStatus::TooLong, "Oversized length header is rejected");
    check(!tooLong.error.empty(), "Oversized length header populates error");
    const auto poisoned = peer->receiveResult(0);
    check(poisoned.status == core::ReceiveStatus::Closed,
          "Oversized length header poisons subsequent reads");
}

void testIpcPeerCloseStatus() {
    {
        IpcTestEndpoint socketEndpoint;
        core::LocalServer server;
        RawIpcClient raw;
        auto peer = acceptRawClient(socketEndpoint.endpoint, server, raw);
        raw.close();
        const auto closed = peer->receiveResult(1000);
        check(closed.status == core::ReceiveStatus::Closed, "Idle peer close is reported as Closed");
        check(!closed.error.empty(), "Idle peer close populates error");
    }
    {
        IpcTestEndpoint socketEndpoint;
        core::LocalServer server;
        RawIpcClient raw;
        auto peer = acceptRawClient(socketEndpoint.endpoint, server, raw);
        check(raw.writeByte('x'), "Partial frame byte written");
        raw.close();
        const auto closed = peer->receiveResult(1000);
        check(closed.status == core::ReceiveStatus::Closed, "Mid-frame peer close is reported as Closed");
        check(!closed.error.empty(), "Mid-frame peer close populates error");
        const auto poisoned = peer->receiveResult(0);
        check(poisoned.status == core::ReceiveStatus::Closed, "Peer close poisons subsequent reads");
    }
}

void testIpcOversizedReceive() {
    IpcTestEndpoint socketEndpoint;
    core::LocalServer server;
    RawIpcClient raw;
    auto peer = acceptRawClient(socketEndpoint.endpoint, server, raw);
    const std::string oversized(core::LocalSocket::maxMessageBytes + 1, 'x');
    std::thread writer([&] { (void)raw.writeAll(oversized); });
    const auto result = peer->receiveResult(5000);
    const auto poisoned = peer->receiveResult(0);
    peer->close();
    writer.join();
    check(result.status == core::ReceiveStatus::TooLong, "Oversized frame is rejected");
    check(!result.error.empty(), "Oversized frame populates error");
    check(poisoned.status == core::ReceiveStatus::Closed, "Oversized frame poisons subsequent reads");
}

void testIpcSameUserAccept() {
    IpcTestEndpoint socketEndpoint;
    core::LocalServer server;
    core::LocalSocket client;
    std::optional<core::LocalSocket> peer;
    connectLocalPair(socketEndpoint.endpoint, server, client, peer);
    check(server.isListening(), "Listener remains active after same-user accept");

    std::string error;
    check(client.send("same-user", 1000, &error), "Same-user client sends");
    const auto result = peer->receiveResult(1000);
    check(result.status == core::ReceiveStatus::Ok, "Same-user peer receives");
    check(result.payload == "same-user", "Same-user payload is intact");

    check(client.send("compatible", 1000, &error), "Compatibility client send succeeds");
    const auto compatible = peer->receive(1000, &error);
    check(compatible.has_value(), "Legacy receive still succeeds");
    check(*compatible == "compatible", "Legacy receive payload is intact");
    check(error.empty(), "Successful legacy receive leaves error empty");

    const auto timedOut = peer->receive(5, &error);
    check(!timedOut.has_value(), "Legacy receive reports timeout");
    check(!error.empty(), "Legacy receive populates timeout error");
    check(client.send("after-timeout", 1000, &error), "Read timeout does not poison peer");
    const auto resumed = peer->receive(1000, &error);
    check(resumed.has_value(), "Legacy receive resumes after timeout");
    check(*resumed == "after-timeout", "Resumed legacy payload is intact");
}

std::string readFileText(const std::filesystem::path& filePath) {
    std::ifstream input(filePath, std::ios::binary);
    check(static_cast<bool>(input), "Opened file for reading");
    return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
}

std::size_t countDirectoryEntries(const std::filesystem::path& dir) {
    std::size_t count = 0;
    for (const auto& entry : std::filesystem::directory_iterator(dir)) {
        (void)entry;
        ++count;
    }
    return count;
}

void testDurableAtomicFileAndFsyncDir() {
    ScopedTempDir dir;
    const auto target = dir.path / "state.bin";
    std::string error;

    check(core::AtomicFile::write(target, "v1", &error, true),
          "AtomicFile::write with syncParentDir succeeded");
    check(error.empty(), "Successful AtomicFile::write clears error");
    check(readFileText(target) == "v1", "AtomicFile::write persisted payload");

    {
        core::AtomicFile staged(target);
        check(staged.isOpen(), "Staged AtomicFile opens temp file");
        check(staged.append("durable-", &error), "First append succeeded");
        check(staged.append("commit", &error), "Second append succeeded");
        check(readFileText(target) == "v1", "Uncommitted staged file leaves target unchanged");
        check(staged.commit(true, &error), "AtomicFile::commit with syncParentDir succeeded");
        check(!staged.isOpen(), "Committed AtomicFile is no longer open");
        check(!staged.commit(false, &error), "Second commit fails cleanly");
        check(!error.empty(), "Second commit populates error");
    }
    check(readFileText(target) == "durable-commit", "Committed payload replaced target atomically");

    {
        core::AtomicFile discarded(target);
        check(discarded.append("partial", &error), "Discarded AtomicFile accepted bytes");
    }
    check(readFileText(target) == "durable-commit", "Uncommitted AtomicFile preserved target");
    check(countDirectoryEntries(dir.path) == 1, "Uncommitted temp file was cleaned up");

    {
        core::AtomicFile aborted(target);
        aborted.abort();
        check(!aborted.isOpen(), "Aborted AtomicFile closes immediately");
        check(!aborted.append("x", &error), "Append on aborted AtomicFile fails");
    }

    check(core::fsyncDir(dir.path, &error), "fsyncDir succeeded on valid directory");
    check(error.empty(), "fsyncDir clears error on success");
    check(!core::fsyncDir(dir.path / "missing-dir", &error), "fsyncDir fails on missing directory");
    check(!error.empty(), "fsyncDir reports error for missing directory");
    check(!core::fsyncDir(target, &error), "fsyncDir fails on regular file");
    check(!error.empty(), "fsyncDir reports error for regular file");
    check(!core::fsyncDir(std::filesystem::path{}, &error), "fsyncDir rejects empty path");

#ifdef _WIN32
    check(!core::syncFileDurable(nullptr, &error), "syncFileDurable rejects null handle");
#else
    check(!core::syncFileDurable(-1, &error), "syncFileDurable rejects negative fd");
    check(!error.empty(), "syncFileDurable reports error on invalid fd");
    const int fd = ::open(target.c_str(), O_RDONLY | O_CLOEXEC);
    check(fd >= 0, "Opened committed file for durable sync");
    const bool synced = core::syncFileDurable(fd, &error);
    ::close(fd);
    check(synced, "syncFileDurable succeeded on valid file descriptor");
    check(error.empty(), "syncFileDurable clears error on success");
#endif
}

void testSerialLane() {
    const auto owner = std::this_thread::get_id();
    std::vector<int> order;
    SerialLane lane;
    std::vector<Future<std::thread::id>> futures;
    for (int i = 0; i < 12; ++i) {
        futures.push_back(lane.submit([&, i] {
            order.push_back(i);
            return std::this_thread::get_id();
        }));
    }
    const auto worker = futures.front().get();
    check(worker != owner, "Serial lane runs off the caller thread");
    for (std::size_t i = 1; i < futures.size(); ++i) {
        check(futures[i].get() == worker, "Every task used the same worker");
    }
    check(order == std::vector{0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11}, "Serial lane preserves FIFO");
}

void testPoolBoundAndExceptions() {
    std::promise<void> gate;
    const auto release = gate.get_future().share();
    std::promise<void> firstStarted;
    std::promise<void> secondStarted;
    const auto hold = [&](std::promise<void>& started) {
        started.set_value();
        return release.wait_for(2s);
    };
    ThreadPool pool(2, 1);
    auto first = pool.submit([&] { return hold(firstStarted); });
    firstStarted.get_future().wait();
    auto second = pool.submit([&] { return hold(secondStarted); });
    secondStarted.get_future().wait();
    auto queued = pool.submit([] { return 42; });
    try {
        throws<std::length_error>([&] { (void)pool.submit([] {}); });
    } catch (...) {
        gate.set_value();
        throw;
    }
    gate.set_value();
    check(first.get() == std::future_status::ready, "First worker executed");
    check(second.get() == std::future_status::ready, "Second worker executed concurrently");
    check(queued.get() == 42, "Queued job survived rejected submission");
    auto failing = pool.submit([] { throw std::logic_error("job failure"); });
    throws<std::logic_error>([&] { failing.get(); });
    auto recovered = pool.submit([] { return 19; });
    check(recovered.get() == 19, "Workers remain available after job failure");
}

void testPoolCompletion() {
    ThreadPool pool;
    HeadlessEventLoop loop;
    Receiver receiver;
    const WeakRef weak(receiver);
    auto ready = pool.submitTo(loop, weak, [] { return std::make_unique<int>(42); },
        [](Receiver& target, std::unique_ptr<int> result) { target.value = *result; });
    check(ready.get(), "Move-only result was posted");
    check(receiver.value == 0, "Completion has not run on worker");
    loop.run();
    check(receiver.value == 42, "Completion delivered on loop");
    auto stale = pool.submitTo(loop, weak, [] {},
        [](Receiver& target) { target.value = -1; });
    check(stale.get(), "Void completion was posted");
    receiver.detachLifetime();
    loop.run();
    check(receiver.value == 42, "Detached receiver did not get void completion");
    loop.quit();
    auto closed = pool.submitTo(loop, weak, [] {}, [](Receiver&) {});
    check(!closed.get(), "Shutdown is reported to worker caller");
}

void testCliSuccess() {
    CliParser parser;
    parser.addFlag("verbose");
    parser.addOption("output");
    parser.addOption("number");
    const char* args[] = {"nuski", "first", "--verbose", "--output", "file",
                          "--output=a=b", "--number", "-5", "--", "--help", "--", ""};
    const auto result = parser.parse(static_cast<int>(std::size(args)), args);
    check(static_cast<bool>(result), "CLI invocation parses");
    check(result.has("verbose"), "Flag recorded");
    check(!result.value("verbose"), "Flag has no value");
    check(result.value("output") == "a=b", "Last option wins and embedded equals is preserved");
    check(result.value("number") == "-5", "Negative option value parses");
    check(!result.helpRequested(), "Separator prevents help activation");
    check(result.positionals == std::vector<std::string>{"first", "--help", "--", ""},
          "Positionals and separator handled");
}

void testCliFailuresAndBuiltins() {
    using namespace std::string_view_literals;
    CliParser parser;
    parser.addOption("output");
    const auto flags = parser.parse(std::array{"--help"sv, "--version"sv});
    check(flags.helpRequested(), "Help recognized");
    check(flags.versionRequested(), "Version recognized");
    check(parser.parse(std::array{"--output="sv}).value("output") == "", "Empty value preserved");
    check(parser.parse(std::array{"--output=--help"sv}).value("output") == "--help",
          "Joined value may start with dashes");
    for (const auto bad : {"--typo"sv, "--help="sv, "--output"sv, "--=value"sv}) {
        check(!parser.parse(std::array{bad}), "Invalid long option rejected");
    }
    check(!parser.parse(std::array{"--output"sv, "--"sv}), "Separator cannot supply a missing value");
    check(!parser.parse(std::array{"--output"sv, "--help"sv}), "Option cannot supply a missing value");
    check(static_cast<bool>(parser.parse(0, nullptr)), "No arguments is valid");
    throws<std::invalid_argument>([&] { parser.addFlag("help"); });
    throws<std::invalid_argument>([&] { parser.addFlag("--alias"); });
}

void testColorMath() {
    const Color black{};
    const Color white{255, 255, 255};
    const Color translucent{200, 100, 50, 128};
    check(Color::fromRgba8(translucent.rgba8()) == translucent, "Straight RGBA8 round trips");
    const auto packed = translucent.premultipliedRgba8();
    check(Color::fromRgba8(packed) == Color{100, 50, 25, 128}, "Premultiplication rounds bytes");
    check(Color::fromPremultipliedRgba8(packed) == Color{199, 100, 50, 128}, "Unpremultiplication");
    check(Color::fromPremultipliedRgba8(0x00ffffff) == Color{0, 0, 0, 0}, "Zero alpha decoding");
    check(blend({255, 0, 0, 128}, {0, 0, 255}) == Color{128, 0, 127}, "Source-over blend");
    check(blend({255, 0, 0, 128}, {0, 0, 255, 128}) == Color{170, 0, 85, 192},
          "Source-over blend keeps straight alpha");
    check(std::abs(contrast(black, white) - 21.0) < 1e-12, "Black/white contrast");
    check(std::abs(relativeLuminance({255, 0, 0}) - 0.2126) < 1e-12, "WCAG red coefficient");
    check(std::abs(relativeLuminance({10, 10, 10}) - (10.0 / 255 / 12.92)) < 1e-12,
          "WCAG linear segment");
    check(readableText(white) == black, "Readable text selects higher contrast");
    check(contrast(ensureContrast({220, 220, 220}, white), white) >= 4.5, "Contrast corrected");
    const std::array backgrounds{black, white};
    const auto all = ensureContrastOnAll(white, backgrounds);
    check(contrast(all, black) >= 4.5, "Adjusted text works on black");
    check(contrast(all, white) >= 4.5, "Adjusted text works on white");
    const auto best = ensureContrastOnAll(white, backgrounds, 7.0);
    check(contrast(best, black) > 4.5, "Infeasible target still improves contrast");
    check(contrast(best, white) > 4.5, "Best effort considers every background");
}

void checkThemeText(const ThemeTokens& theme) {
    const std::array surfaces{theme.window, theme.surface, theme.surfaceRaised,
                              theme.surfaceSunken, theme.surfaceHover, theme.surfacePressed};
    const std::array foregrounds{theme.text, theme.textSecondary, theme.textMuted, theme.textDisabled,
                                 theme.link, theme.linkHover, theme.accent, theme.success,
                                 theme.warning, theme.danger, theme.info};
    for (const auto surface : surfaces) {
        for (const auto text : foregrounds) {
            check(contrast(text, surface) >= 4.5, "Theme text meets WCAG AA on every surface");
        }
        check(contrast(theme.focusRing, surface) >= 3.0, "Focus indicator contrast");
        check(contrast(theme.borderStrong, surface) >= 3.0, "Control border contrast");
    }
}

void checkThemePairs(const ThemeTokens& theme) {
    const std::array pairs{
        std::pair{theme.onAccent, theme.accent}, std::pair{theme.onAccent, theme.accentHover},
        std::pair{theme.onAccent, theme.accentPressed}, std::pair{theme.onSelection, theme.selection},
        std::pair{theme.onSuccess, theme.success}, std::pair{theme.onWarning, theme.warning},
        std::pair{theme.onDanger, theme.danger}, std::pair{theme.onInfo, theme.info},
        std::pair{theme.onTooltip, theme.tooltip},
    };
    for (const auto& [text, background] : pairs) {
        check(contrast(text, background) >= 4.5, "Theme foreground/background pair meets WCAG AA");
    }
}

void testThemes() {
    constexpr std::array themes{Theme::System, Theme::Midnight, Theme::Graphite, Theme::Nord,
        Theme::SolarizedDark, Theme::Daylight, Theme::Paper, Theme::Sage, Theme::Amber};
    check(themeTokens().window == themeTokens(Theme::Daylight).window, "Daylight is system fallback");
    for (const auto theme : themes) {
        const auto tokens = themeTokens(theme);
        checkThemeText(tokens);
        checkThemePairs(tokens);
    }
}

void checkPaletteTheme(const ThemeTokens& theme) {
    const std::array surfaces{theme.window, theme.surface, theme.surfaceRaised,
                              theme.surfaceSunken, theme.surfaceHover, theme.surfacePressed};
    const std::array textColors{theme.text, theme.textSecondary, theme.textMuted, theme.textDisabled,
                                theme.link, theme.linkHover, theme.success, theme.warning,
                                theme.danger, theme.info};
    for (const auto surface : surfaces) {
        for (const auto text : textColors) {
            check(contrast(text, surface) >= 4.5, "Palette text meets WCAG AA");
        }
        check(contrast(theme.accent, surface) >= 3.0, "Palette accent meets WCAG UI contrast");
        check(contrast(theme.focusRing, surface) >= 3.0, "Palette focus ring contrast");
        check(contrast(theme.borderStrong, surface) >= 3.0, "Palette border contrast");
    }
    checkThemePairs(theme);
}

void testPaletteThemes() {
    const SystemPalette light{false, {242, 244, 248}, {255, 255, 255}, {32, 36, 44},
                              {118, 124, 132}, {174, 184, 196}};
    const SystemPalette dark{true, {18, 20, 25}, {28, 31, 38}, {232, 235, 240},
                             {145, 151, 160}, {91, 101, 120}};
    for (const auto& palette : {light, dark}) {
        const auto tokens = themeTokensFromPalette(palette);
        check(tokens.window == palette.window, "Palette window color preserved");
        check(tokens.surface == palette.surface, "Palette surface color preserved");
        checkPaletteTheme(tokens);
    }
}

} // namespace

int main() {
    try {
        testWeakGeneration();
        testWeakConcurrentDetach();
        testSignalConnections();
        testSignalNestedEmit();
        testSignalDestroySender();
        testSignalDestroyReceiver();
        testSignalException();
        testCrossThreadPost();
        testLoopShutdown();
        testVirtualTimers();
        testTimerCancellation();
        testLoopClockAndTimerCount();
        testNextTimerDelay();
        testTimerChangedHook();
        testTimerHookLifetime();
        testWaitHook();
        testWakeCoalescer();
        testWakeHookScenarios();
        testPostAtWaitBoundary();
        testWakeHookMultiThreadStress();
        testObservableAndBatch();
        testComputedLazyAndCutoff();
        testComputedDiamondGlitchFree();
        testComputedCycleDetection();
        testReactiveBindAndLifetime();
        testReactive10kFanOut();
        testReactiveDeepOrderAndThreadLocal();
        testPostBurst();
#ifndef _WIN32
        testFdWatch();
        testFdWatchWithWaitHook();
#endif
        testPumpNonBlocking();
        testHeadlessReadinessWatches();
        testReadinessSourceHook();
        testReadinessSourceEdgeCases();
        testSetReadinessSourceRollback();
        testReadinessSourceBlockingWake();
#ifndef _WIN32
        testReadinessSourceDrainsWakePipe();
#endif
        testIpcTrickleReceive();
        testIpcLengthPrefixedReceiveResult();
        testIpcPeerCloseStatus();
        testIpcOversizedReceive();
        testIpcSameUserAccept();
        testDurableAtomicFileAndFsyncDir();
        testSerialLane();
        testPoolBoundAndExceptions();
        testPoolCompletion();
        testCliSuccess();
        testCliFailuresAndBuiltins();
        testColorMath();
        testThemes();
        testPaletteThemes();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    return 0;
}
