// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/app/application.h>
#include <nuski/ui/text_controls.h>
#include <nuski/ui/overlays.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

namespace {
using namespace nuski;
using namespace nuski::window;

void check(bool ok, const char* reason) {
    if (ok) return;
    std::cerr << reason << '\n';
    std::abort();
}

struct Fixture {
    HeadlessEventLoop loop;
    app::Application application{loop};
    Fixture() {
        auto font = gfx::FontFace::loadFile(NUSKI_TEST_FONT);
        check(bool(font), "fixture font");
        application.setFont(std::move(*font));
    }
    WindowHandle open(float scale = 1) {
        WindowConfig cfg{};
        cfg.scale = scale;
        cfg.width = 320;
        cfg.height = 200;
        auto id = application.createHeadless(std::make_unique<ui::LineEdit>(), cfg);
        check(application.session(id) != nullptr, "created");
        return id;
    }
};

void lifecycle() {
    Fixture f;
    auto& app = f.application;
    check(!app.createHeadless(nullptr) && !app.lastError().empty(), "empty root");
    const auto a = f.open();
    const auto b = f.open(1.5f);
    auto& s = *app.session(a);
    auto& other = app.session(b)->context();
    check(s.context().textResources() == other.textResources(), "shared resources");
    auto generation = s.context().windowGeneration;
    check(other.windowGeneration != generation, "distinct accessibility generations");
    check(other.scale == 1.5f && s.context().scale == 1, "independent scale");
    check(other.presenter != nullptr, "headless presenter exists");
    check(!other.presenter->isGpu(), "headless overrides GPU first with software");
    int closed = 0;
    s.onClosing = [&] {
        check(s.context().presenter != nullptr, "presenter still valid during teardown");
        ++closed;
    };
    s.onCloseRequested = [] { return false; };
    check(!app.close(a) && app.session(a) && !closed, "veto");
    s.onCloseRequested = {};
    check(app.close(a) && !app.session(a) && !app.close(a), "terminal close");
    f.loop.run();
    const auto c = f.open();
    check(c.index == a.index && !app.session(a) && closed == 1, "stale generation");
    check(app.session(c)->context().windowGeneration != generation, "slot replacement generation");
    check(app.session(b) && app.session(c), "other sessions live");
}

void hiddenResizeAndClose() {
    Fixture f;
    const auto handle = f.open();
    auto* session = f.application.session(handle);
    session->hide();
    auto* window = session->context().window;
    window->injectEvent(ResizeEvent{360, 230, 720, 460, 2});
    f.loop.run();
    check(session->context().scale == 2, "resize updates scale without a paint");
    window->setMaximized(true);
    window->injectEvent(ResizeEvent{900, 650, 1800, 1300, 2});
    bool readWindow = false;
    session->onClosing = [session, window, &readWindow] {
        check(session->context().window == window, "window accessible during onClosing");
        check(window->presentationState().maximized, "maximized during close");
        const auto normal = window->normalLogicalSize();
        check(normal.width == 360 && normal.height == 230, "normal bounds during close");
        readWindow = true;
    };
    check(f.application.close(handle), "close hidden session");
    f.loop.run();
    check(readWindow, "closing callback ran");
}

void frames() {
    Fixture f;
    auto& s = *f.application.session(f.open());
    int count{};
    s.onFrame = [&](const auto& report) {
        check(report.result.ok && !report.result.usedGpu, "software frame");
        ++count;
    };
    for (int i = 0; i < 100; ++i) s.requestFrame();
    f.loop.run();
    check(count == 1, "coalesced initial frame");
    s.hide();
    s.requestFrame();
    f.loop.run();
    check(count == 1, "hidden idle");
    s.show();
    f.loop.run();
    check(count == 2, "remap");
    auto& ctx = s.context();
    ctx.window->injectEvent(ResizeEvent{340, 210, 680, 420, 2});
    f.loop.run();
    check(ctx.scale == 2 && count == 3, "scale and resize");
    ctx.followSystemTheme = true;
    int themes{};
    s.onThemeChanged = [&](const ThemeTokens&) { ++themes; };
    ctx.window->injectPlatformEvent(ThemeChangedEvent{true});
    f.loop.run();
    check(themes == 1, "theme routed");
}

void input() {
    Fixture f;
    auto& first = *f.application.session(f.open());
    auto& second = *f.application.session(f.open());
    f.loop.run();
    auto& edit = static_cast<ui::LineEdit&>(first.root());
    first.context().focus(&edit);
    auto* win = first.context().window;
    win->injectEvent(ImePreeditEvent{"ab", 1, 1});
    f.loop.run();
    check(edit.preedit() == "ab" && edit.text().empty(), "preedit");
    win->injectEvent(TextInputEvent{"é"});
    f.loop.run();
    check(edit.text() == "é" && edit.preedit().empty(), "commit once");
    win->injectEvent(FocusEvent{false});
    f.loop.run();
    check(!first.context().focused() && !edit.states.focused, "deactivation clears keyboard focus");
    win->injectEvent(FocusEvent{true});
    f.loop.run();
    check(first.context().focused() == &edit, "reactivation restores focus");
    win->injectEvent(TextInputEvent{"!"});
    f.loop.run();
    check(first.context().focused() == &edit && edit.text() == "é!", "typing resumes on activation");
    win->injectEvent(FocusEvent{false});
    f.loop.run();
    edit.states.enabled = false;
    win->injectEvent(FocusEvent{true});
    f.loop.run();
    check(!first.context().focused(), "disabled target stays unfocused");
    check(!second.context().focused(), "isolated focus");
}

void renderAndClose(const std::array<unsigned, 3>& order) {
    unsigned frames = 0;
    Fixture f;
    auto& app = f.application;
    const std::array handles{f.open(), f.open(1.5f), f.open(2)};
    for (auto handle : handles) {
        auto* session = app.session(handle);
        session->onFrame = [&](const app::FrameReport& frame) {
            check(frame.result.ok && !frame.result.usedGpu, "software render in shared pool");
            ++frames;
        };
    }
    for (auto index : order) {
        unsigned live = 0;
        frames = 0;
        for (auto handle : handles) {
            if (auto* session = app.session(handle)) {
                ++live;
                session->requestFrame();
            }
        }
        f.loop.run();
        check(frames == live, "each remaining window presented");
        check(app.close(handles[index]), "close in permutation");
        f.loop.run();
        check(!app.session(handles[index]), "closed session retired");
    }
}

void sharedSoftwareWindows() {
    std::array<unsigned, 3> order{0, 1, 2};
    do {
        renderAndClose(order);
    } while (std::next_permutation(order.begin(), order.end()));
}

void teardown() {
    HeadlessEventLoop loop;
    int closed{}, rendered{};
    {
        app::Application application(loop);
        auto handle = application.createHeadless(std::make_unique<ui::Widget>());
        auto* session = application.session(handle);
        check(session != nullptr, "default font");
        session->onFrame = [&](const auto&) { ++rendered; };
        session->onClosing = [&] { ++closed; };
        session->requestFrame();
    }
    loop.run();
    check(closed == 1 && rendered == 0, "stale work cancelled");
}

void queuedTextBeforeCloseVetoDrainAndTwoWindowSurvival() {
    Fixture f;
    auto& app = f.application;
    auto docCfg = app::defaultWindowConfig();
    docCfg.width = 480;
    docCfg.height = 320;
    const auto doc = app.createHeadless(std::make_unique<ui::TextEdit>(), docCfg);
    const auto other = f.open();
    auto* docSession = app.session(doc);
    auto* otherSession = app.session(other);
    check(docSession != nullptr, "document session created");
    check(otherSession != nullptr, "independent sibling session created");

    auto& editor = static_cast<ui::TextEdit&>(docSession->root());
    docSession->context().focus(&editor);
    const auto docGen = docSession->context().windowGeneration;

    bool allowClose = false;
    bool drained = false;
    bool sawDirtyAfterDrain = false;
    bool readOnlyAtClosing = false;
    docSession->onCloseRequested = [&] {
        if (allowClose) return true;
        f.loop.post([&, doc, docGen] {
            auto* live = app.session(doc);
            if (!live || live->context().windowGeneration != docGen) return;
            drained = true;
            sawDirtyAfterDrain = (editor.text() == "漢");
        });
        return false;
    };
    docSession->onClosing = [&] { readOnlyAtClosing = editor.readOnly; };

    auto* win = docSession->context().window;
    win->injectEvent(ImePreeditEvent{"kan", 0, 3});
    win->injectEvent(TextInputEvent{"漢"});
    check(!app.close(doc), "initial close vetoed for queued-edit drain");
    f.loop.run();
    check(drained, "deferred drain callback executed");
    check(sawDirtyAfterDrain, "queued IME commit landed before drain check");
    check(app.session(doc) != nullptr, "vetoed document stayed open");
    check(app.session(other) != nullptr, "sibling remained open");

    editor.readOnly = true;
    allowClose = true;
    check(app.close(doc), "authorized close succeeded");
    f.loop.run();
    check(readOnlyAtClosing, "editor remained frozen through close teardown");
    check(app.session(doc) == nullptr, "document session retired");
    check(app.session(other) != nullptr, "sibling survived independent close");

    const auto reopened = app.createHeadless(std::make_unique<ui::TextEdit>(), docCfg);
    auto* reopenedSession = app.session(reopened);
    check(reopenedSession != nullptr, "reopened document session created");
    check(reopenedSession->context().windowGeneration != docGen,
          "reopened session received fresh windowGeneration");
    check(app.session(other) != nullptr, "sibling still alive after reopen");
}

bool nearDouble(double a, double b, double eps = 1e-4) {
    return std::abs(a - b) <= eps;
}

void windowSessionOnTickPacingAndIdle() {
    Fixture f;
    auto& s = *f.application.session(f.open());
    f.loop.run();
    check(f.loop.activeTimerCount() == 0, "no idle tick timer before onTick");

    std::vector<double> dts;
    std::vector<std::string> order;
    int remaining = 3;
    s.onTick = [&](double dt) {
        dts.push_back(dt);
        order.push_back("tick");
        return remaining-- > 0;
    };
    s.onFrame = [&](const app::FrameReport& report) {
        check(report.result.ok, "frame rendered after tick");
        order.push_back("frame");
    };

    s.wakeTick();
    f.loop.run();
    check(dts.size() == 1, "first tick count");
    check(nearDouble(dts[0], 0.0), "first tick starts at dt=0");
    check(order.size() == 2, "first tick+frame count");
    check(order[0] == "tick", "tick runs first");
    check(order[1] == "frame", "frame runs after tick");
    check(f.loop.activeTimerCount() == 1, "single coalesced tick timer active");

    f.loop.advance(Clock::Time(16));
    f.loop.run();
    check(dts.size() == 2, "second tick count");
    check(nearDouble(dts[1], 0.016), "deterministic 16ms virtual clock step");
    check(f.loop.activeTimerCount() == 1, "timer rescheduled while returning true");

    f.loop.advance(Clock::Time(200));
    f.loop.run();
    check(dts.size() == 3, "third tick count");
    check(nearDouble(dts[2], 0.05), "dt clamped to 0.05s");
    check(f.loop.activeTimerCount() == 1, "timer still active");

    f.loop.advance(Clock::Time(16));
    f.loop.run();
    check(dts.size() == 4, "fourth tick count");
    check(nearDouble(dts[3], 0.016), "final tick before stop");
    check(f.loop.activeTimerCount() == 0, "timer cancelled on false return");

    // 0% idle CPU after returning false: advancing time or painting does not run onTick.
    f.loop.advance(Clock::Time(5000));
    f.loop.run();
    check(dts.size() == 4, "idle loop emits zero ticks");
    check(order.size() == 8, "idle loop emits zero frames");
    s.requestFrame();
    f.loop.run();
    check(dts.size() == 4, "passive repaint does not wake sleeping tick");
    check(order.size() == 9, "passive repaint still renders frame");

    // wakeTick re-enables with fresh dt=0 baseline (no 5s jump).
    remaining = 2;
    s.wakeTick();
    f.loop.run();
    check(dts.size() == 5, "wakeTick runs tick");
    check(nearDouble(dts[4], 0.0), "wakeTick resets baseline to dt=0");
    check(f.loop.activeTimerCount() == 1, "wakeTick reschedules timer");

    // hide cancels tick timer cleanly; show resumes without stale dt jump.
    s.hide();
    check(f.loop.activeTimerCount() == 0, "hide cancels tick timer");
    f.loop.advance(Clock::Time(200));
    f.loop.run();
    check(dts.size() == 5, "no ticks while hidden");
    s.show();
    f.loop.run();
    check(dts.size() == 6, "show resumes ticking");
    check(nearDouble(dts[5], 0.0), "show resumes ticking cleanly");
}

void windowSessionOnTickTeardown() {
    // 1. Explicit close while actively ticking leaves zero timers.
    {
        Fixture f;
        const auto h = f.open();
        auto& s = *f.application.session(h);
        int ticks = 0;
        s.onTick = [&](double) {
            ++ticks;
            return true;
        };
        s.wakeTick();
        f.loop.run();
        check(ticks == 1 && f.loop.activeTimerCount() == 1, "active before close");
        check(f.application.close(h), "close active ticking window");
        f.loop.run();
        check(f.loop.activeTimerCount() == 0, "close cancels tick timer");
        f.loop.advance(Clock::Time(100));
        f.loop.run();
        check(ticks == 1, "closed window never ticks again");
    }

    // 2. Application destruction while actively ticking cancels timer cleanly.
    {
        HeadlessEventLoop loop;
        int ticks = 0;
        {
            app::Application app(loop);
            auto font = gfx::FontFace::loadFile(NUSKI_TEST_FONT);
            check(bool(font), "teardown font");
            app.setFont(std::move(*font));
            const auto h = app.createHeadless(std::make_unique<ui::Widget>());
            auto* s = app.session(h);
            check(s != nullptr, "teardown session");
            s->onTick = [&](double) {
                ++ticks;
                return true;
            };
            s->wakeTick();
            loop.run();
            check(ticks == 1 && loop.activeTimerCount() == 1, "ticking before teardown");
        }
        check(loop.activeTimerCount() == 0, "destructor cancels tick timer");
        loop.advance(Clock::Time(100));
        loop.run();
        check(ticks == 1, "destroyed app never ticks");
    }

    // 3. Reentrant close inside onTick skips render and cancels timers safely.
    {
        Fixture f;
        const auto h = f.open();
        auto& s = *f.application.session(h);
        int frames = 0;
        s.onFrame = [&](const app::FrameReport&) { ++frames; };
        s.onTick = [&](double) {
            f.application.close(h);
            return true;
        };
        s.wakeTick();
        f.loop.run();
        check(frames == 0 && f.loop.activeTimerCount() == 0, "reentrant close safe");
    }
}
} // namespace

int main() {
    check(WindowConfig{}.renderer == RendererPolicy::GpuFirst, "raw window defaults to GPU first");
    check(app::defaultWindowConfig().renderer == RendererPolicy::GpuFirst, "managed window defaults to GPU first");
    lifecycle();
    hiddenResizeAndClose();
    frames();
    input();
    sharedSoftwareWindows();
    teardown();
    queuedTextBeforeCloseVetoDrainAndTwoWindowSurvival();
    windowSessionOnTickPacingAndIdle();
    windowSessionOnTickTeardown();
}
