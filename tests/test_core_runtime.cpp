#include <nuski/core/cli.h>
#include <nuski/core/event_loop.h>
#include <nuski/core/signal.h>
#include <nuski/core/theme.h>
#include <nuski/core/thread_pool.h>
#include <nuski/core/weak_ref.h>

#include <array>
#include <chrono>
#include <cmath>
#include <future>
#include <iostream>
#include <iterator>
#include <memory>
#include <optional>
#include <source_location>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#ifndef _WIN32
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

    std::jthread caller([&] {
        weak.invoke([&](Receiver& target) {
            entered.set_value();
            released.wait();
            ++target.value;
        });
    });
    entered.get_future().wait();
    std::jthread destroyer([&] {
        detaching.set_value();
        receiver.detachLifetime();
        detached.set_value();
    });
    detaching.get_future().wait();
    const auto whileActive = finished.wait_for(20ms);
    release.set_value();
    finished.get();
    caller.join();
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
    loop.addTimer(0, false, [&] { check(loop.cancelTimer(next), "Next due timer cancelled"); });
    next = loop.addTimer(0, false, [] { check(false, "Cancelled timer ran"); });
    loop.run();
    check(!loop.runOnce(), "Cancelled timer was removed during dispatch");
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
#endif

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
#ifndef _WIN32
        testFdWatch();
#endif
        testSerialLane();
        testPoolBoundAndExceptions();
        testPoolCompletion();
        testCliSuccess();
        testCliFailuresAndBuiltins();
        testColorMath();
        testThemes();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    return 0;
}
