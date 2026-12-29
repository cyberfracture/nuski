// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/window/window.h>
#include <nuski/ui/widget.h>
#include <nuski/gfx/painter.h>
#include <nuski/gfx/software_backend.h>
#include "../src/window/platform_logic.h"
#if defined(__linux__) || defined(__FreeBSD__) || defined(__OpenBSD__)
#include "../src/window/xkb_helper.h"
#endif

#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <limits>
#include <type_traits>
#include <utility>
#if defined(__linux__)
#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#include <thread>
#include <unistd.h>
#endif

using namespace nuski;
using namespace nuski::window;

namespace nuski::window::detail {
void registerSurface(NativeSurfaceHandle, WeakRef<Window>);
} // namespace nuski::window::detail

namespace {
static_assert(std::variant_size_v<InputEvent> == 10);

struct ExhaustiveInputVisitor {
    int operator()(const PointerMoveEvent&) const { return 0; }
    int operator()(const PointerButtonEvent&) const { return 1; }
    int operator()(const ScrollEvent&) const { return 2; }
    int operator()(const KeyEvent&) const { return 3; }
    int operator()(const TextInputEvent&) const { return 4; }
    int operator()(const ImePreeditEvent&) const { return 5; }
    int operator()(const ResizeEvent&) const { return 6; }
    int operator()(const FocusEvent&) const { return 7; }
    int operator()(const CloseEvent&) const { return 8; }
    int operator()(const PaintEvent&) const { return 9; }
};

int classifyInputEvent(const InputEvent& event) {
    return std::visit(ExhaustiveInputVisitor{}, event);
}

void require(bool condition, const char* message) {
    if (condition) return;
    std::cerr << message << '\n';
    std::abort();
}

void cursorShapes() {
    static_assert(static_cast<std::uint8_t>(CursorShape::Default) == 0);
    static_assert(static_cast<std::uint8_t>(CursorShape::ResizeNWSE) == 13);
    static_assert(static_cast<std::uint8_t>(CursorShape::Hidden) == 14);
    auto window = Window::createHeadless({});
    const std::array shapes{
        CursorShape::Default,    CursorShape::Pointer,   CursorShape::Text,
        CursorShape::Grab,       CursorShape::Grabbing,  CursorShape::ResizeEW,
        CursorShape::ResizeNS,   CursorShape::NoDrop,    CursorShape::Copy,
        CursorShape::Move,       CursorShape::Wait,      CursorShape::Crosshair,
        CursorShape::ResizeNESW, CursorShape::ResizeNWSE, CursorShape::Hidden,
    };
    for (CursorShape shape : shapes) window->setCursor(shape);
    window->setCursor(CursorShape::Default);
    require(!window->isClosed(), "window stays open after setting all cursor shapes");
}

void lifecycle() {
    WindowConfig config;
    config.width = 101;
    config.height = 42;
    config.scale = 1.5f;
    auto window = Window::createHeadless(config);
    require(window->decorationMode() == WindowDecorationMode::Client, "headless client decoration fallback");
    auto handle = window->surfaceHandle();
    require(handle.kind == SurfaceKind::Headless && !handle.display && !handle.surface, "native handles");
    require(handle.widthPx == 152 && handle.heightPx == 63 && handle.scale == 1.5f, "initial size");
    require(!window->isClosed() && window->logicalWidth() == 101, "initial state");
    window->setTitle("Test");
    window->setCursor(CursorShape::Text);
    window->setImeCursorRect({4,5,1,10});
    window->setClipboardText("héllo 🪟");
    auto other = Window::createHeadless({});
    require(window->clipboardText() == "héllo 🪟" && other->clipboardText().empty(), "local clipboard");
    bool called{};
    window->requestActivationToken("test", [&](auto token) { called = token.empty(); });
    require(called, "activation callback");

    std::vector<InputEvent> events;
    window->setEventCallback([&](const InputEvent& event) { events.push_back(event); });
    window->hide();
    window->requestFrame();
    require(events.empty(), "hidden frame");
    window->show();
    window->activate();
    window->close();
    window->close();
    window->requestFrame();
    require(window->isClosed() && events.size() == 3, "terminal close");
    require(std::holds_alternative<PaintEvent>(events[0]), "paint");
    require(std::get<FocusEvent>(events[1]).focused, "focus");
    require(std::holds_alternative<CloseEvent>(events[2]), "close");
}

void injection() {
    auto window = Window::createHeadless({});
    const std::array<InputEvent, std::variant_size_v<InputEvent>> events{
        PointerMoveEvent{1,2,ModShift}, PointerButtonEvent{2,3,MouseButton::Right,true,ModCtrl,2},
        ScrollEvent{1,2,-1,3}, KeyEvent{Key::A,30,true,false,ModNone,"a"},
        TextInputEvent{"文"}, ImePreeditEvent{"abc",1,2}, ResizeEvent{17,11,0,0,2},
        FocusEvent{false}, PaintEvent{}, CloseEvent{}};
    std::vector<InputEvent> delivered;
    window->setEventCallback([&](const auto& event) { delivered.push_back(event); });
    for (auto& event : events) window->injectEvent(event);
    require(delivered.size() == events.size(), "all variants delivered synchronously");
    for (unsigned i = 0; i < events.size(); ++i)
        require(events[i].index() == delivered[i].index(), "event order");
    require(std::get<PointerButtonEvent>(delivered[1]).clickCount == 2, "button count");
    require(std::get<KeyEvent>(delivered[3]).text == "a", "key text");
    require(std::get<TextInputEvent>(delivered[4]).text == "文", "committed input");
    require(std::get<ImePreeditEvent>(delivered[5]).cursorEnd == 2, "preedit");
    require(std::get<ResizeEvent>(delivered[6]).physicalWidth == 34, "computed resize");
    require(window->physicalHeight() == 22 && window->logicalHeight() == 11, "updated height");
    require(window->scale() == 2 && window->isClosed(), "injected close");
}

void framebuffer() {
    auto window = Window::createHeadless({});
    window->injectEvent(ResizeEvent{2,2,3,3,1.5f});
    std::array<std::uint8_t, 36> bytes{};
    require(window->commitSoftwarePixels(bytes,3,3), "BGRA frame");
    const std::array<gfx::RectF, 1> partial{gfx::RectF{0.f, 0.f, 2.f, 2.f}};
    require(window->commitSoftwarePixels(bytes,3,3,partial), "partial BGRA frame");
    require(!window->commitSoftwarePixels(bytes,1,9), "frame shape mismatch");
    require(!window->commitSoftwarePixels(std::span(bytes).first(35),3,3), "short frame");
    window->close();
    require(!window->commitSoftwarePixels(bytes,3,3), "closed frame");
}

void exhaustiveInputVisit() {
    const std::array<InputEvent, 10> samples{
        PointerMoveEvent{}, PointerButtonEvent{}, ScrollEvent{}, KeyEvent{},
        TextInputEvent{}, ImePreeditEvent{}, ResizeEvent{}, FocusEvent{},
        CloseEvent{}, PaintEvent{}};
    for (int i = 0; i < 10; ++i) {
        require(classifyInputEvent(samples[std::size_t(i)]) == i, "exhaustive visit index");
    }
}

void fifoOrdering() {
    HeadlessEventLoop loop;
    auto window = Window::createHeadless({}, loop);
    std::vector<std::string> log;
    window->setEventCallback([&](const InputEvent& e) {
        log.push_back("in:" + std::to_string(classifyInputEvent(e)));
    });
    window->setPlatformEventCallback([&](const PlatformEvent& e) {
        log.push_back("plat:" + std::to_string(e.index()));
    });
    window->injectEvent(FocusEvent{true});
    window->injectPlatformEvent(PointerLeaveEvent{});
    window->injectEvent(PointerMoveEvent{5.f, 6.f, ModNone});
    window->injectPlatformEvent(ThemeChangedEvent{true});
    window->injectEvent(KeyEvent{Key::A, 30, true, false, ModNone, "a"});
    window->injectPlatformEvent(FileDropEvent{1.f, 2.f, {"sample.txt"}});
    require(log.empty(), "events deferred until loop runs");
    loop.run();
    const std::vector<std::string> expected{
        "in:7", "plat:0", "in:0", "plat:2", "in:3", "plat:3"};
    require(log == expected, "strict FIFO order across InputEvent and PlatformEvent");
}

void callbackState(bool queued) {
    HeadlessEventLoop loop;
    auto window = queued ? Window::createHeadless({}, loop) : Window::createHeadless({});
    int input = 0;
    int platform = 0;
    window->setEventCallback([&input, count = 0](const InputEvent&) mutable { input = ++count; });
    window->setPlatformEventCallback([&platform, count = 0](const PlatformEvent&) mutable {
        platform = ++count;
    });
    for (int i = 0; i < 2; ++i) {
        window->injectEvent(FocusEvent{true});
        window->injectPlatformEvent(ThemeChangedEvent{true});
    }
    loop.run();
    require(input == 2 && platform == 2, "window callbacks retain mutable state between deliveries");
}

void synchronousFrameWake() {
    HeadlessEventLoop loop;
    auto window = Window::createHeadless({}, loop);
    int paints = 0;
    window->setEventCallback([&](const InputEvent& e) {
        if (std::holds_alternative<PaintEvent>(e)) ++paints;
    });
    bool firstWake = true;
    loop.setWaitHook({}, [&] {
        if (std::exchange(firstWake, false)) loop.runOnce();
    });
    window->requestFrame();
    loop.run();
    require(paints == 1, "wake hook can dispatch the first frame immediately");
    window->requestFrame();
    window->requestFrame();
    loop.run();
    require(paints == 2, "subsequent frames still coalesce after a synchronous wake");
    loop.setWaitHook({});
}

void windowStateControls() {
    HeadlessEventLoop loop;
    auto window = Window::createHeadless({}, loop);
    std::vector<WindowStateEvent> states;
    window->setPlatformEventCallback([&](const PlatformEvent& e) {
        if (const auto* s = std::get_if<WindowStateEvent>(&e)) states.push_back(*s);
    });
    window->minimize();
    window->setMaximized(true);
    window->setMaximized(false);
    window->setFullscreen(true);
    window->setFullscreen(false);
    loop.run();
    require(states.size() == 5, "five state transitions");
    require(states[0].minimized && !states[0].maximized, "minimized state");
    require(!states[1].minimized && states[1].maximized, "maximized state");
    require(!states[2].maximized && !states[2].fullscreen, "unmaximized state");
    require(states[3].fullscreen && !states[3].minimized, "fullscreen state");
    require(!states[4].fullscreen && !states[4].minimized, "unfullscreen state");
}

void headlessRestoreNotification() {
    auto window = Window::createHeadless({});
    window->setMaximized(true);
    window->minimize();
    unsigned restores{};
    window->setPlatformEventCallback([&](const PlatformEvent& event) {
        const auto* state = std::get_if<WindowStateEvent>(&event);
        require(state && !state->minimized && state->maximized, "show reports maximized restore");
        require(!window->presentationState().minimized, "restore committed before callback");
        ++restores;
    });
    window->show();
    window->show();
    require(restores == 1, "show emits a single restore notification");
    window->setPlatformEventCallback({});
    window->minimize();
    window->setPlatformEventCallback([&](const PlatformEvent&) { window.reset(); });
    window->show();
    require(!window, "restore callback may release the window");
}

#ifdef __APPLE__
void waitForCocoaZoom(Window& window, EventLoop& loop, bool zoomed) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    do {
        loop.runOnce(10);
        const auto normal = window.normalLogicalSize();
        require(normal.width == 400 && normal.height == 260, "zoom preserves floating content size");
        if (window.presentationState().maximized != zoomed) continue;
        if (zoomed || (window.logicalWidth() == 400 && window.logicalHeight() == 260)) return;
    } while (std::chrono::steady_clock::now() < deadline);
    require(false, "Cocoa zoom did not settle");
}

void cocoaNormalBounds() {
    EventLoop loop;
    WindowConfig config;
    config.visible = false;
    auto window = Window::createNative(config, loop);
    require(window && window->requestSize(400, 260), "resize hidden Cocoa window");
    window->setMaximized(true);
    require(!window->isVisible() && !window->presentationState().maximized, "defer hidden Cocoa zoom");
    const auto area = window->availableWorkArea();
    if (area.width < 600 || area.height < 400) return;
    window->show();
    waitForCocoaZoom(*window, loop, true);
    window->setMaximized(false);
    waitForCocoaZoom(*window, loop, false);
    require(window->requestSize(420, 280), "floating resize after unzoom");
}
#endif

void logicalWindowLimits() {
    using window::detail::clampWindowSize;
    const auto nan = std::numeric_limits<float>::quiet_NaN();
    const auto inf = std::numeric_limits<float>::infinity();
    auto size = clampWindowSize(400, 100, 300, 200, {-40, 10, 250.9f, nan}, 2);
    require(size.width == 250 && size.height == 200, "logical work area caps even the minimum");
    size = clampWindowSize(400, 500, 0, 0, {0, 0, inf, -1}, nan);
    require(size.width == 400 && size.height == 500, "invalid axes ignored independently");
    size = clampWindowSize(0, 0, 0, 0, {}, 0, {0, 0});
    require(size.width == 1 && size.height == 1, "positive fallback for impossible limits");
    size = clampWindowSize(UINT32_MAX, 1, 1, 1, {0, 0, 1e30f, 0}, inf);
    require(size.width == 16384 && size.height == 1, "invalid scale defaults to one");
}

void physicalWindowLimits() {
    using window::detail::clampWindowSize;
    auto size = clampWindowSize(UINT32_MAX, UINT32_MAX, 0, 0, {}, 2);
    require(size.width == 4096 && size.height == 4096, "64 Mi pixel budget");
    size = clampWindowSize(UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX, {}, 1,
                           {UINT32_MAX, 10000});
    require(size.width == 100 && size.height == 100, "overflow-safe minimum reduction");
    size = clampWindowSize(1000, 500, 60, 12, {}, 1.5f, {100, 2000});
    const auto w = window::detail::pixels(size.width, 1.5f);
    const auto h = window::detail::pixels(size.height, 1.5f);
    require(w >= 90 && w <= 100 && h >= 18 && w * h <= 2000, "rounded pixels and feasible minima");
    size = clampWindowSize(UINT32_MAX, UINT32_MAX, 0, 0, {}, 0.25f, {UINT32_MAX, UINT64_MAX});
    require(size.width == UINT32_MAX && size.height == UINT32_MAX, "large logical axis");
}

void normalBounds() {
    auto window = Window::createHeadless({});
    auto& base = static_cast<nuski::window::detail::WindowBase&>(*window);
    base.testWorkArea_ = gfx::RectF{0, 0, 500, 240};
    require(window->availableWorkArea().width == 500, "headless work area override");
    require(window->normalLogicalSize().width == 640, "initial normal width");
    require(window->requestSize(500, 240), "floating resize");
    window->injectEvent(ResizeEvent{100, 0});
    window->setMaximized(true);
    window->injectEvent(ResizeEvent{1000, 800});
    window->minimize();
    window->injectEvent(ResizeEvent{1, 1});
    const auto minimized = window->presentationState();
    require(minimized.minimized && minimized.maximized, "minimize preserves maximization");
    const auto previous = window->normalLogicalSize();
    require(previous.width == 500 && previous.height == 240, "minimize preserves normal size");

    window->setMaximized(false);
    const auto unmaximized = window->presentationState();
    require(unmaximized.minimized && !unmaximized.maximized, "unmaximize while minimized");
    window->show();
    const auto shown = window->presentationState();
    require(!shown.minimized && !shown.maximized, "show restores floating window");
    require(window->requestSize(480, 220), "resume normal tracking");

    window->setMaximized(true);
    window->setFullscreen(true);
    const auto fullscreen = window->presentationState();
    require(fullscreen.fullscreen && fullscreen.maximized, "fullscreen preserves maximization");
    window->injectEvent(ResizeEvent{1500, 900});
    const auto normal = window->normalLogicalSize();
    require(normal.width == 480 && normal.height == 220, "preserve last valid floating bounds");
    window->injectPlatformEvent(WindowStateEvent{false, false, true});
    require(!window->presentationState().maximized, "explicit fullscreen state clears maximization");
    window->injectPlatformEvent(WindowStateEvent{});
    require(!window->presentationState().maximized, "floating clears restore flag");
}

void notificationToast() {
    static_assert(std::is_same_v<std::underlying_type_t<WindowRole>, std::uint8_t>);
    static_assert(std::is_same_v<std::underlying_type_t<ToastAnchor>, std::uint8_t>);
    WindowConfig config;
    config.width = 120;
    config.height = 60;
    config.scale = 2.0f;
    config.role = WindowRole::NotificationToast;
    config.toastAnchor = ToastAnchor::TopLeft;
    config.toastMarginX = 24;
    config.toastMarginY = 12;
    auto window = Window::createHeadless(config);
    require(window && window->logicalWidth() == 120 && window->physicalWidth() == 240,
            "headless notification toast creation");
    require(window->requestSize(180, 90), "toast resize accepted");
    require(window->logicalWidth() == 180 && window->logicalHeight() == 90,
            "toast logical resize");
    require(window->physicalWidth() == 360 && window->physicalHeight() == 180,
            "toast physical resize");

    std::vector<InputEvent> events;
    window->setEventCallback([&](const InputEvent& event) { events.push_back(event); });
    require(window->requestSize(150, 75), "second toast resize accepted");
    require(events.size() == 1, "resize event emitted");
    const auto& resized = std::get<ResizeEvent>(events.front());
    require(resized.logicalWidth == 150 && resized.physicalWidth == 300 && resized.scale == 2.0f,
            "resize event dimensions");
    window->activate("token");
    require(events.size() == 1, "toast activation never focuses");
    require(!window->requestSize(0, 75) && !window->requestSize(150, 0), "reject empty resize");
    window->close();
    require(!window->requestSize(150, 75), "closed toast rejects resize");
}

void multiClick() {
    MultiClickTracker tracker;
    require(tracker.recordPress(MouseButton::Left, 10.f, 20.f, 0) == 1, "first click");
    require(tracker.recordPress(MouseButton::Left, 12.f, 22.f, 200) == 2, "double click");
    require(tracker.recordPress(MouseButton::Left, 14.f, 20.f, 600) == 3, "triple click at 400ms");
    require(tracker.recordPress(MouseButton::Left, 14.f, 20.f, 1001) == 1, "reset after >400ms");
    require(tracker.recordPress(MouseButton::Left, 18.1f, 20.f, 1100) == 1, "reset after >4px");
    require(tracker.recordPress(MouseButton::Left, 18.1f, 20.f, 1200) == 2, "second click");
    require(tracker.recordPress(MouseButton::Right, 18.1f, 20.f, 1250) == 1, "different button");
    tracker.reset();
    require(tracker.recordPress(MouseButton::Right, 18.1f, 20.f, 1260) == 1, "manual reset");
}

class DamageSpyWindow final : public Window, public WeakAnchor {
public:
    DamageSpyWindow(unsigned w, unsigned h) {
        handle_.kind = SurfaceKind::Xcb;
        handle_.display = this;
        handle_.surface = this;
        handle_.widthPx = w;
        handle_.heightPx = h;
        handle_.scale = 1.f;
        detail::registerSurface(handle_, WeakRef<Window>(*this, *this));
    }
    ~DamageSpyWindow() override { detachLifetime(); }

    NativeSurfaceHandle surfaceHandle() const noexcept override { return handle_; }
    unsigned logicalWidth() const noexcept override { return handle_.widthPx; }
    unsigned logicalHeight() const noexcept override { return handle_.heightPx; }
    unsigned physicalWidth() const noexcept override { return handle_.widthPx; }
    unsigned physicalHeight() const noexcept override { return handle_.heightPx; }
    float scale() const noexcept override { return handle_.scale; }
    void setTitle(std::string_view) override {}
    void setCursor(CursorShape) override {}
    void setImeCursorRect(gfx::RectF) override {}
    void show() override {}
    void hide() override {}
    void close() override {}
    bool isClosed() const noexcept override { return false; }
    void requestFrame() override {}
    void activate(std::string_view) override {}
    void requestActivationToken(std::string_view, std::function<void(std::string)>) override {}
    void setClipboardText(std::string_view) override {}
    std::string clipboardText() const override { return {}; }
    void setEventCallback(EventCallback) override {}
    void injectEvent(const InputEvent&) override {}
    bool commitSoftwarePixels(std::span<const std::uint8_t>, unsigned, unsigned) override {
        return false;
    }
    bool commitSoftwarePixels(std::span<const std::uint8_t> bytes, unsigned w, unsigned h,
                              std::span<const gfx::RectF> damage) override {
        ++commits;
        lastDamage.assign(damage.begin(), damage.end());
        return w == handle_.widthPx && h == handle_.heightPx && bytes.size() == std::size_t(w) * h * 4;
    }

    unsigned commits{};
    std::vector<gfx::RectF> lastDamage;

private:
    NativeSurfaceHandle handle_;
};

void compareWithFullRender(Presenter& presenter, const gfx::DrawList& list,
                           const gfx::SkylineAtlas& masks, const gfx::SkylineAtlas& sprites,
                           gfx::Rgba8 clear, unsigned w, unsigned h) {
    gfx::SoftwareBackend reference;
    require(reference.resize(w, h, gfx::FramebufferFormat::RGBA8), "reference resize");
    reference.render(list, masks, sprites, clear);
    std::vector<std::uint8_t> actual;
    unsigned aw{}, ah{};
    require(presenter.readbackRgba(actual, aw, ah), "incremental readback");
    require(aw == w && ah == h, "incremental readback size");
    const auto expected = reference.pixels();
    require(actual.size() == expected.size(), "incremental readback byte count");
    require(std::equal(actual.begin(), actual.end(), expected.begin()), "pixel-identical incremental output");
}

void incrementalDamage() {
    constexpr unsigned kW = 256, kH = 256;
    const gfx::Rgba8 clear{16, 24, 32, 255};
    DamageSpyWindow spy(kW, kH);
    auto presenter = createSoftwarePresenter(spy.surfaceHandle());
    gfx::SkylineAtlas masks{gfx::AtlasFormat::R8};
    gfx::SkylineAtlas sprites{gfx::AtlasFormat::RGBA8};

    gfx::DrawList frame1;
    gfx::Painter(frame1).fillRoundedRect({8.f, 8.f, 32.f, 32.f}, {}, {220, 40, 60, 255});
    const auto r1 = presenter->present(frame1, masks, sprites, clear);
    require(r1.ok && spy.commits == 1 && spy.lastDamage.size() == 1, "initial full frame");
    require(spy.lastDamage[0].width == float(kW) && spy.lastDamage[0].height == float(kH), "full damage rect");
    compareWithFullRender(*presenter, frame1, masks, sprites, clear, kW, kH);

    const auto r2 = presenter->present(frame1, masks, sprites, clear);
    require(r2.ok && r2.frameDigest == r1.frameDigest && spy.commits == 1, "identical frame skips redundant commit");

    gfx::DrawList frame3;
    gfx::Painter p3(frame3);
    p3.fillRoundedRect({8.f, 8.f, 32.f, 32.f}, {}, {220, 40, 60, 255});
    p3.fillRoundedRect({196.f, 196.f, 24.f, 24.f}, {}, {40, 200, 120, 255});
    const auto r3 = presenter->present(frame3, masks, sprites, clear);
    require(r3.ok && r3.frameDigest != r1.frameDigest && spy.lastDamage.size() == 1, "partial damage delivered");
    require(spy.lastDamage[0].width < float(kW) && spy.lastDamage[0].height < float(kH), "strictly partial damage");
    compareWithFullRender(*presenter, frame3, masks, sprites, clear, kW, kH);
}

struct Scene {
    gfx::SkylineAtlas masks{gfx::AtlasFormat::R8};
    gfx::SkylineAtlas sprites{gfx::AtlasFormat::RGBA8};
    gfx::DrawList list;
    Scene() {
        auto mask = masks.allocate(1,1);
        auto sprite = sprites.allocate(1,1);
        require(mask && masks.write(*mask, std::array<std::uint8_t,1>{255}), "write mask");
        require(sprite && sprites.write(*sprite, std::array<std::uint8_t,4>{7,27,47,255}), "write sprite");
        gfx::Painter painter(list);
        painter.fillRoundedRect({0,0,4,4}, {}, {240,20,10,255});
        painter.drawGlyph({4,0,4,4}, *mask, {10,220,30,255}, 0);
        painter.drawSprite({8,0,4,4}, *sprite, {255,255,255,255}, 0);
    }
    PresentResult present(Presenter& presenter) {
        return presenter.present(list, masks, sprites, {12,34,56,255});
    }
};

void verifyPixels(Presenter& presenter, unsigned width, unsigned height) {
    std::vector<std::uint8_t> out;
    unsigned w{}, h{};
    require(presenter.readbackRgba(out,w,h), "readback");
    require(w == width && h == height && out.size() == w * h * 4, "readback dimensions");
    auto pixel = [&](unsigned x) {
        auto offset = 4 * (w + x);
        return gfx::Rgba8{out[offset],out[offset+1],out[offset+2],out[offset+3]};
    };
    require(pixel(1) == gfx::Rgba8{240,20,10,255}, "rectangle RGBA");
    require(pixel(5) == gfx::Rgba8{10,220,30,255}, "glyph RGBA");
    require(pixel(9) == gfx::Rgba8{7,27,47,255}, "sprite RGBA");
    require(pixel(13) == gfx::Rgba8{12,34,56,255}, "clear RGBA");
}

void software() {
    auto window = Window::createHeadless(WindowConfig{.width=16,.height=8});
    auto presenter = createSoftwarePresenter(window->surfaceHandle());
    Scene scene;
    auto first = scene.present(*presenter);
    require(!presenter->isGpu() && first.ok && !first.usedGpu && first.frameDigest, "CPU frame");
    verifyPixels(*presenter, 16, 8);
    require(first.frameDigest == scene.present(*presenter).frameDigest, "stable digest");
    require(!presenter->resize(0,1,1) && !scene.present(*presenter).ok, "empty framebuffer");
    require(presenter->resize(32,16,2) && scene.present(*presenter).ok, "resize");
    verifyPixels(*presenter, 32, 16);
}

void theme() {
    const auto info = querySystemTheme();
    require(std::isfinite(info.uiFontSizePt) && info.uiFontSizePt > 0, "font size");
    require(std::isfinite(contrast(info.text, info.windowBg)), "theme colors");
}

void uriListBasic() {
#ifdef _WIN32
    const std::string payload =
        "# comment line\r\n"
        "\r\n"
        "file:///C:/Temp/hello%20world/%E6%96%87.txt\r\n"
        "file://localhost/C:/Temp/local.txt\n"
        "file://LOCALHOST/C:/Temp/upper.txt\r\n";
    const std::string exp0 = "C:/Temp/hello world/\xe6\x96\x87.txt";
    const std::string exp1 = "C:/Temp/local.txt";
    const std::string exp2 = "C:/Temp/upper.txt";
#else
    const std::string payload =
        "# comment line\r\n"
        "\r\n"
        "file:///tmp/hello%20world/%E6%96%87.txt\r\n"
        "file://localhost/tmp/local.txt\n"
        "file://LOCALHOST/tmp/upper.txt\r\n";
    const std::string exp0 = "/tmp/hello world/\xe6\x96\x87.txt";
    const std::string exp1 = "/tmp/local.txt";
    const std::string exp2 = "/tmp/upper.txt";
#endif
    const auto paths = detail::parseUriList(payload);
    require(paths.size() == 3, "three valid uri-list paths");
    require(paths[0] == exp0, "percent and utf8 decode");
    require(paths[1] == exp1, "localhost host accepted");
    require(paths[2] == exp2, "case-insensitive localhost accepted");
}

void uriListRejections() {
    std::string payload =
        "http://example.com/a.txt\n"
        "https://example.com/b.txt\n"
        "file:/tmp/no-authority.txt\n"
        "file://evil/etc/passwd\n"
        "file://evil/share/secret.txt\n"
        "file:///tmp/nul%00byte.txt\n"
        "file:///tmp/raw";
    payload.push_back('\0');
    payload += "nul.txt\n";
    const auto paths = detail::parseUriList(payload);
    require(paths.empty(), "rejected non-file, remote host, and embedded nul uris");
}

void uriListCaps() {
    std::string huge(detail::kMaxUriListBytes + 16, 'a');
    require(detail::parseUriList(huge).empty(), "reject >4 MiB uri-list");

#ifdef _WIN32
    constexpr const char* kUriPrefix = "file:///C:/Temp/f";
    constexpr const char* kPathPrefix = "C:/Temp/f";
#else
    constexpr const char* kUriPrefix = "file:///tmp/f";
    constexpr const char* kPathPrefix = "/tmp/f";
#endif
    std::string many;
    many.reserve(5000 * 28);
    for (int i = 0; i < 4200; ++i) {
        many += kUriPrefix;
        many += std::to_string(i);
        many += ".txt\n";
    }
    const auto paths = detail::parseUriList(many);
    require(paths.size() == detail::kMaxUriListPaths, "cap uri-list at 4096 paths");
    require(paths.front() == std::string(kPathPrefix) + "0.txt", "first capped path");
    require(paths.back() == std::string(kPathPrefix) + "4095.txt", "last capped path");
}

void xftDpiParsing() {
    const auto s1 = detail::parseXftDpi("Xft.antialias:\t1\nXft.dpi:\t144\n");
    require(s1.has_value() && std::abs(*s1 - 1.5f) < 1e-4f, "144 dpi -> 1.5x");

    const auto s2 = detail::parseXftDpi("Xft.dpi: 96\nXft.dpi: 192\n");
    require(s2.has_value() && std::abs(*s2 - 2.0f) < 1e-4f, "last Xft.dpi wins");

    const auto low = detail::parseXftDpi("Xft.dpi: 12");
    require(low.has_value() && std::abs(*low - 0.5f) < 1e-4f, "clamp min 48 dpi");

    const auto high = detail::parseXftDpi("Xft.dpi: 900");
    require(high.has_value() && std::abs(*high - 6.0f) < 1e-4f, "clamp max 576 dpi");

    require(!detail::parseXftDpi("").has_value(), "empty resources");
    require(!detail::parseXftDpi("Other.Xft.dpi: 144").has_value(), "unrelated key");
    require(!detail::parseXftDpi("Xft.dpi: bogus").has_value(), "malformed dpi");
    require(!detail::parseXftDpi("Xft.dpi: -96").has_value(), "negative dpi");
    require(!detail::parseXftDpi("Xft.dpi: 0").has_value(), "zero dpi");

    require(std::abs(detail::resolveXftDpiScale("Xft.dpi: 192") - 2.0f) < 1e-4f, "resolved 2x scale");
    require(std::abs(detail::resolveXftDpiScale("Xft.antialias: 1") - 1.0f) < 1e-4f,
            "removed Xft.dpi resets scale to 1.0");
    require(std::abs(detail::resolveXftDpiScale("") - 1.0f) < 1e-4f,
            "empty resources resets scale to 1.0");
}

void xdndInlineAndDrop() {
    constexpr std::uint32_t kSrc = 0x1234u;
    constexpr std::uint32_t kUri = 42u;
    constexpr std::uint32_t kCopy = 99u;
    detail::XdndStateMachine sm({kUri, kCopy});

    const auto enter = sm.onEnter({kSrc, (5u << 24), 10u, kUri, 0u});
    require(!enter.needTypeList, "inline enter needs no typelist");
    require(enter.hasUriList, "inline enter finds uri-list");
    require(sm.active(), "active state");
    require(sm.version() == 5u, "v5 version");

    const std::uint32_t packedCoords =
        (std::uint32_t(std::uint16_t(std::int16_t(-12))) << 16) | std::uint16_t(std::int16_t(340));
    const auto status = sm.onPosition({kSrc, 0u, packedCoords, 777u, kCopy});
    require(status.has_value(), "position yields status");
    require(status->accepted, "status accepted");
    require(status->action == kCopy, "status copy action");
    require(sm.rootX() == -12, "signed root x unpacked");
    require(sm.rootY() == 340, "signed root y unpacked");

    const auto drop = sm.onDrop({kSrc, 0u, 888u, 0u, 0u});
    require(drop.has_value(), "drop yields action");
    require(drop->convertSelection, "drop triggers selection");
    require(!drop->immediateFinished.has_value(), "no immediate finish on accepted drop");
    require(drop->targetAtom == kUri, "drop target atom");
    require(drop->timestamp == 888u, "drop timestamp");

    const auto fin = sm.onSelectionComplete(true);
    require(fin.has_value(), "selection completion yields finished");
    require(fin->accepted, "finished accepted");
    require(fin->action == kCopy, "finished copy action");
    require(!sm.active(), "reset after finish");
}

void xdndTypeListAndLeave() {
    constexpr std::uint32_t kSrc = 0x5678u;
    constexpr std::uint32_t kUri = 42u;
    constexpr std::uint32_t kCopy = 99u;
    detail::XdndStateMachine sm({kUri, kCopy});

    const auto enter = sm.onEnter({kSrc, (5u << 24) | 1u, 1u, 2u, 3u});
    require(enter.needTypeList && !enter.hasUriList, "more than 3 types requests XdndTypeList");
    const std::array<std::uint32_t, 4> types{1u, 2u, kUri, 4u};
    require(sm.setTypeList(types) && sm.hasUriList(), "setTypeList enables uri-list");

    sm.onLeave(kSrc);
    require(!sm.active(), "leave resets state");
    require(!sm.onPosition({kSrc, 0u, 0u, 1u, kCopy}).has_value(), "position ignored after leave");

    sm.onEnter({kSrc, (5u << 24), 7u, 8u, 0u});
    const auto rejStatus = sm.onPosition({kSrc, 0u, 0u, 2u, kCopy});
    require(rejStatus.has_value() && !rejStatus->accepted && rejStatus->action == 0u, "reject non-uri");
    const auto rejDrop = sm.onDrop({kSrc, 0u, 3u, 0u, 0u});
    require(rejDrop.has_value(), "rejected drop yields action");
    require(!rejDrop->convertSelection, "rejected drop does not convert selection");
    require(rejDrop->immediateFinished.has_value(), "immediate finished");
    require(!rejDrop->immediateFinished->accepted, "immediate finished rejected");
}

void xdndLeaveCancelsPendingDrop() {
    constexpr std::uint32_t kSrc = 0x9001u;
    constexpr std::uint32_t kUri = 42u;
    constexpr std::uint32_t kCopy = 99u;
    detail::XdndStateMachine sm({kUri, kCopy});

    sm.onEnter({kSrc, (5u << 24), kUri, 0u, 0u});
    const auto drop = sm.onDrop({kSrc, 0u, 100u, 0u, 0u});
    require(drop.has_value(), "drop yields action");
    require(drop->convertSelection, "drop starts awaiting selection");
    require(sm.awaitingSelection(), "awaiting selection before leave");

    sm.onLeave(kSrc);
    require(!sm.active(), "leave clears active");
    require(!sm.awaitingSelection(), "leave clears awaiting selection");
    require(!sm.onSelectionComplete(true).has_value(), "stale completion rejected after leave");
}

void xdndOverlappingDrops() {
    constexpr std::uint32_t kSrcA = 0x1001u;
    constexpr std::uint32_t kSrcB = 0x2002u;
    constexpr std::uint32_t kUri = 42u;
    constexpr std::uint32_t kCopy = 99u;
    constexpr std::array<std::uint32_t, 8> kProps{200u, 201u, 202u, 203u, 204u, 205u, 206u, 207u};
    detail::XdndStateMachine sm({kUri, kCopy, kProps});

    sm.onEnter({kSrcA, (5u << 24), kUri, 0u, 0u});
    const auto dropA = sm.onDrop({kSrcA, 0u, 111u, 0u, 0u});
    require(dropA.has_value(), "drop A yields action");
    require(dropA->convertSelection, "drop A triggers conversion");
    require(dropA->propertyAtom == 200u, "drop A uses slot 0");
    require(dropA->generation == 1u, "drop A generation 1");
    require(sm.isDropProperty(200u), "recognizes XDND drop property ring");
    require(!sm.isDropProperty(999u), "rejects non-ring property");
    require(sm.matchesDropProperty(200u), "active drop matches slot 0");

    sm.onLeave(kSrcA);
    require(!sm.matchesDropProperty(200u), "leave invalidates drop A property match");
    require(!sm.matchesSelectionNotify(200u, 111u), "delayed drop A notify rejected while idle");

    sm.onEnter({kSrcB, (5u << 24), kUri, 0u, 0u});
    const auto dropB = sm.onDrop({kSrcB, 0u, 222u, 0u, 0u});
    require(dropB.has_value(), "drop B yields action");
    require(dropB->convertSelection, "drop B triggers conversion");
    require(dropB->propertyAtom == 201u, "drop B rotates to slot 1");
    require(dropB->generation == 2u, "drop B generation 2");
    require(!sm.matchesSelectionNotify(200u, 111u), "stale drop A property rejected during drop B");
    require(!sm.matchesDropProperty(200u), "stale drop A INCR chunk rejected during drop B");
    require(!sm.matchesSelectionNotify(0u, 111u), "stale drop A rejection timestamp ignored");
    require(sm.awaitingSelection(), "drop B remains active after stale A notifications");
    require(sm.matchesSelectionNotify(201u, 222u), "drop B SelectionNotify matches slot 1");
    require(sm.matchesDropProperty(201u), "drop B INCR chunk matches slot 1");
    const auto finB = sm.onSelectionComplete(true);
    require(finB.has_value(), "drop B produces finished reply");
    require(finB->sourceWindow == kSrcB, "drop B source preserved");
    require(finB->accepted, "drop B accepted");
    require(finB->action == kCopy, "drop B copy action");

    sm.onEnter({kSrcB, (5u << 24), kUri, 0u, 0u});
    const auto dropC = sm.onDrop({kSrcB, 0u, 333u, 0u, 0u});
    require(dropC.has_value(), "drop C yields action");
    require(dropC->propertyAtom == 202u, "drop C rotates to slot 2");
    require(dropC->generation == 3u, "drop C generation 3");
    require(!sm.matchesSelectionNotify(0u, 222u), "mismatched rejection timestamp ignored");
    require(sm.matchesSelectionNotify(0u, 333u), "matching rejection timestamp accepted");
    const auto finC = sm.onSelectionComplete(false);
    require(finC.has_value(), "drop C produces abort finished reply");
    require(!finC->accepted, "drop C not accepted");
    require(finC->action == 0u, "drop C zero action");
}

void xdndWraparoundRejectsStaleTimestamp() {
    constexpr std::uint32_t kSrcA = 0x3001u;
    constexpr std::uint32_t kSrcB = 0x3002u;
    constexpr std::uint32_t kUri = 42u;
    constexpr std::uint32_t kCopy = 99u;
    constexpr std::array<std::uint32_t, 8> kProps{200u, 201u, 202u, 203u, 204u, 205u, 206u, 207u};
    detail::XdndStateMachine sm({kUri, kCopy, kProps});

    for (std::uint32_t i = 0; i < 8; ++i) {
        sm.onEnter({kSrcA, (5u << 24), kUri, 0u, 0u});
        const auto cancelled = sm.onDrop({kSrcA, 0u, 1000u + i, 0u, 0u});
        require(cancelled.has_value(), "cancelled drop yields action");
        require(cancelled->propertyAtom == kProps[i], "cancelled drop advances slot");
        require(sm.onLeave(kSrcA), "drop cancelled by matching leave");
        require(sm.isDropPropertyQuarantined(kProps[i]), "cancelled slot quarantined");
    }

    sm.onEnter({kSrcB, (5u << 24), kUri, 0u, 0u});
    const auto exhausted = sm.onDrop({kSrcB, 0u, 222u, 0u, 0u});
    require(exhausted.has_value(), "9th drop yields abortable action");
    require(exhausted->propertyAtom == 0u,
            "9th drop safely returns 0 when all 8 slots are quarantined");
    const auto abortFin = sm.onSelectionComplete(false);
    require(abortFin.has_value(), "aborted 9th drop produces finished reply");
    require(!abortFin->accepted, "aborted 9th drop reports rejected");
    require(abortFin->action == 0u, "aborted 9th drop reports zero action");

    require(!sm.matchesQuarantinedDropNotify(200u, 999u),
            "mismatched timestamp does not match quarantined slot 0");
    require(!sm.resolveStaleDropProperty(200u, 999u),
            "mismatched timestamp does not release quarantined slot 0");
    require(sm.isDropPropertyQuarantined(200u), "slot 0 stays quarantined after bad timestamp");
    require(sm.matchesQuarantinedDropNotify(200u, 1000u),
            "exact timestamp matches quarantined slot 0");
    require(sm.resolveStaleDropProperty(200u, 1000u),
            "exact timestamp releases non-INCR quarantined slot 0");
    require(!sm.isDropPropertyQuarantined(200u), "slot 0 cleared after exact stale resolve");

    sm.onEnter({kSrcB, (5u << 24), kUri, 0u, 0u});
    const auto dropI = sm.onDrop({kSrcB, 0u, 222u, 0u, 0u});
    require(dropI.has_value(), "drop succeeds once a slot is released");
    require(dropI->propertyAtom == 200u, "new drop acquires cleanly released slot 0");
    require(!sm.matchesSelectionNotify(200u, 1000u),
            "stale drop A timestamp rejected on reacquired slot 0");
    require(!sm.matchesSelectionNotify(200u, 0u),
            "zero timestamp never bypasses active drop timestamp");
    require(sm.matchesSelectionNotify(200u, 222u),
            "drop I matching timestamp accepted on released slot 0");
    require(sm.onSelectionComplete(true).has_value(), "drop I completes cleanly");
}

void xdndStaleIncrQuarantineAndTerminator() {
    constexpr std::uint32_t kSrcA = 0x3011u;
    constexpr std::uint32_t kSrcB = 0x3012u;
    constexpr std::uint32_t kUri = 42u;
    constexpr std::uint32_t kCopy = 99u;
    constexpr std::array<std::uint32_t, 8> kProps{200u, 201u, 202u, 203u, 204u, 205u, 206u, 207u};
    detail::XdndStateMachine sm({kUri, kCopy, kProps});

    for (std::uint32_t i = 0; i < 8; ++i) {
        sm.onEnter({kSrcA, (5u << 24), kUri, 0u, 0u});
        (void)sm.onDrop({kSrcA, 0u, 1000u + i, 0u, 0u});
        require(sm.onLeave(kSrcA), "cancel drop to quarantine all 8 slots");
    }

    require(!sm.quarantineDropIfIncr(201u, 999u, true),
            "mismatched timestamp cannot INCR-quarantine slot 1");
    require(!sm.quarantineDropIfIncr(201u, 1001u, false),
            "non-INCR type does not INCR-quarantine slot 1");
    require(sm.quarantineDropIfIncr(201u, 1001u, true),
            "stale XDND INCR announcement upgrades slot 1 to INCR quarantine");
    require(sm.isDropPropertyQuarantined(201u), "INCR-quarantined slot stays quarantined");
    require(sm.isDropPropertyIncrQuarantined(201u), "INCR-quarantined flag set on slot 1");
    require(!sm.resolveStaleDropProperty(201u, 1001u),
            "SelectionNotify cannot release INCR-quarantined XDND slot");

    sm.onEnter({kSrcB, (5u << 24), kUri, 0u, 0u});
    const auto blocked = sm.onDrop({kSrcB, 0u, 333u, 0u, 0u});
    require(blocked.has_value(), "blocked drop yields action");
    require(blocked->propertyAtom == 0u, "INCR-quarantined slot is never reused");
    require(sm.onSelectionComplete(false).has_value(), "blocked drop aborts cleanly");

    require(!sm.resolveDropIncrTerminator(201u, 0u, true),
            "actualType==0 never releases INCR-quarantined XDND slot");
    require(!sm.resolveDropIncrTerminator(201u, kUri, false),
            "non-empty chunk never releases INCR-quarantined XDND slot");
    require(sm.isDropPropertyIncrQuarantined(201u),
            "slot 1 remains INCR-quarantined before genuine terminator");
    require(sm.resolveDropIncrTerminator(201u, kUri, true),
            "genuine actualType!=0 empty terminator releases slot 1");
    require(!sm.isDropPropertyQuarantined(201u), "slot 1 quarantine cleared");
    require(!sm.isDropPropertyIncrQuarantined(201u), "slot 1 INCR quarantine cleared");

    sm.onEnter({kSrcB, (5u << 24), kUri, 0u, 0u});
    const auto recovered = sm.onDrop({kSrcB, 0u, 444u, 0u, 0u});
    require(recovered.has_value(), "recovered drop starts");
    require(recovered->propertyAtom == 201u, "released slot 1 is reusable after INCR terminator");
    require(sm.onSelectionComplete(true).has_value(), "recovered drop finishes");
}

void xdndMismatchedDropPreservesActive() {
    constexpr std::uint32_t kSrcA = 0x3201u;
    constexpr std::uint32_t kSrcB = 0x3202u;
    constexpr std::uint32_t kUri = 42u;
    constexpr std::uint32_t kCopy = 99u;
    constexpr std::array<std::uint32_t, 8> kProps{200u, 201u, 202u, 203u, 204u, 205u, 206u, 207u};
    detail::XdndStateMachine sm({kUri, kCopy, kProps});

    require(!sm.onDrop({kSrcA, 0u, 111u, 0u, 0u}).has_value(), "idle onDrop returns nullopt");
    require(!sm.active(), "idle onDrop leaves machine idle");

    sm.onEnter({kSrcB, (5u << 24), kUri, 0u, 0u});
    const auto dropB = sm.onDrop({kSrcB, 0u, 222u, 0u, 0u});
    require(dropB.has_value(), "drop B active");
    require(dropB->propertyAtom == 200u, "drop B uses slot 0");

    require(!sm.onDrop({kSrcA, 0u, 999u, 0u, 0u}).has_value(),
            "mismatched source onDrop returns nullopt");
    require(!sm.onDrop({0u, 0u, 999u, 0u, 0u}).has_value(),
            "zero source onDrop returns nullopt");
    require(sm.active(), "mismatched onDrop preserves active state");
    require(sm.awaitingSelection(), "mismatched onDrop preserves awaiting selection");
    require(sm.sourceWindow() == kSrcB, "mismatched onDrop preserves source B");
    require(sm.pendingDropProperty() == 200u, "mismatched onDrop preserves pending property");
    require(sm.pendingDropTimestamp() == 222u, "mismatched onDrop preserves pending timestamp");
    require(!sm.matchesSelectionNotify(200u, 0u), "zero timestamp rejected for drop B");
    require(sm.matchesSelectionNotify(200u, 222u), "drop B timestamp still matches");

    const auto fin = sm.onSelectionComplete(true);
    require(fin.has_value(), "drop B finishes cleanly after mismatched onDrop");
    require(fin->sourceWindow == kSrcB, "finished reply targets source B");
    require(fin->accepted, "drop B accepted");
}

void xdndQuarantinedSlotAvoidsReuse() {
    constexpr std::uint32_t kSrcA = 0x3301u;
    constexpr std::uint32_t kSrcB = 0x3302u;
    constexpr std::uint32_t kUri = 42u;
    constexpr std::uint32_t kCopy = 99u;
    constexpr std::array<std::uint32_t, 8> kProps{200u, 201u, 202u, 203u, 204u, 205u, 206u, 207u};
    detail::XdndStateMachine sm({kUri, kCopy, kProps});

    sm.onEnter({kSrcA, (5u << 24), kUri, 0u, 0u});
    const auto drop0 = sm.onDrop({kSrcA, 0u, 0u, 0u, 0u});
    require(drop0.has_value(), "drop 0 started");
    require(drop0->propertyAtom == 200u, "drop 0 uses slot 0");
    require(sm.onLeave(kSrcA), "drop 0 cancelled");
    require(sm.isDropPropertyQuarantined(200u), "cancelled slot 0 is quarantined");

    for (std::uint32_t i = 1; i < 8; ++i) {
        sm.onEnter({kSrcB, (5u << 24), kUri, 0u, 0u});
        const auto d = sm.onDrop({kSrcB, 0u, 0u, 0u, 0u});
        require(d.has_value(), "clean drop started");
        require(d->propertyAtom == kProps[i], "clean drop uses next slot");
        require(sm.onSelectionComplete(true).has_value(), "clean drop finishes");
    }

    sm.onEnter({kSrcB, (5u << 24), kUri, 0u, 0u});
    const auto drop8 = sm.onDrop({kSrcB, 0u, 0u, 0u, 0u});
    require(drop8.has_value(), "9th drop started");
    require(drop8->propertyAtom == 201u, "9th drop skips quarantined slot 0");
    require(!sm.matchesSelectionNotify(200u, 0u), "late zero-ts notify on quarantined slot rejected");
    require(!sm.resolveStaleDropProperty(200u, 999u), "wrong timestamp does not clear slot 0");
    require(sm.resolveStaleDropProperty(200u, 0u), "stale notify resolves quarantined slot 0");
    require(!sm.isDropPropertyQuarantined(200u), "slot 0 quarantine cleared");
    require(sm.onSelectionComplete(true).has_value(), "9th drop completes");
}

void xdndCancelledZeroTimestampQuarantine() {
    constexpr std::uint32_t kSrcA = 0x3401u;
    constexpr std::uint32_t kSrcB = 0x3402u;
    constexpr std::uint32_t kUri = 42u;
    constexpr std::uint32_t kCopy = 99u;
    constexpr std::array<std::uint32_t, 8> kProps{200u, 201u, 202u, 203u, 204u, 205u, 206u, 207u};
    detail::XdndStateMachine sm({kUri, kCopy, kProps});

    sm.onEnter({kSrcA, (5u << 24), kUri, 0u, 0u});
    require(sm.needsDropTimestamp({kSrcA, 0u, 0u, 0u, 0u}), "zero timestamp drop needs fallback");
    require(!sm.needsDropTimestamp({kSrcA, 0u, 555u, 0u, 0u}), "nonzero timestamp drop needs no fallback");
    const auto drop1 = sm.onDrop({kSrcA, 0u, 0u, 0u, 0u});
    require(drop1.has_value(), "first zero-timestamp drop starts");
    require(!sm.hasQuarantinedZeroTimestamp(), "no zero-timestamp quarantine before cancel");
    require(sm.matchesSelectionNotify(0u, 0u), "initial zero-timestamp rejection matches before cancel");
    require(sm.onLeave(kSrcA), "cancel first zero-timestamp drop");
    require(sm.hasQuarantinedZeroTimestamp(), "cancelled zero-timestamp drop sets quarantine");
    require(sm.isDropPropertyQuarantined(drop1->propertyAtom), "cancelled drop property quarantined");

    sm.onEnter({kSrcB, (5u << 24), kUri, 0u, 0u});
    const auto drop2 = sm.onDrop({kSrcB, 0u, 0u, 0u, 0u});
    require(drop2.has_value(), "second zero-timestamp drop starts");
    require(drop2->propertyAtom != drop1->propertyAtom, "second drop skips quarantined property");
    require(!sm.matchesSelectionNotify(0u, 0u),
            "ambiguous property==0 time==0 rejection ignored after zero-ts cancel");
    require(sm.matchesSelectionNotify(drop2->propertyAtom, 0u),
            "explicit property match on second drop still accepted");
    require(sm.onSelectionComplete(true).has_value(), "second drop completes cleanly");

    sm.onEnter({kSrcB, (5u << 24), kUri, 0u, 0u});
    const auto drop3 = sm.onDrop({kSrcB, 0u, 0u, 0u, 0u}, 7777u);
    require(drop3.has_value(), "fallback timestamp drop starts");
    require(drop3->timestamp == 7777u, "fallback server timestamp applied");
    require(!sm.matchesSelectionNotify(0u, 0u), "stale zero-ts rejection ignored for fallback drop");
    require(sm.matchesSelectionNotify(0u, 7777u), "unique fallback timestamp rejection accepted");
    const auto aborted = sm.abortActiveSession(kSrcB);
    require(aborted.has_value(), "abortActiveSession returns finished reply");
    require(!aborted->accepted, "abortActiveSession reports rejected drop");
    require(!sm.active(), "abortActiveSession resets state");
}

void xdndQuarantinedTimestampCollision() {
    constexpr std::uint32_t kSrcA = 0x3501u;
    constexpr std::uint32_t kSrcB = 0x3502u;
    constexpr std::uint32_t kUri = 42u;
    constexpr std::uint32_t kCopy = 99u;
    constexpr std::array<std::uint32_t, 8> kProps{200u, 201u, 202u, 203u, 204u, 205u, 206u, 207u};
    detail::XdndStateMachine sm({kUri, kCopy, kProps});

    sm.onEnter({kSrcA, (5u << 24), kUri, 0u, 0u});
    const auto dropA = sm.onDrop({kSrcA, 0u, 1000u, 0u, 0u});
    require(dropA.has_value(), "drop A starts");
    require(dropA->propertyAtom == 200u, "drop A uses slot 0");
    require(dropA->timestamp == 1000u, "drop A uses timestamp 1000");
    require(sm.onLeave(kSrcA), "cancel drop A");
    require(sm.hasQuarantinedTimestamp(1000u), "cancelled drop A timestamp 1000 is quarantined");
    require(!sm.hasQuarantinedTimestamp(1001u), "unrelated timestamp 1001 is not quarantined");
    require(!sm.hasQuarantinedTimestamp(0u), "zero is not a quarantined nonzero timestamp");
    require(sm.needsDropTimestamp(1000u), "needsDropTimestamp(1000) is true");
    require(!sm.needsDropTimestamp(1001u), "needsDropTimestamp(1001) is false");

    sm.onEnter({kSrcB, (5u << 24), kUri, 0u, 0u});
    require(sm.needsDropTimestamp({kSrcB, 0u, 1000u, 0u, 0u}),
            "drop data with colliding timestamp 1000 needs replacement");
    require(!sm.onDrop({kSrcB, 0u, 1000u, 0u, 0u}).has_value(),
            "onDrop at colliding timestamp 1000 without unique replacement is rejected");
    require(!sm.onDrop({kSrcB, 0u, 1000u, 0u, 0u}, 1000u).has_value(),
            "onDrop with colliding replacement timestamp 1000 is rejected");

    const auto dropB = sm.onDrop({kSrcB, 0u, 1000u, 0u, 0u}, 1001u);
    require(dropB.has_value(), "onDrop succeeds with unique replacement timestamp 1001");
    require(dropB->propertyAtom == 201u, "drop B uses next free slot");
    require(dropB->timestamp == 1001u, "drop B adopts unique replacement timestamp 1001");
    require(!sm.matchesSelectionNotify(0u, 1000u),
            "drop A delayed property==0 time==1000 rejection does not abort drop B");
    require(sm.resolveStaleDropProperty(0u, 1000u),
            "drop A delayed property==0 time==1000 resolves quarantined slot A");
    require(!sm.hasQuarantinedTimestamp(1000u), "slot A timestamp quarantine cleared");
    require(sm.matchesSelectionNotify(201u, 1001u), "drop B reply at 1001 still matches");
    require(sm.onSelectionComplete(true).has_value(), "drop B completes cleanly");

    sm.onEnter({kSrcA, (5u << 24), kUri, 0u, 0u});
    const auto dropIncr = sm.onDrop({kSrcA, 0u, 1000u, 0u, 0u});
    require(dropIncr.has_value(), "INCR drop A starts at timestamp 1000");
    require(sm.onLeave(kSrcA), "cancel INCR drop A");
    require(sm.quarantineDropIfIncr(dropIncr->propertyAtom, 1000u, true),
            "promote cancelled drop A to INCR quarantine");
    require(sm.isDropPropertyIncrQuarantined(dropIncr->propertyAtom),
            "slot promoted to INCR quarantine");
    require(sm.hasQuarantinedTimestamp(1000u),
            "INCR-quarantined drop A retains timestamp 1000 quarantine");
    require(sm.needsDropTimestamp(1000u),
            "needsDropTimestamp(1000) stays true across INCR promotion");

    sm.onEnter({kSrcB, (5u << 24), kUri, 0u, 0u});
    require(sm.needsDropTimestamp({kSrcB, 0u, 1000u, 0u, 0u}),
            "drop B at 1000 detects collision with INCR-quarantined drop A");
    require(!sm.onDrop({kSrcB, 0u, 1000u, 0u, 0u}).has_value(),
            "onDrop at 1000 without unique replacement fails while INCR A is quarantined");
    const auto dropB2 = sm.onDrop({kSrcB, 0u, 1000u, 0u, 0u}, 1002u);
    require(dropB2.has_value(), "onDrop succeeds with unique replacement 1002 during INCR quarantine");
    require(dropB2->timestamp == 1002u, "drop B2 uses replacement timestamp 1002");
    require(sm.onSelectionComplete(true).has_value(), "drop B2 completes cleanly");

    require(!sm.resolveDropIncrTerminator(dropIncr->propertyAtom, 0u, true),
            "actualType==0 does not clear INCR timestamp quarantine");
    require(sm.hasQuarantinedTimestamp(1000u),
            "timestamp 1000 remains quarantined before genuine INCR termination");
    require(sm.resolveDropIncrTerminator(dropIncr->propertyAtom, kUri, true),
            "genuine INCR terminator releases drop A slot");
    require(!sm.hasQuarantinedTimestamp(1000u),
            "timestamp 1000 quarantine cleared after INCR termination");
    require(!sm.needsDropTimestamp(1000u),
            "needsDropTimestamp(1000) returns false after INCR termination");
    sm.onEnter({kSrcB, (5u << 24), kUri, 0u, 0u});
    const auto reused = sm.onDrop({kSrcB, 0u, 1000u, 0u, 0u});
    require(reused.has_value(), "timestamp 1000 usable again after INCR termination");
    require(reused->timestamp == 1000u, "reused drop keeps timestamp 1000");
    require(sm.onSelectionComplete(true).has_value(), "reused drop completes cleanly");
}

void xdndEnterSupersedesPendingDrop() {
    constexpr std::uint32_t kSrcA = 0x3601u;
    constexpr std::uint32_t kSrcB = 0x3602u;
    constexpr std::uint32_t kSrcC = 0x3603u;
    constexpr std::uint32_t kUri = 42u;
    constexpr std::uint32_t kCopy = 99u;
    constexpr std::array<std::uint32_t, 8> kProps{200u, 201u, 202u, 203u, 204u, 205u, 206u, 207u};
    detail::XdndStateMachine sm({kUri, kCopy, kProps});

    const auto enterA0 = sm.onEnter({kSrcA, (5u << 24), kUri, 0u, 0u});
    require(!enterA0.supersededFinished.has_value(), "idle enter produces no superseded finish");
    const auto enterB0 = sm.onEnter({kSrcB, (5u << 24), kUri, 0u, 0u});
    require(!enterB0.supersededFinished.has_value(),
            "superseding entered session without pending drop produces no finish");

    sm.onEnter({kSrcA, (5u << 24), kUri, 0u, 0u});
    const auto dropA = sm.onDrop({kSrcA, 0u, 1000u, 0u, 0u});
    require(dropA.has_value(), "source A drop starts");
    require(dropA->propertyAtom == 200u, "source A drop uses slot 0");
    require(sm.awaitingSelection(), "source A drop awaiting selection");

    const auto enterB = sm.onEnter({kSrcB, (5u << 24), kUri, 0u, 0u});
    require(enterB.supersededFinished.has_value(),
            "onEnter superseding pending drop A returns failed XdndFinished");
    require(enterB.supersededFinished->sourceWindow == kSrcA,
            "superseded XdndFinished targets source A");
    require(!enterB.supersededFinished->accepted,
            "superseded XdndFinished reports rejected");
    require(enterB.supersededFinished->action == 0u,
            "superseded XdndFinished reports zero action");
    require(sm.isDropPropertyQuarantined(200u),
            "superseded drop A property slot is quarantined");
    require(sm.hasQuarantinedTimestamp(1000u),
            "superseded drop A timestamp is quarantined");
    require(sm.active(), "source B session becomes active");
    require(sm.sourceWindow() == kSrcB, "active source updated to B");
    require(!sm.awaitingSelection(), "new session B is not awaiting selection");

    const auto dropB = sm.onDrop({kSrcB, 0u, 1001u, 0u, 0u});
    require(dropB.has_value(), "source B drop starts");
    require(dropB->propertyAtom == 201u, "source B drop skips quarantined slot 0");

    const auto enterC = sm.onEnter({kSrcC, (5u << 24) | 1u, 1u, 2u, 3u});
    require(enterC.needTypeList, "type-list enter still requests XdndTypeList");
    require(enterC.supersededFinished.has_value(),
            "type-list onEnter superseding pending drop B returns failed XdndFinished");
    require(enterC.supersededFinished->sourceWindow == kSrcB,
            "type-list superseded XdndFinished targets source B");
    require(!enterC.supersededFinished->accepted,
            "type-list superseded XdndFinished reports rejected");
    require(sm.isDropPropertyQuarantined(201u),
            "superseded drop B property slot is quarantined");

    const std::array<std::uint32_t, 1> types{kUri};
    require(sm.setTypeList(types), "source C type list accepted");
    const auto dropC = sm.onDrop({kSrcC, 0u, 1002u, 0u, 0u});
    require(dropC.has_value(), "source C drop starts");
    const auto enterZero = sm.onEnter({0u, (5u << 24), 0u, 0u, 0u});
    require(enterZero.supersededFinished.has_value(),
            "zero-source onEnter superseding pending drop C still returns failed XdndFinished");
    require(enterZero.supersededFinished->sourceWindow == kSrcC,
            "zero-source superseded XdndFinished targets source C");
    require(!enterZero.supersededFinished->accepted,
            "zero-source superseded XdndFinished reports rejected");
    require(sm.isDropPropertyQuarantined(dropC->propertyAtom),
            "superseded drop C property slot is quarantined");
    require(!sm.active(), "zero-source onEnter leaves machine idle");
}

void xdndActiveIncrDuplicateDropAndNotify() {
    constexpr std::uint32_t kSrcA = 0x3701u;
    constexpr std::uint32_t kUri = 42u;
    constexpr std::uint32_t kCopy = 99u;
    constexpr std::array<std::uint32_t, 8> kProps{200u, 201u, 202u, 203u, 204u, 205u, 206u, 207u};
    detail::XdndStateMachine sm({kUri, kCopy, kProps});

    sm.onEnter({kSrcA, (5u << 24), kUri, 0u, 0u});
    const auto drop1 = sm.onDrop({kSrcA, 0u, 1000u, 0u, 0u});
    require(drop1.has_value(), "initial drop starts");
    require(drop1->propertyAtom == 200u, "initial drop uses slot 0");
    require(!sm.isActiveIncr(), "activeIncr starts false");
    require(!sm.needsDropTimestamp({kSrcA, 0u, 0u, 0u, 0u}),
            "duplicate drop does not request timestamp while awaiting selection");
    require(!sm.onDrop({kSrcA, 0u, 1001u, 0u, 0u}).has_value(),
            "duplicate onDrop while awaitingSelection returns nullopt");
    require(sm.pendingDropProperty() == 200u, "duplicate onDrop preserves pending property");
    require(sm.pendingDropTimestamp() == 1000u, "duplicate onDrop preserves pending timestamp");
    require(!sm.isDropPropertyQuarantined(200u), "duplicate onDrop does not quarantine active slot");
    require(sm.matchesSelectionNotify(200u, 1000u),
            "initial SelectionNotify matches before beginActiveIncr");

    sm.beginActiveIncr();
    require(sm.isActiveIncr(), "beginActiveIncr marks active INCR");
    require(!sm.onDrop({kSrcA, 0u, 1002u, 0u, 0u}).has_value(),
            "duplicate onDrop during active INCR returns nullopt");
    require(sm.active(), "duplicate onDrop preserves active state");
    require(sm.awaitingSelection(), "duplicate onDrop preserves awaitingSelection");
    require(sm.isActiveIncr(), "duplicate onDrop preserves activeIncr");
    require(sm.pendingDropProperty() == 200u, "duplicate onDrop preserves INCR property");
    require(!sm.isDropPropertyQuarantined(200u),
            "duplicate onDrop during active INCR does not leak or quarantine slot");
    require(!sm.matchesSelectionNotify(200u, 1000u),
            "duplicate SelectionNotify after beginActiveIncr returns false");
    require(!sm.matchesSelectionNotify(0u, 1000u),
            "property==0 SelectionNotify after beginActiveIncr returns false");
    require(!sm.shouldDeleteStaleDropProperty(200u),
            "shouldDeleteStaleDropProperty returns false for active INCR property");
    require(sm.matchesDropProperty(200u),
            "matchesDropProperty remains true for active INCR chunks");

    const auto fin = sm.onSelectionComplete(true);
    require(fin.has_value(), "active INCR drop returns finished reply");
    require(fin->accepted, "active INCR drop reports accepted");
    require(fin->sourceWindow == kSrcA, "active INCR drop targets source A");
    require(!sm.isActiveIncr(), "onSelectionComplete clears activeIncr");
    require(!sm.awaitingSelection(), "onSelectionComplete clears awaitingSelection");
    require(!sm.isDropPropertyQuarantined(200u), "completed INCR slot is not quarantined");

    sm.onEnter({kSrcA, (5u << 24), kUri, 0u, 0u});
    const auto drop2 = sm.onDrop({kSrcA, 0u, 1005u, 0u, 0u});
    require(drop2.has_value(), "next drop starts cleanly");
    require(drop2->propertyAtom == 201u,
            "next drop advances normally to slot 1 without leaked slots");
    require(sm.onSelectionComplete(true).has_value(), "second drop finishes");
}

void xdndActiveIncrCancelQuarantinesSlot() {
    constexpr std::uint32_t kSrcA = 0x3801u;
    constexpr std::uint32_t kSrcB = 0x3802u;
    constexpr std::uint32_t kUri = 42u;
    constexpr std::uint32_t kCopy = 99u;
    constexpr std::array<std::uint32_t, 8> kProps{200u, 201u, 202u, 203u, 204u, 205u, 206u, 207u};
    detail::XdndStateMachine sm({kUri, kCopy, kProps});

    sm.onEnter({kSrcA, (5u << 24), kUri, 0u, 0u});
    const auto leaveDrop = sm.onDrop({kSrcA, 0u, 2000u, 0u, 0u});
    require(leaveDrop.has_value(), "active INCR drop starts");
    require(leaveDrop->propertyAtom == 200u, "active INCR drop starts on slot 0");
    sm.beginActiveIncr();
    require(sm.onLeave(kSrcA), "onLeave cancels active INCR drop");
    require(!sm.active(), "onLeave clears active");
    require(!sm.awaitingSelection(), "onLeave clears awaitingSelection");
    require(!sm.isActiveIncr(), "onLeave clears activeIncr");
    require(sm.isDropPropertyQuarantined(200u), "onLeave quarantines active INCR slot");
    require(sm.isDropPropertyIncrQuarantined(200u),
            "onLeave marks active INCR slot with incrQuarantined=true");
    require(sm.hasQuarantinedTimestamp(2000u), "onLeave preserves INCR drop timestamp");
    require(!sm.resolveStaleDropProperty(200u, 2000u),
            "SelectionNotify cannot release INCR-quarantined slot cancelled by onLeave");
    require(!sm.resolveDropIncrTerminator(200u, 0u, true),
            "actualType==0 does not release INCR slot cancelled by onLeave");
    require(sm.resolveDropIncrTerminator(200u, kUri, true),
            "genuine INCR terminator releases slot cancelled by onLeave");
    require(!sm.isDropPropertyQuarantined(200u), "terminator clears quarantine for onLeave slot");
    require(!sm.hasQuarantinedTimestamp(2000u), "terminator clears timestamp for onLeave slot");

    sm.onEnter({kSrcA, (5u << 24), kUri, 0u, 0u});
    const auto enterDrop = sm.onDrop({kSrcA, 0u, 3000u, 0u, 0u});
    require(enterDrop.has_value(), "second active INCR drop starts");
    require(enterDrop->propertyAtom == 201u, "second active INCR drop starts on slot 1");
    sm.beginActiveIncr();
    const auto enterB = sm.onEnter({kSrcB, (5u << 24), kUri, 0u, 0u});
    require(enterB.supersededFinished.has_value(),
            "onEnter superseding active INCR drop returns finished reply");
    require(!enterB.supersededFinished->accepted,
            "onEnter superseding active INCR drop reports rejected");
    require(enterB.supersededFinished->sourceWindow == kSrcA,
            "onEnter superseding active INCR drop targets source A");
    require(!sm.isActiveIncr(), "onEnter clears activeIncr");
    require(!sm.awaitingSelection(), "onEnter clears awaitingSelection");
    require(sm.sourceWindow() == kSrcB, "onEnter updates active source to B");
    require(sm.isDropPropertyQuarantined(201u), "onEnter quarantines superseded active INCR slot");
    require(sm.isDropPropertyIncrQuarantined(201u),
            "onEnter marks superseded active INCR slot with incrQuarantined=true");
    require(sm.hasQuarantinedTimestamp(3000u), "onEnter preserves INCR drop timestamp");
    require(!sm.resolveStaleDropProperty(201u, 3000u),
            "SelectionNotify cannot release INCR-quarantined slot superseded by onEnter");
    require(sm.resolveDropIncrTerminator(201u, kUri, true),
            "genuine INCR terminator releases slot superseded by onEnter");
    require(!sm.isDropPropertyQuarantined(201u), "terminator clears quarantine for onEnter slot");
    require(!sm.hasQuarantinedTimestamp(3000u), "terminator clears timestamp for onEnter slot");
}

void xdndShouldDeleteStaleDropProperty() {
    constexpr std::uint32_t kSrcA = 0x3101u;
    constexpr std::uint32_t kSrcB = 0x3102u;
    constexpr std::uint32_t kUri = 42u;
    constexpr std::uint32_t kCopy = 99u;
    constexpr std::array<std::uint32_t, 8> kProps{200u, 201u, 202u, 203u, 204u, 205u, 206u, 207u};
    detail::XdndStateMachine sm({kUri, kCopy, kProps});

    require(!sm.shouldDeleteStaleDropProperty(0u), "zero property is never deleted");
    require(!sm.shouldDeleteStaleDropProperty(999u), "non-drop property is never deleted");
    require(sm.shouldDeleteStaleDropProperty(200u), "idle drop slot can be deleted");

    for (std::uint32_t i = 0; i < 8; ++i) {
        sm.onEnter({kSrcA, (5u << 24), kUri, 0u, 0u});
        (void)sm.onDrop({kSrcA, 0u, 1000u + i, 0u, 0u});
        require(sm.onSelectionComplete(true).has_value(), "prior drop completes before wrap");
    }

    sm.onEnter({kSrcB, (5u << 24), kUri, 0u, 0u});
    const auto wrapped = sm.onDrop({kSrcB, 0u, 2000u, 0u, 0u});
    require(wrapped.has_value(), "9th drop yields action");
    require(wrapped->propertyAtom == 200u, "9th drop wraps onto slot 0");
    require(!sm.matchesSelectionNotify(200u, 1000u), "stale timestamp on wrapped slot rejected");
    require(!sm.shouldDeleteStaleDropProperty(200u),
            "active drop property is protected from stale-notification deletion");
    require(sm.shouldDeleteStaleDropProperty(201u),
            "inactive drop slot is deleted on stale notification");
    require(!sm.shouldDeleteStaleDropProperty(999u), "unrelated property not deleted");

    require(sm.onLeave(kSrcB), "cancelling active drop quarantines slot 0");
    require(!sm.shouldDeleteStaleDropProperty(200u),
            "quarantined drop slot is protected from unconditional deletion");
    require(sm.resolveStaleDropProperty(200u, 2000u), "exact stale notify frees slot 0");
    require(sm.shouldDeleteStaleDropProperty(200u),
            "released drop slot can be deleted on subsequent stale notify");
}

void clipPropertyPoolTrackingAndCap() {
    detail::ClipPropertyPool pool;
    for (std::uint32_t i = 0; i < 8u; ++i) pool.addSlot(100u + i);
    require(pool.size() == 8u, "initial 8 clipboard slots seeded");
    require(pool.contains(100u), "seeded slot tracked");
    require(!pool.contains(0u), "zero atom not tracked");

    std::size_t internCalls = 0;
    auto intern = [&](std::size_t index) -> std::uint32_t {
        ++internCalls;
        return 100u + std::uint32_t(index);
    };

    const auto s0 = pool.acquire(intern);
    require(s0 == 100u, "first acquire returns slot 0");
    require(pool.isActive(s0), "acquired slot is active");
    require(!pool.resolveStale(s0), "active slot is never freed by resolveStale");
    pool.markFree(s0);
    require(!pool.isActive(s0), "markFree clears active state");
    require(pool.acquire(intern) == 100u, "freed slot reused cleanly");

    pool.markUnresolved(s0);
    require(pool.isUnresolved(s0), "timed-out slot marked unresolved");
    const auto s1 = pool.acquire(intern);
    require(s1 == 101u, "unresolved slot 0 skipped");
    pool.markUnresolved(s1);

    for (std::size_t i = 2; i < 8u; ++i) {
        const auto slot = pool.acquire(intern);
        require(slot == 100u + std::uint32_t(i), "remaining initial slots acquired without collision");
        pool.markUnresolved(slot);
    }
    require(internCalls == 0u, "no lazy interning while initial slots remain");

    const auto grown = pool.acquire(intern);
    require(grown == 108u, "9th unresolved request lazily interns slot 8");
    require(pool.size() == 9u, "pool grew lazily to 9");
    require(internCalls == 1u, "lazy intern callback invoked once");
    pool.markUnresolved(grown);

    for (std::size_t i = 9; i < detail::ClipPropertyPool::kMaxSlots; ++i) {
        const auto slot = pool.acquire(intern);
        require(slot == 100u + std::uint32_t(i), "pool grows up to 64 slots");
        pool.markUnresolved(slot);
    }
    require(pool.size() == detail::ClipPropertyPool::kMaxSlots, "pool capped at 64 slots");
    const std::size_t callsBeforeCap = internCalls;
    require(pool.acquire(intern) == 0u, "returns 0 when all 64 slots are unresolved");
    require(internCalls == callsBeforeCap, "no intern attempt beyond 64-slot cap");

    require(pool.resolveStale(s0), "late notify frees previously unresolved slot");
    require(!pool.isUnresolved(s0), "slot no longer unresolved after late notify");
    require(pool.acquire(intern) == s0, "freed slot becomes acquirable again");
}

void clipPropertyPoolTimestampAndIncrQuarantine() {
    detail::ClipPropertyPool pool;
    for (std::uint32_t i = 0; i < 4u; ++i) pool.addSlot(200u + i);
    auto intern = [](std::size_t index) -> std::uint32_t { return 200u + std::uint32_t(index); };

    const auto slotA = pool.acquire(intern, 1001u, 50u);
    require(slotA == 200u, "slot A acquired");
    pool.markUnresolved(slotA);
    require(pool.hasReqTime(1001u), "unresolved slot A retains reqTimeA");

    const auto slotB = pool.acquire(intern, 1002u, 50u);
    require(slotB == 201u, "slot B skips unresolved slot A");
    require(!pool.matchesActive(slotB, 0u, 1001u, 50u),
            "late property==0 rejection for reqTimeA does not match active slot B");
    require(pool.matchesActive(slotB, 0u, 1002u, 50u),
            "property==0 rejection for reqTimeB matches active slot B");
    require(!pool.resolveStale(0u, 1002u, 50u), "resolveStale never frees active slot B");
    require(!pool.resolveStale(0u, 1001u, 51u), "wrong target does not resolve slot A");
    require(pool.resolveStale(0u, 1001u, 50u), "late property==0 with reqTimeA frees slot A");
    require(!pool.isUnresolved(slotA), "slot A freed");
    require(!pool.hasReqTime(1001u), "slot A reqTime cleared");
    require(pool.isActive(slotB), "active slot B remains untouched");

    pool.markIncrQuarantined(slotB);
    require(pool.isUnresolved(slotB), "quarantined INCR slot reports unresolved");
    require(pool.isIncrQuarantined(slotB), "quarantined INCR slot flagged");
    require(!pool.isActive(slotB), "quarantined INCR slot no longer active");
    require(!pool.resolveStale(slotB, 1002u, 50u),
            "stale SelectionNotify does not free quarantined INCR slot");
    require(!pool.resolveStale(0u, 1002u, 50u),
            "property==0 SelectionNotify does not free quarantined INCR slot");

    const auto reusedA = pool.acquire(intern, 1003u, 50u);
    require(reusedA == slotA, "freed slot A reused first");
    const auto slotC = pool.acquire(intern, 1004u, 50u);
    require(slotC == 202u, "quarantined INCR slot B skipped on acquire");
    pool.markFree(reusedA);
    pool.markFree(slotC);

    require(pool.resolveIncrQuarantined(slotB), "explicit 0-byte resolution frees quarantined INCR slot");
    require(!pool.isUnresolved(slotB), "slot B no longer unresolved");
    require(!pool.isIncrQuarantined(slotB), "slot B no longer quarantined");
    pool.markUnresolved(200u);
    pool.markUnresolved(202u);
    pool.markUnresolved(203u);
    require(pool.acquire(intern, 1005u, 50u) == slotB, "resolved INCR slot B becomes reusable");
}

void clipPropertyPoolLateIncrAnnouncement() {
    detail::ClipPropertyPool pool;
    pool.addSlot(300u);
    pool.addSlot(301u);
    auto intern = [](std::size_t index) -> std::uint32_t { return 300u + std::uint32_t(index); };

    const auto slotA = pool.acquire(intern, 2001u, 50u);
    require(slotA == 300u, "slot A acquired");
    pool.markUnresolved(slotA);
    require(pool.isUnresolved(slotA), "timed-out slot A marked unresolved");
    require(!pool.isIncrQuarantined(slotA), "unresolved slot A not quarantined yet");

    require(!pool.quarantineIfUnresolvedIncr(slotA, false),
            "non-INCR property does not quarantine unresolved slot");
    require(!pool.isIncrQuarantined(slotA), "slot A remains non-quarantined after non-INCR check");

    require(pool.quarantineIfUnresolvedIncr(slotA, true),
            "late INCR announcement quarantines unresolved slot");
    require(pool.isUnresolved(slotA), "late INCR slot remains unresolved");
    require(pool.isIncrQuarantined(slotA), "late INCR slot marked quarantined");
    require(!pool.quarantineIfUnresolvedIncr(slotA, true),
            "already-quarantined INCR slot is not re-quarantined");

    require(!pool.resolveStale(slotA, 2001u, 50u),
            "resolveStale keeps late-INCR slot quarantined");
    require(!pool.resolveStale(0u, 2001u, 50u),
            "property==0 resolveStale keeps late-INCR slot quarantined");
    const auto slotB = pool.acquire(intern, 2002u, 50u);
    require(slotB == 301u, "acquire skips late-INCR quarantined slot A");

    require(!pool.resolveIncrTerminator(slotA, 0u, true),
            "actualType==0 never frees quarantined INCR slot");
    require(!pool.resolveIncrTerminator(slotA, 50u, false),
            "non-empty chunk never frees quarantined INCR slot");
    require(pool.isIncrQuarantined(slotA), "slot A remains quarantined before genuine terminator");

    require(pool.resolveIncrTerminator(slotA, 50u, true),
            "actualType!=0 empty terminator frees quarantined INCR slot");
    require(!pool.isIncrQuarantined(slotA), "slot A quarantine cleared");
    require(!pool.isUnresolved(slotA), "slot A no longer unresolved");
    require(pool.acquire(intern, 2003u, 50u) == slotA, "slot A reusable after genuine terminator");
}

void clipPropertyPoolExactStaleCorrelation() {
    detail::ClipPropertyPool pool;
    pool.addSlot(300u);
    auto intern = [](std::size_t index) -> std::uint32_t { return 300u + std::uint32_t(index); };

    const auto slotA = pool.acquire(intern, 2001u, 50u);
    require(slotA == 300u, "slot 300 acquired with (2001, 50)");
    pool.markUnresolved(slotA);

    require(!pool.matchesUnresolvedNotify(300u, 1999u, 51u),
            "nonzero property rejects mismatched time and target");
    require(!pool.matchesUnresolvedNotify(300u, 1999u, 50u),
            "nonzero property rejects mismatched time");
    require(!pool.matchesUnresolvedNotify(300u, 2001u, 51u),
            "nonzero property rejects mismatched target");
    require(!pool.resolveStale(300u, 1999u, 51u),
            "resolveStale rejects mismatched time and target on nonzero property");
    require(!pool.resolveStale(300u, 1999u, 50u),
            "resolveStale rejects mismatched time on nonzero property");
    require(!pool.resolveStale(300u, 2001u, 51u),
            "resolveStale rejects mismatched target on nonzero property");
    require(pool.isUnresolved(300u), "slot 300 stays unresolved after mismatched replies");

    require(pool.matchesUnresolvedNotify(300u, 2001u, 50u),
            "exact (atom, reqTime, target) matches unresolved slot 300");
    require(pool.resolveStale(300u, 2001u, 50u),
            "exact (atom, reqTime, target) resolves slot 300");
    require(!pool.isUnresolved(300u), "slot 300 cleared after exact resolveStale");
    require(pool.acquire(intern, 2002u, 50u) == 300u, "slot 300 reusable after exact resolve");
}

void latin1Utf8Conversion() {
    require(detail::latin1ToUtf8("").empty(), "empty latin1 to utf8");
    const auto emptyLatin = detail::utf8ToLatin1("");
    require(emptyLatin.has_value(), "empty utf8 to latin1 succeeds");
    require(emptyLatin->empty(), "empty utf8 to latin1 is empty");

    require(detail::latin1ToUtf8("Hello 123!") == "Hello 123!", "ascii latin1 to utf8");
    const auto asciiLatin = detail::utf8ToLatin1("Hello 123!");
    require(asciiLatin.has_value(), "ascii utf8 to latin1 succeeds");
    require(*asciiLatin == "Hello 123!", "ascii utf8 round-trips");

    const std::string utf8Cafe = "caf\xC3\xA9";
    const std::string latin1Cafe = "caf\xE9";
    const auto toLatin = detail::utf8ToLatin1(utf8Cafe);
    require(toLatin.has_value(), "cafe utf8 converts to latin1");
    require(*toLatin == latin1Cafe, "cafe utf8 exact latin1 bytes");
    require(detail::latin1ToUtf8(latin1Cafe) == utf8Cafe, "cafe latin1 converts to utf8");

    const std::string utf8Bounds = "\xC2\x80\xC2\xBF\xC3\x80\xC3\xBF";
    const std::string latin1Bounds = "\x80\xBF\xC0\xFF";
    const auto boundsLatin = detail::utf8ToLatin1(utf8Bounds);
    require(boundsLatin.has_value(), "latin1 boundary codepoints convert");
    require(*boundsLatin == latin1Bounds, "latin1 boundary bytes match");
    require(detail::latin1ToUtf8(latin1Bounds) == utf8Bounds, "latin1 boundary round-trip");

    require(!detail::utf8ToLatin1("\xC4\x80").has_value(), "U+0100 rejected by utf8ToLatin1");
    require(!detail::utf8ToLatin1("\xE2\x98\x83").has_value(), "U+2603 snowman rejected");
    require(!detail::utf8ToLatin1("\xF0\x9F\x98\x80").has_value(), "emoji rejected");
    require(!detail::utf8ToLatin1("\xC0\xAF").has_value(), "overlong utf8 rejected");
    require(!detail::utf8ToLatin1("\xC3").has_value(), "truncated utf8 rejected");
    require(!detail::utf8ToLatin1("\x80").has_value(), "stray continuation byte rejected");
}

void wmClassPayload() {
    using namespace std::string_view_literals;
    require(detail::wmClassPayload("net.cyberbrand.whodis") ==
                "net.cyberbrand.whodis\0net.cyberbrand.whodis\0"sv,
            "WM_CLASS uses the app ID for both instance and class");
    require(detail::wmClassPayload("") == "nuski\0nuski\0"sv, "WM_CLASS empty app ID fallback");
    require(detail::wmClassPayload("\0\0"sv) == "nuski\0nuski\0"sv, "WM_CLASS NUL-only fallback");
    require(detail::wmClassPayload("a\0b\0c"sv) == "abc\0abc\0"sv, "WM_CLASS strips embedded NULs");
    require(detail::wmClassPayload("a\tb\nc\x7f\xc2\x85") == "abc\0abc\0"sv,
            "WM_CLASS excludes Latin-1 control characters");
    require(detail::wmClassPayload("\t\n\x7f") == "nuski\0nuski\0"sv, "WM_CLASS control-only fallback");
    require(detail::wmClassPayload("caf\xC3\xA9") == "caf\xE9\0caf\xE9\0"sv,
            "WM_CLASS encodes Latin-1");
    require(detail::wmClassPayload("a\t\xF0\x9F\x98\x80.b\x7F") == "a.b\0a.b\0"sv,
            "WM_CLASS retains only printable ASCII when Latin-1 conversion fails");
    require(detail::wmClassPayload("\xE2\x98\x83") == "nuski\0nuski\0"sv,
            "WM_CLASS falls back when no printable ASCII remains");
}

void xdndLeaveSourceChecked() {
    constexpr std::uint32_t kSrcA = 0x4001u;
    constexpr std::uint32_t kSrcB = 0x4002u;
    constexpr std::uint32_t kUri = 42u;
    constexpr std::uint32_t kCopy = 99u;
    constexpr std::array<std::uint32_t, 8> kProps{200u, 201u, 202u, 203u, 204u, 205u, 206u, 207u};
    detail::XdndStateMachine sm({kUri, kCopy, kProps});

    require(!sm.onLeave(kSrcA), "leave while idle returns false");
    sm.onEnter({kSrcB, (5u << 24), kUri, 0u, 0u});
    const auto dropB = sm.onDrop({kSrcB, 0u, 500u, 0u, 0u});
    require(dropB.has_value(), "drop B yields action");
    require(dropB->convertSelection, "drop B active");
    require(!sm.onLeave(kSrcA), "mismatched source leave returns false");
    require(!sm.onLeave(0u), "zero source leave returns false");
    require(sm.active(), "mismatched leave preserves active state");
    require(sm.awaitingSelection(), "mismatched leave preserves awaiting selection");
    require(sm.sourceWindow() == kSrcB, "mismatched leave preserves source B");
    require(sm.matchesDropProperty(dropB->propertyAtom), "drop B property remains valid");
    require(sm.onLeave(kSrcB), "matching source leave returns true");
    require(!sm.active(), "matching leave resets active state");
    require(!sm.onLeave(kSrcB), "duplicate leave returns false");
}

void outgoingIncrChunking() {
    detail::OutgoingIncrManager mgr;
    require(mgr.begin(10u, 20u, 30u, "0123456789", 4u, 1000), "begin outgoing INCR");
    require(mgr.activeCount() == 1u, "one active outgoing transfer");

    const auto c1 = mgr.nextChunk(10u, 20u, 1100);
    require(c1.has_value() && c1->data == "0123" && !c1->finished, "chunk 1");
    require(c1->target == 30u, "chunk target preserved");

    const auto c2 = mgr.nextChunk(10u, 20u, 1200);
    require(c2.has_value() && c2->data == "4567" && !c2->finished, "chunk 2");

    const auto c3 = mgr.nextChunk(10u, 20u, 1300);
    require(c3.has_value() && c3->data == "89" && !c3->finished, "chunk 3");

    const auto term = mgr.nextChunk(10u, 20u, 1400);
    require(term.has_value() && term->data.empty() && term->finished, "empty terminator finishes");
    require(mgr.activeCount() == 0u, "transfer removed after terminator");
    require(!mgr.nextChunk(10u, 20u, 1500).has_value(), "no extra chunks after finish");
}

void outgoingIncrCapsAndExpiry() {
    detail::OutgoingIncrManager mgr;
    const std::string oversized(detail::kMaxTransferBytes + 1u, 'x');
    require(!mgr.begin(1u, 1u, 30u, oversized, 4096u, 0), "reject >4 MiB outgoing payload");
    require(!mgr.begin(1u, 1u, 30u, "", 4096u, 0), "reject empty outgoing payload");

    for (std::uint32_t i = 1; i <= 8; ++i) {
        require(mgr.begin(i, 100u, 30u, "abcdefgh", 4u, 1000), "fill 8 concurrent slots");
    }
    require(mgr.activeCount() == 8u, "eight concurrent transfers");
    require(!mgr.begin(9u, 100u, 30u, "abcdefgh", 4u, 2000), "9th concurrent transfer rejected");
    require(mgr.begin(1u, 100u, 30u, "replaced", 4u, 2000), "re-keying existing slot replaces");

    const auto keepAlive = mgr.nextChunk(1u, 100u, 5500);
    require(keepAlive.has_value() && keepAlive->data == "repl", "activity before 5s refreshes ttl");

    const auto expired1 = mgr.expire(6000);
    require(expired1.size() == 7u, "seven stale requestors reported for unsubscribe");
    require(mgr.activeCount() == 1u, "stale 5s transfers expired while active kept");
    require(mgr.begin(9u, 100u, 30u, "abcdefgh", 4u, 6000), "slot available after expiry");

    const auto expired2 = mgr.expire(10500);
    require(expired2.size() == 1u, "one refreshed requestor expired after 5s idle");
    require(expired2[0] == 1u, "refreshed requestor reported for unsubscribe");
    require(!mgr.nextChunk(1u, 100u, 10500).has_value(), "expired transfer no longer yields chunks");
}

void outgoingIncrNeverSilentlyDropsExpiry() {
    detail::OutgoingIncrManager mgr;
    require(mgr.begin(10u, 20u, 30u, "abcd", 4u, 1000), "begin requestor 10");
    require(mgr.begin(11u, 21u, 30u, "efgh", 4u, 4000), "begin requestor 11");

    require(mgr.begin(12u, 22u, 30u, "ijkl", 4u, 6500), "begin does not silently expire requestor 10");
    require(mgr.requestorActiveCount(10u) == 1u, "expired requestor 10 retained until explicit expire");

    const auto chunk11 = mgr.nextChunk(11u, 21u, 6500);
    require(chunk11.has_value(), "nextChunk serves active requestor 11");
    require(chunk11->data == "efgh", "nextChunk payload intact");
    require(mgr.requestorActiveCount(10u) == 1u, "nextChunk does not silently expire requestor 10");

    const auto expired = mgr.expire(6500);
    require(expired.size() == 1u, "explicit expire reports expired requestor");
    require(expired[0] == 10u, "expired requestor 10 unsubscribe notification preserved");
    require(mgr.requestorActiveCount(10u) == 0u, "requestor 10 cleared after explicit expire");
    require(mgr.requestorActiveCount(11u) == 1u, "active requestor 11 preserved");
    require(mgr.requestorActiveCount(12u) == 1u, "active requestor 12 preserved");
}

void outgoingIncrCancelAndUnsubscribe() {
    detail::OutgoingIncrManager mgr;
    require(!mgr.cancel(10u, 20u), "cancel on empty manager returns false");
    require(mgr.begin(10u, 20u, 30u, "abcdefgh", 4u, 1000), "begin requestor 10 prop 20");
    require(mgr.begin(10u, 21u, 30u, "ijkl", 4u, 1000), "begin requestor 10 prop 21");
    require(mgr.begin(11u, 20u, 30u, "mnop", 4u, 1000), "begin requestor 11 prop 20");

    require(!mgr.cancel(10u, 99u), "cancel unknown property returns false");
    require(!mgr.cancel(99u, 20u), "cancel unknown requestor returns false");
    require(mgr.requestorActiveCount(10u) == 2u, "requestor 10 count unchanged after miss");

    const auto c1 = mgr.nextChunk(10u, 20u, 1100);
    require(c1.has_value() && c1->data == "abcd", "first chunk served before cancel");

    require(!mgr.cancel(10u, 20u),
            "cancelling 1 of 2 transfers on requestor 10 keeps requestor subscribed");
    require(mgr.requestorActiveCount(10u) == 1u, "requestor 10 count decremented to 1");
    require(mgr.activeCount() == 2u, "two transfers remain active");
    require(!mgr.nextChunk(10u, 20u, 1200).has_value(),
            "cancelled transfer cannot wake up on subsequent PropertyDelete");
    require(!mgr.cancel(10u, 20u), "duplicate cancel on retired transfer returns false");

    const auto c2 = mgr.nextChunk(10u, 21u, 1300);
    require(c2.has_value() && c2->data == "ijkl", "sibling transfer on requestor 10 unaffected");

    require(mgr.cancel(10u, 21u),
            "cancelling last transfer on requestor 10 requests unsubscribe");
    require(mgr.requestorActiveCount(10u) == 0u, "requestor 10 active count dropped to 0");
    require(!mgr.nextChunk(10u, 21u, 1400).has_value(), "second cancelled transfer retired");
    require(!mgr.cancel(10u, 21u), "re-cancelling requestor 10 returns false");
    require(mgr.requestorActiveCount(11u) == 1u, "other requestor unaffected");

    require(mgr.cancel(11u, 20u), "cancelling last remaining transfer requests unsubscribe");
    require(mgr.activeCount() == 0u, "all transfers cleared");
    require(mgr.nextExpiryDelayMs(1500) == 0, "idle expiry delay zero after cancels");
}

void applyWaitPropertyAction(detail::OutgoingIncrManager& mgr,
                             std::vector<std::pair<std::uint32_t, std::uint32_t>>& deferred,
                             std::uint32_t win, std::uint32_t selfWin, std::uint32_t rootWin,
                             std::uint32_t atom, std::uint8_t state, std::int64_t nowMs) {
    switch (detail::classifyWaitPropertyNotify(win, state, selfWin, rootWin)) {
        case detail::WaitPropertyAction::ForeignDelete:
            (void)mgr.nextChunk(win, atom, nowMs);
            return;
        case detail::WaitPropertyAction::ForeignIgnore:
            return;
        case detail::WaitPropertyAction::Defer:
        case detail::WaitPropertyAction::SelfWindow:
            deferred.emplace_back(win, atom);
            return;
    }
}

void waitPropertyNotifyDeferAndForeignIncr() {
    using Action = detail::WaitPropertyAction;
    constexpr std::uint32_t kSelf = 100u;
    constexpr std::uint32_t kRoot = 1u;
    constexpr std::uint32_t kForeign = 200u;
    constexpr std::uint32_t kProp = 300u;
    constexpr std::uint32_t kTarget = 400u;

    require(detail::classifyWaitPropertyNotify(kSelf, 0u, kSelf, kRoot) == Action::SelfWindow,
            "self window PropertyNewValue classifies as SelfWindow");
    require(detail::classifyWaitPropertyNotify(kSelf, 1u, kSelf, kRoot) == Action::SelfWindow,
            "self window PropertyDelete classifies as SelfWindow");
    require(detail::classifyWaitPropertyNotify(kRoot, 0u, kSelf, kRoot) == Action::Defer,
            "root window PropertyNewValue classifies as Defer");
    require(detail::classifyWaitPropertyNotify(kRoot, 1u, kSelf, kRoot) == Action::Defer,
            "root window PropertyDelete classifies as Defer");
    require(detail::classifyWaitPropertyNotify(kForeign, 1u, kSelf, kRoot) == Action::ForeignDelete,
            "foreign requestor PropertyDelete classifies as ForeignDelete");
    require(detail::classifyWaitPropertyNotify(kForeign, 0u, kSelf, kRoot) == Action::ForeignIgnore,
            "foreign requestor PropertyNewValue classifies as ForeignIgnore");
    require(detail::classifyWaitPropertyNotify(0u, 1u, 0u, kRoot) == Action::ForeignDelete,
            "zero window PropertyDelete is never deferred");
    require(detail::classifyWaitPropertyNotify(0u, 0u, 0u, kRoot) == Action::ForeignIgnore,
            "zero window PropertyNewValue is never deferred");

    detail::OutgoingIncrManager mgr;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> deferredEvents;

    // Foreign PropertyDelete arrives before replacement SelectionRequest during a wait.
    applyWaitPropertyAction(mgr, deferredEvents, kForeign, kSelf, kRoot, kProp, 1u, 1000);
    applyWaitPropertyAction(mgr, deferredEvents, kForeign, kSelf, kRoot, kProp, 0u, 1010);
    applyWaitPropertyAction(mgr, deferredEvents, kRoot, kSelf, kRoot, 500u, 0u, 1020);
    applyWaitPropertyAction(mgr, deferredEvents, kSelf, kSelf, kRoot, 501u, 0u, 1030);
    require(deferredEvents.size() == 2u, "only root and self PropertyNotify events deferred");

    // Replacement SelectionRequest starts a fresh INCR transfer on (kForeign, kProp).
    require(!mgr.cancel(kForeign, kProp), "no prior transfer active before replacement");
    require(mgr.begin(kForeign, kProp, kTarget, "AABBCC", 3u, 1050),
            "start replacement INCR transfer");

    // Replaying deferred events after the wait must not advance the replacement transfer.
    for (const auto& [win, atom] : deferredEvents) {
        require(!mgr.nextChunk(win, atom, 1100).has_value(),
                "deferred root/self events never advance foreign INCR transfer");
    }

    const auto c1 = mgr.nextChunk(kForeign, kProp, 1200);
    require(c1.has_value(), "first real delete yields chunk 1");
    require(!c1->finished, "chunk 1 is not finished");
    require(c1->data == "AAB", "first real delete receives chunk 1 of replacement transfer");
    const auto c2 = mgr.nextChunk(kForeign, kProp, 1250);
    require(c2.has_value(), "second real delete yields chunk 2");
    require(!c2->finished, "chunk 2 is not finished");
    require(c2->data == "BCC", "second real delete receives chunk 2");
    const auto term = mgr.nextChunk(kForeign, kProp, 1300);
    require(term.has_value(), "final delete yields terminator");
    require(term->finished, "final delete finishes transfer");
    require(term->data.empty(), "terminator payload is empty");
    require(term->unsubscribeRequestor, "final delete unsubscribes requestor");
}

static_assert(detail::x11PropertyCapacity<char>(0) == (4096 - 6) * 4);
static_assert(detail::x11PropertyCapacity<std::uint32_t>(6) == 0);
static_assert(detail::x11PropertyCapacity<std::uint32_t>(65535) == 65535 - 6);
static_assert(detail::x11PropertyCapacity<std::uint32_t>(65536) == 65536 - 7);
static_assert(detail::x11PropertyCapacity<std::uint32_t>(65537) == 65537 - 7);
static_assert(detail::x11PropertyCapacity<char>(UINT32_MAX) == UINT32_MAX);

void x11IconPublication() {
    const std::vector<std::uint32_t> icon(2 + 128 * 128);
    auto chunks = [&](std::uint32_t requestWords) {
        std::vector<std::size_t> sizes;
        std::size_t seen{};
        detail::writeX11Property<std::uint32_t>(requestWords, icon,
            [&](std::uint8_t mode, std::span<const std::uint32_t> part) {
                require(mode == (seen ? 2 : 0), "replace followed by appends");
                require(part.data() == icon.data() + seen, "preserve every icon word in order");
                sizes.push_back(part.size());
                seen += part.size();
            });
        require(seen == icon.size(), "publish the entire icon");
        return sizes;
    };
    require(chunks(65535) == std::vector<std::size_t>{16386}, "one complete icon update");
    require(chunks(8198) == std::vector<std::size_t>{8192, 8192, 2}, "split only at the request limit");
}

void localClipboardRegistryScopedByServer() {
    const auto srvA = detail::makeX11ServerKey(":0", 100u);
    const auto srvAlias = detail::makeX11ServerKey(":0.0", 100u);
    const auto srvB = detail::makeX11ServerKey(":1", 100u);
    const auto srvC = detail::makeX11ServerKey(":0", 200u);
    require(srvA == ":0#100", "server key encodes display and root");
    require(srvAlias == srvA, "display screen suffix :0.0 normalizes to :0");
    require(detail::makeX11ServerKey("localhost:10.0", 100u) ==
                detail::makeX11ServerKey("localhost:10", 100u),
            "host display screen suffix normalizes");
    require(detail::makeX11ServerKey("127.0.0.1:0.0", 100u) == "127.0.0.1:0#100",
            "dots before display colon are preserved");
    require(detail::makeX11ServerKey(":0.bad", 100u) == ":0.bad#100",
            "non-numeric suffix after dot is preserved");
    require(detail::makeX11ServerKey(":0.", 100u) == ":0.#100",
            "trailing dot without digits is preserved");
    require(srvB == ":1#100", "different display produces distinct server key");
    require(srvC == ":0#200", "different root produces distinct server key");
    require(detail::makeX11ServerKey("", 100u) == "#100", "empty display still keys on root");

    detail::LocalClipboardRegistry reg;
    reg.set(srvA, 42u, "from-display-0");
    require(reg.find(srvAlias, 42u).value_or("") == "from-display-0",
            "normalized display alias finds entry");
    require(!reg.find(srvB, 42u).has_value(),
            "same numeric window id on another display must not collide");
    require(!reg.find(srvC, 42u).has_value(),
            "same numeric window id on another root must not collide");

    reg.set(srvB, 42u, "from-display-1");
    require(reg.find(srvA, 42u).value_or("") == "from-display-0",
            "second server entry does not overwrite first");
    require(reg.find(srvB, 42u).value_or("") == "from-display-1",
            "second server entry retrievable independently");

    reg.erase(srvA, 42u);
    require(!reg.find(srvA, 42u).has_value(), "erased server entry removed");
    require(reg.find(srvB, 42u).value_or("") == "from-display-1",
            "erasing one server keeps other server intact");

    reg.set(srvA, 0u, "ignored");
    require(!reg.find(srvA, 0u).has_value(), "zero window id is never stored");

    std::shared_ptr<detail::LocalClipboardRegistry> survivor;
    {
        auto scoped = detail::LocalClipboardRegistry::shared();
        require(scoped != nullptr, "shared clipboard registry returns non-null handle");
        require(scoped == detail::LocalClipboardRegistry::shared(),
                "shared clipboard registry returns same singleton instance");
        scoped->set(srvAlias, 77u, "shared-entry");
        survivor = scoped;
    }
    require(survivor->find(srvA, 77u).value_or("") == "shared-entry",
            "held shared_ptr keeps registry usable after inner handle leaves scope");
    survivor->erase(srvA, 77u);
    require(!survivor->find(srvA, 77u).has_value(), "shared entry cleaned up");
}

void timestampOrderingAndWraparound() {
    require(!detail::isTimestampBefore(0u, 100u), "CurrentTime candidate is never before reference");
    require(!detail::isTimestampBefore(100u, 0u), "CurrentTime reference never rejects candidate");
    require(!detail::isTimestampBefore(0u, 0u), "zero vs zero is not before");
    require(!detail::isTimestampBefore(100u, 100u), "equal timestamps are not before");
    require(detail::isTimestampBefore(99u, 100u), "older timestamp is before reference");
    require(!detail::isTimestampBefore(101u, 100u), "newer timestamp is not before reference");
    require(detail::isTimestampBefore(0xFFFFFFF0u, 0x00000010u),
            "pre-wrap timestamp is before post-wrap reference");
    require(!detail::isTimestampBefore(0x00000010u, 0xFFFFFFF0u),
            "post-wrap timestamp is after pre-wrap reference");
    require(detail::isTimestampBefore(0xFFFFFFFFu, 1u), "max uint32 is before 1 across wrap");
    require(!detail::isTimestampBefore(1u, 0xFFFFFFFFu), "1 is after max uint32 across wrap");

    require(detail::isClipboardRequestTimeValid(100u, 100u, false),
            "known owner timestamp accepts equal request time");
    require(detail::isClipboardRequestTimeValid(101u, 100u, false),
            "known owner timestamp accepts newer request time");
    require(!detail::isClipboardRequestTimeValid(99u, 100u, false),
            "known owner timestamp rejects older request time");
    require(detail::isClipboardRequestTimeValid(0u, 100u, false),
            "known owner timestamp accepts CurrentTime");
    require(!detail::isClipboardRequestTimeValid(1u, 0u, true),
            "unknown owner timestamp rejects nonzero request time");
    require(!detail::isClipboardRequestTimeValid(0xFFFFFFFFu, 0u, true),
            "unknown owner timestamp rejects max nonzero request time");
    require(detail::isClipboardRequestTimeValid(0u, 0u, true),
            "unknown owner timestamp allows CurrentTime");
}

struct FakeTimestampEvent {
    std::uint32_t window;
    std::uint32_t atom;
    std::uint8_t state;
    std::uint16_t sequence;
    std::uint32_t time;
};

struct TimestampWaitOutcome {
    std::optional<std::uint32_t> acceptedTime;
    std::size_t discardedStale{0};
    std::size_t deferredOther{0};
};

TimestampWaitOutcome runTimestampWait(std::span<const FakeTimestampEvent> events,
                                      std::uint32_t selfWin,
                                      std::uint32_t timestampAtom,
                                      std::uint32_t requestSeq) {
    TimestampWaitOutcome out;
    for (const auto& ev : events) {
        const auto action = detail::classifyTimestampPropertyNotify(
            ev.window, ev.atom, ev.state, ev.sequence, selfWin, timestampAtom, requestSeq);
        if (action == detail::TimestampNotifyAction::Accept) {
            out.acceptedTime = ev.time;
            return out;
        }
        if (action == detail::TimestampNotifyAction::DiscardStale) {
            ++out.discardedStale;
        } else {
            ++out.deferredOther;
        }
    }
    return out;
}

void timestampSequenceCorrelation() {
    require(detail::isSequenceAtLeast(100u, 100u), "equal 16-bit sequence matches");
    require(detail::isSequenceAtLeast(101u, 100u), "newer 16-bit sequence matches");
    require(!detail::isSequenceAtLeast(99u, 100u), "older 16-bit sequence rejected");
    require(detail::isSequenceAtLeast(0x0002u, 0x00010002u),
            "32-bit request sequence compares against low 16 bits");
    require(!detail::isSequenceAtLeast(0x0001u, 0x00010002u),
            "earlier event before 32-bit request sequence rejected");
    require(detail::isSequenceAtLeast(0x0002u, 0x0000FFFEu),
            "post-wrap event sequence is at least pre-wrap request");
    require(!detail::isSequenceAtLeast(0xFFFEu, 0x00010002u),
            "pre-wrap stale event sequence rejected by post-wrap request");
    require(detail::isSequenceAtLeast(0x0000u, 0x0000FFFFu),
            "zero event sequence is after 0xFFFF request across wrap");
    require(!detail::isSequenceAtLeast(0xFFFFu, 0x00010000u),
            "0xFFFF event sequence is before 0x10000 request across wrap");
    require(detail::isSequenceAtLeast(0x7FFFu, 0u), "max positive signed delta accepted");
    require(!detail::isSequenceAtLeast(0x8000u, 0u), "negative half-space delta rejected");

    constexpr std::uint32_t kSelfWin = 10u;
    constexpr std::uint32_t kTsAtom = 500u;
    constexpr std::uint32_t kOtherAtom = 501u;
    // Prior interrupted timestamp probe sent at 0x0000FFFE; newer copy sends at 0x00010002.
    constexpr std::uint32_t kNewRequestSeq = 0x00010002u;
    const std::array<FakeTimestampEvent, 4> events{{
        {kSelfWin, kTsAtom, 0u, 0xFFFEu, 1000u},
        {kSelfWin, kOtherAtom, 0u, 0xFFFFu, 1500u},
        {kSelfWin, kTsAtom, 1u, 0x0002u, 1800u},
        {kSelfWin, kTsAtom, 0u, 0x0002u, 2000u},
    }};
    const auto res = runTimestampWait(events, kSelfWin, kTsAtom, kNewRequestSeq);
    require(res.acceptedTime.value_or(0u) == 2000u,
            "new copy request rejects stale interrupted timestamp and accepts new sequence");
    require(res.discardedStale == 2u,
            "stale earlier-sequence and delete timestamp notifications are discarded, not deferred");
    require(res.deferredOther == 1u, "unrelated property notification stays routed to wait handler");

    const std::array<FakeTimestampEvent, 1> staleOnly{{
        {kSelfWin, kTsAtom, 0u, 0xFFFDu, 900u},
    }};
    const auto staleRes = runTimestampWait(staleOnly, kSelfWin, kTsAtom, kNewRequestSeq);
    require(!staleRes.acceptedTime.has_value(), "stale-only notification yields no timestamp");
    require(staleRes.discardedStale == 1u && staleRes.deferredOther == 0u,
            "stale-only notification is consumed without deferring");
}

void outgoingIncrRequestorLifecycle() {
    detail::OutgoingIncrManager mgr;
    require(mgr.begin(10u, 20u, 30u, "ab", 4u, 1000), "requestor 10 transfer 1");
    require(mgr.begin(10u, 21u, 30u, "cd", 4u, 1000), "requestor 10 transfer 2");
    require(mgr.begin(11u, 30u, 30u, "ef", 4u, 1000), "requestor 11 transfer 1");
    require(mgr.requestorActiveCount(10u) == 2u, "requestor 10 refcount 2");
    require(mgr.requestorActiveCount(11u) == 1u, "requestor 11 refcount 1");

    const auto c1 = mgr.nextChunk(10u, 20u, 1100);
    require(c1.has_value(), "first chunk returned");
    require(!c1->finished, "first chunk not finished");
    require(!c1->unsubscribeRequestor, "first chunk keeps mask");

    const auto term1 = mgr.nextChunk(10u, 20u, 1200);
    require(term1.has_value(), "terminator 1 returned");
    require(term1->finished, "terminator 1 finished");
    require(!term1->unsubscribeRequestor, "finishing 1 of 2 transfers keeps requestor subscribed");
    require(mgr.requestorActiveCount(10u) == 1u, "requestor 10 refcount decremented to 1");

    const auto keepAlive = mgr.nextChunk(10u, 21u, 4000);
    require(keepAlive.has_value(), "second transfer refreshed");
    require(keepAlive->data == "cd", "second transfer payload");

    const auto expired = mgr.expire(6000);
    require(expired.size() == 1u, "one expired requestor");
    require(expired[0] == 11u, "expired requestor 11 reported for unsubscribe");
    require(mgr.requestorActiveCount(11u) == 0u, "expired requestor count zero");
    require(mgr.requestorActiveCount(10u) == 1u, "active requestor count retained");
    require(mgr.nextExpiryDelayMs(6000) == 3000, "next expiry reflects remaining ttl");

    const auto term2 = mgr.nextChunk(10u, 21u, 6100);
    require(term2.has_value(), "terminator 2 returned");
    require(term2->finished, "terminator 2 finished");
    require(term2->unsubscribeRequestor, "last transfer for requestor triggers unsubscribe");
    require(mgr.requestorActiveCount(10u) == 0u, "requestor 10 count zero");
    require(mgr.activeCount() == 0u, "all transfers closed");
    require(mgr.nextExpiryDelayMs(6100) == 0, "no pending timer delay when idle");
}

void singleDialogResultStripping() {
    require(!detail::stripSingleDialogResult(std::nullopt).has_value(), "nullopt stays nullopt");
    require(!detail::stripSingleDialogResult(std::string{}).has_value(), "empty stays nullopt");
    require(!detail::stripSingleDialogResult(std::string("\n")).has_value(), "bare lf stays nullopt");
    require(!detail::stripSingleDialogResult(std::string("\r\n")).has_value(), "bare crlf stays nullopt");

    require(detail::stripSingleDialogResult(std::string("/tmp/doc.txt\n")).value_or("") == "/tmp/doc.txt",
            "strip single trailing lf");
    require(detail::stripSingleDialogResult(std::string("/tmp/doc.txt\r\n")).value_or("") == "/tmp/doc.txt",
            "strip trailing crlf");
    require(detail::stripSingleDialogResult(std::string("/tmp/no-newline.txt")).value_or("") == "/tmp/no-newline.txt",
            "preserve result without trailing newline");
    require(detail::stripSingleDialogResult(std::string("/tmp/multi\nline\nname.txt\n")).value_or("") ==
                "/tmp/multi\nline\nname.txt",
            "preserve embedded newlines in filename");
    require(detail::stripSingleDialogResult(std::string("/tmp/ends-with-nl\n\n")).value_or("") ==
                "/tmp/ends-with-nl\n",
            "strip only one trailing newline");
    require(detail::stripSingleDialogResult(std::string("/tmp/ends-with-cr\r")).value_or("") ==
                "/tmp/ends-with-cr\r",
            "do not strip trailing cr without following lf");

    const auto single = detail::parseOpenDialogOutput(std::string("/tmp/a\nb.txt\n"), false);
    require(single.size() == 1u, "single open dialog preserves embedded newline as one path");
    require(single[0] == "/tmp/a\nb.txt", "single open dialog path value exact");
    require(detail::parseOpenDialogOutput(std::string("\n"), false).empty(),
            "single open dialog ignores bare newline");

    const auto multi = detail::parseOpenDialogOutput(std::string("/tmp/one.txt\n/tmp/two.txt\n"), true);
    require(multi.size() == 2u, "multi open dialog splits on newline");
    require(multi[0] == "/tmp/one.txt", "multi open dialog first path");
    require(multi[1] == "/tmp/two.txt", "multi open dialog second path");
}

void incrBufferCap() {
    using Status = detail::IncrBuffer::ChunkStatus;
    detail::IncrBuffer buf(16);
    buf.begin();
    require(buf.append("hello ") == Status::More, "first chunk");
    require(buf.append("world") == Status::More, "second chunk");
    require(buf.append("") == Status::Complete, "empty chunk completes");
    require(buf.take() == "hello world", "assembled payload");

    buf.begin();
    require(buf.append("1234567890") == Status::More, "within cap");
    require(buf.append("1234567890") == Status::Overflow, "exceeds cap");
    require(buf.overflowed(), "overflow flag set");
    require(buf.append("") == Status::Overflow, "completion after overflow fails");
}

void themeEventAndDropApi() {
    const ThemeChangedEvent fallbackDark{true};
    require(fallbackDark.dark && !fallbackDark.palette.has_value(), "dark-bool aggregate init");
    const ThemeChangedEvent fallbackLight{false};
    require(!fallbackLight.dark && !fallbackLight.palette.has_value(), "light-bool aggregate init");

    SystemThemeInfo info;
    info.dark = true;
    info.windowBg = {18, 22, 30, 255};
    info.surfaceBg = {26, 32, 42, 255};
    info.text = {235, 240, 248, 255};
    info.muted = {150, 160, 175, 255};
    info.accent = {50, 140, 230, 255};
    const ThemeChangedEvent rich{info.dark, detail::paletteFromThemeInfo(info)};
    require(rich.palette.has_value(), "explicit SystemPalette carried");
    const auto tokens = themeTokensFromPalette(*rich.palette);
    require(tokens.window == info.windowBg, "palette window color applied");
    require(tokens.accent == info.accent, "palette accent color applied");

    FileDialogOptions opts;
    opts.title = "Save";
    opts.filters.push_back(FileFilter{"Images", {"png", "jpg"}});
    opts.defaultName = "out.png";
    require(opts.filters.size() == 1 && opts.defaultName == "out.png", "file dialog options");

    static_assert(std::is_same_v<decltype(&ui::Widget::onFileDrop),
                                 bool (ui::Widget::*)(const FileDropEvent&, ui::UiContext&)>);
#if defined(__linux__) || defined(__FreeBSD__) || defined(__OpenBSD__)
    static constexpr char kRulesRaw[] = "evdev\0pc105\0us,de\0,nodeadkeys\0grp:alt_shift_toggle";
    const auto names = detail::parseXkbRulesNames(std::string_view(kRulesRaw, sizeof(kRulesRaw) - 1));
    require(names[0] == "evdev", "xkb rules");
    require(names[1] == "pc105", "xkb model");
    require(names[2] == "us,de", "xkb layout");
    require(names[3] == ",nodeadkeys", "xkb variant");
    require(names[4] == "grp:alt_shift_toggle", "xkb options");
#endif
}

struct AsyncDialogReceiver : WeakAnchor {};
struct AsyncOpenDone {
    void operator()(AsyncDialogReceiver&, std::vector<std::string>) const {}
};
struct AsyncOptionalDone {
    void operator()(AsyncDialogReceiver&, std::optional<std::string>) const {}
};

template<class Opts>
concept OpenAsyncAcceptsParent = requires(ThreadPool& pool, EventLoop& loop,
                                          WeakRef<AsyncDialogReceiver> rx,
                                          const Window* parent) {
    (void)openFileDialogAsync(pool, loop, rx, Opts{}, AsyncOpenDone{}, parent);
};

template<class Opts>
concept SaveAsyncAcceptsParent = requires(ThreadPool& pool, EventLoop& loop,
                                          WeakRef<AsyncDialogReceiver> rx,
                                          const Window* parent) {
    (void)saveFileDialogAsync(pool, loop, rx, Opts{}, AsyncOptionalDone{}, parent);
};

template<class Opts>
concept FolderAsyncAcceptsParent = requires(ThreadPool& pool, EventLoop& loop,
                                            WeakRef<AsyncDialogReceiver> rx,
                                            const Window* parent) {
    (void)selectFolderDialogAsync(pool, loop, rx, Opts{}, AsyncOptionalDone{}, parent);
};

template<class Opts>
concept AsyncDialogsFiveArgs = requires(ThreadPool& pool, EventLoop& loop,
                                        WeakRef<AsyncDialogReceiver> rx) {
    (void)openFileDialogAsync(pool, loop, rx, Opts{}, AsyncOpenDone{});
    (void)saveFileDialogAsync(pool, loop, rx, Opts{}, AsyncOptionalDone{});
    (void)selectFolderDialogAsync(pool, loop, rx, Opts{}, AsyncOptionalDone{});
};

void asyncFileDialogApi() {
    using OpenFn = Future<bool> (*)(ThreadPool&, EventLoop&, WeakRef<AsyncDialogReceiver>,
                                    FileDialogOptions, AsyncOpenDone&&);
    using SaveFn = Future<bool> (*)(ThreadPool&, EventLoop&, WeakRef<AsyncDialogReceiver>,
                                    FileDialogOptions, AsyncOptionalDone&&);
    static_assert(AsyncDialogsFiveArgs<FileDialogOptions>);
    static_assert(!OpenAsyncAcceptsParent<FileDialogOptions>);
    static_assert(!SaveAsyncAcceptsParent<FileDialogOptions>);
    static_assert(!FolderAsyncAcceptsParent<FileDialogOptions>);
    constexpr OpenFn openFn = &openFileDialogAsync<AsyncDialogReceiver, AsyncOpenDone>;
    constexpr SaveFn saveFn = &saveFileDialogAsync<AsyncDialogReceiver, AsyncOptionalDone>;
    constexpr SaveFn folderFn = &selectFolderDialogAsync<AsyncDialogReceiver, AsyncOptionalDone>;
    static_assert(std::is_same_v<decltype(openFn), const OpenFn>);
    static_assert(std::is_same_v<decltype(saveFn), const SaveFn>);
    static_assert(std::is_same_v<decltype(folderFn), const SaveFn>);
    (void)openFn;
    (void)saveFn;
    (void)folderFn;
}

void asyncDialogMainLoopMarshal() {
    HeadlessEventLoop loop;
    auto rx = std::make_unique<AsyncDialogReceiver>();
    std::string delivered;
    auto f1 = detail::postFileDialogToMainLoop(
        loop, WeakRef<AsyncDialogReceiver>(*rx, *rx),
        [] { return std::optional<std::string>{"/tmp/chosen.txt"}; },
        [&](AsyncDialogReceiver&, std::optional<std::string> res) {
            delivered = res.value_or("");
        });
    require(delivered.empty(), "marshaled dialog runs only when event loop executes");
    loop.run();
    require(f1.get(), "live receiver future resolves true");
    require(delivered == "/tmp/chosen.txt", "marshaled dialog result delivered on loop");

    bool deadRan = false;
    auto f2 = detail::postFileDialogToMainLoop(
        loop, WeakRef<AsyncDialogReceiver>(*rx, *rx),
        [&] {
            deadRan = true;
            return std::optional<std::string>{"/tmp/ignored.txt"};
        },
        [&](AsyncDialogReceiver&, std::optional<std::string>) { deadRan = true; });
    rx.reset();
    loop.run();
    require(!f2.get(), "expired receiver future resolves false without hanging");
    require(!deadRan, "expired receiver skips work and completion");
}

void asyncDialogReceiverDestroyedDuringWork() {
    HeadlessEventLoop loop;
    auto rx = std::make_unique<AsyncDialogReceiver>();
    bool workRan = false;
    bool doneRan = false;
    auto future = detail::postFileDialogToMainLoop(
        loop, WeakRef<AsyncDialogReceiver>(*rx, *rx),
        [&] {
            workRan = true;
            rx.reset();
            return std::optional<std::string>{"/tmp/after-destroy.txt"};
        },
        [&](AsyncDialogReceiver&, std::optional<std::string>) { doneRan = true; });
    loop.run();
    require(workRan, "work lambda executed while receiver was initially alive");
    require(!doneRan, "done callback skipped after work destroyed receiver");
    require(!future.get(), "future resolves false when receiver dies during work");
}

void asyncDialogPoolSkipsExpiredReceiver() {
    ThreadPool pool(1);
    HeadlessEventLoop loop;
    std::promise<void> blockerStarted;
    std::promise<void> releaseBlocker;
    auto releaseFuture = releaseBlocker.get_future().share();
    auto blockerDone = pool.submit([&] {
        blockerStarted.set_value();
        releaseFuture.wait();
    });
    blockerStarted.get_future().wait();

    auto rx = std::make_unique<AsyncDialogReceiver>();
    const WeakRef<AsyncDialogReceiver> weakRx(*rx, *rx);
    std::atomic<bool> workRan{false};
    bool doneRan = false;
    auto fWork = detail::submitFileDialogToPool(
        pool, loop, weakRx,
        [&] {
            workRan.store(true, std::memory_order_release);
            return std::optional<std::string>{"/tmp/should-not-run.txt"};
        },
        [&](AsyncDialogReceiver&, std::optional<std::string>) { doneRan = true; });
    auto fOpen = openFileDialogAsync(
        pool, loop, weakRx, FileDialogOptions{},
        [&](AsyncDialogReceiver&, std::vector<std::string>) { doneRan = true; });
    auto fSave = saveFileDialogAsync(
        pool, loop, weakRx, FileDialogOptions{},
        [&](AsyncDialogReceiver&, std::optional<std::string>) { doneRan = true; });
    auto fFolder = selectFolderDialogAsync(
        pool, loop, weakRx, FileDialogOptions{},
        [&](AsyncDialogReceiver&, std::optional<std::string>) { doneRan = true; });
    auto drained = pool.submit([] {});

    rx.reset();
    releaseBlocker.set_value();
    blockerDone.get();
    drained.get();
    loop.run();
    (void)fWork.get();
    (void)fOpen.get();
    (void)fSave.get();
    (void)fFolder.get();
    require(!workRan.load(std::memory_order_acquire),
            "expired receiver skips dialog work before launching on worker thread");
    require(!doneRan, "expired receiver skips dialog completion on event loop");

    auto liveRx = std::make_unique<AsyncDialogReceiver>();
    std::string delivered;
    auto fLive = detail::submitFileDialogToPool(
        pool, loop, WeakRef<AsyncDialogReceiver>(*liveRx, *liveRx),
        [] { return std::optional<std::string>{"/tmp/live.txt"}; },
        [&](AsyncDialogReceiver&, std::optional<std::string> res) {
            delivered = res.value_or("");
        });
    require(fLive.get(), "live receiver dialog queued completion");
    loop.run();
    require(delivered == "/tmp/live.txt", "live receiver receives worker dialog result");
}

#if defined(__linux__) || defined(__FreeBSD__) || defined(__OpenBSD__)
void xkbKeysymMapping() {
    require(detail::keyFromXkbKeysym(0x007Au) == Key::Z, "lowercase z maps to Key::Z");
    require(detail::keyFromXkbKeysym(0x005Au) == Key::Z, "uppercase Z maps to Key::Z");
    require(detail::keyFromXkbKeysym(0x0079u) == Key::Y, "lowercase y maps to Key::Y");
    require(detail::keyFromXkbKeysym(0x0059u) == Key::Y, "uppercase Y maps to Key::Y");
    require(detail::keyFromXkbKeysym(0x0061u) == Key::A, "lowercase a maps to Key::A");
    require(detail::keyFromXkbKeysym(0x0030u) == Key::Digit0, "0 maps to Key::Digit0");
    require(detail::keyFromXkbKeysym(0x0039u) == Key::Digit9, "9 maps to Key::Digit9");
    require(detail::keyFromXkbKeysym(0xFFBEu) == Key::F1, "F1 maps to Key::F1");
    require(detail::keyFromXkbKeysym(0xFFC9u) == Key::F12, "F12 maps to Key::F12");
    require(detail::keyFromXkbKeysym(0xFF1Bu) == Key::Escape, "Escape maps to Key::Escape");
    require(detail::keyFromXkbKeysym(0xFF0Du) == Key::Return, "Return maps to Key::Return");
    require(detail::keyFromXkbKeysym(0xFF8Du) == Key::Return, "KP_Enter maps to Key::Return");
    require(detail::keyFromXkbKeysym(0xFF09u) == Key::Tab, "Tab maps to Key::Tab");
    require(detail::keyFromXkbKeysym(0xFF08u) == Key::Backspace, "BackSpace maps to Key::Backspace");
    require(detail::keyFromXkbKeysym(0xFFFFu) == Key::Delete, "Delete maps to Key::Delete");
    require(detail::keyFromXkbKeysym(0x0020u) == Key::Space, "space maps to Key::Space");
    require(detail::keyFromXkbKeysym(0xFF51u) == Key::Left, "Left maps to Key::Left");
    require(detail::keyFromXkbKeysym(0xFF52u) == Key::Up, "Up maps to Key::Up");
    require(detail::keyFromXkbKeysym(0xFF53u) == Key::Right, "Right maps to Key::Right");
    require(detail::keyFromXkbKeysym(0xFF54u) == Key::Down, "Down maps to Key::Down");
    require(detail::keyFromXkbKeysym(0xFF50u) == Key::Home, "Home maps to Key::Home");
    require(detail::keyFromXkbKeysym(0xFF57u) == Key::End, "End maps to Key::End");
    require(detail::keyFromXkbKeysym(0xFF55u) == Key::PageUp, "Page_Up maps to Key::PageUp");
    require(detail::keyFromXkbKeysym(0xFF56u) == Key::PageDown, "Page_Down maps to Key::PageDown");

    require(detail::keyFromXkbKeysym(0x06D1u) == Key::Unknown, "Cyrillic ya is unmapped");
    require(detail::keyFromXkbKeysym(0x07E6u) == Key::Unknown, "Greek zeta is unmapped");
    require(detail::XkbHelper::mapKeysym(0x06D1u, Key::Z) == Key::Z,
            "Cyrillic keysym falls back to physical evdev Key");
    require(detail::XkbHelper::mapKeysym(0x07E6u, Key::Z) == Key::Z,
            "Greek keysym falls back to physical evdev Key");
    require(detail::XkbHelper::mapKeysym(0x007Au, Key::Y) == Key::Z,
            "Latin layout keysym overrides physical evdev Key");

    detail::XkbHelper xkb;
    if (xkb.keymapFromNames("evdev", "pc105", "de", "", "")) {
        xkb.mods = ModCtrl;
        const auto zEv = xkb.key(21u, true);
        require(zEv.key == Key::Z, "German QWERTZ physical Y key maps to logical Key::Z");
        require(zEv.scancode == 21u, "physical scancode preserved on QWERTZ Z");
        const auto yEv = xkb.key(44u, true);
        require(yEv.key == Key::Y, "German QWERTZ physical Z key maps to logical Key::Y");
        require(yEv.scancode == 44u, "physical scancode preserved on QWERTZ Y");
    }
}
#endif

#if defined(__linux__)
void writeFileAtomic(const std::filesystem::path& target, std::string_view content) {
    const auto tmp = target.string() + ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        out.write(content.data(), std::streamsize(content.size()));
    }
    std::filesystem::rename(tmp, target);
}

void waitForFlag(EventLoop& loop, const bool& flag) {
    for (int i = 0; i < 20 && !flag; ++i) loop.runOnce(50);
}

template<class Pred>
void waitUntil(EventLoop& loop, Pred&& pred) {
    for (int i = 0; i < 20 && !pred(); ++i) loop.runOnce(50);
}

SystemThemeInfo readFakeDconfTheme(const std::filesystem::path& userFile) {
    SystemThemeInfo info;
    std::ifstream in(userFile);
    std::string mode;
    std::getline(in, mode);
    info.dark = (mode == "dark");
    const auto tokens = themeTokens(info.dark ? Theme::Midnight : Theme::Daylight);
    info.windowBg = tokens.window;
    info.surfaceBg = tokens.surface;
    info.text = tokens.text;
    info.muted = tokens.textMuted;
    info.accent = tokens.accent;
    return info;
}

void linuxThemeWatcherDconfReattach() {
    char tmpl[] = "/tmp/nuski-dconf-test-XXXXXX";
    char* created = mkdtemp(tmpl);
    require(created != nullptr, "mkdtemp for dconf reattach");
    const std::filesystem::path dir(created);
    const auto dconfDir = dir / "dconf";
    const auto userFile = dconfDir / "user";
    std::error_code ec;
    std::filesystem::create_directory(dconfDir, ec);
    writeFileAtomic(userFile, "light\n");

    EventLoop loop;
    detail::LinuxThemeWatcher watcher;
    bool fired = false;
    SystemThemeInfo latest;
    require(watcher.start(
                loop,
                [&](const SystemThemeInfo& info) {
                    fired = true;
                    latest = info;
                },
                dir.string(), [&] { return readFakeDconfTheme(userFile); }),
            "start LinuxThemeWatcher with dconf dir");
    require(watcher.watchingDconf(), "initial dconf watch attached");

    writeFileAtomic(userFile, "dark\n");
    waitForFlag(loop, fired);
    require(fired, "dconf user write fires callback");
    require(latest.dark, "initial dconf dark mode detected");

    fired = false;
    std::filesystem::remove_all(dconfDir, ec);
    waitUntil(loop, [&] { return fired && !watcher.watchingDconf(); });
    require(fired, "deleting dconf triggers theme refresh");
    require(!latest.dark, "deleting dconf reverts theme");
    require(!watcher.watchingDconf(), "dconf watch cleared after directory delete");

    fired = false;
    std::filesystem::create_directory(dconfDir, ec);
    waitUntil(loop, [&] { return watcher.watchingDconf(); });
    require(watcher.watchingDconf(), "dconf watch reattached after directory recreate");

    writeFileAtomic(userFile, "dark\n");
    waitForFlag(loop, fired);
    require(fired, "dconf user write after recreate fires callback");
    require(latest.dark, "reattached dconf watch detects dark mode");

    fired = false;
    std::filesystem::rename(dconfDir, dir / "dconf_moved", ec);
    waitUntil(loop, [&] { return fired && !watcher.watchingDconf(); });
    require(fired, "moving dconf away triggers theme refresh");
    require(!latest.dark, "moving dconf away reverts theme");
    require(!watcher.watchingDconf(), "dconf watch detached after move away");

    const auto staged = dir / "dconf_staged";
    std::filesystem::create_directory(staged, ec);
    writeFileAtomic(staged / "user", "dark\n");
    fired = false;
    std::filesystem::rename(staged, dconfDir, ec);
    waitUntil(loop, [&] { return fired && watcher.watchingDconf(); });
    require(watcher.watchingDconf(), "dconf watch reattached after move into config dir");
    require(fired, "moving dconf into config dir triggers theme refresh");
    require(latest.dark, "moved-in dconf theme applied");

    watcher.stop();
    std::filesystem::remove_all(dir, ec);
}

void linuxThemeWatcherLive() {
    char tmpl[] = "/tmp/nuski-theme-test-XXXXXX";
    char* created = mkdtemp(tmpl);
    require(created != nullptr, "mkdtemp for theme watcher");
    const std::filesystem::path dir(created);
    const auto kdeFile = dir / "kdeglobals";
    writeFileAtomic(kdeFile, "[Colors:Window]\nBackgroundNormal=245,246,248\n");

    EventLoop loop;
    detail::LinuxThemeWatcher watcher;
    bool fired = false;
    SystemThemeInfo latest;
    require(watcher.start(loop, [&](const SystemThemeInfo& info) {
        fired = true;
        latest = info;
    }, dir.string()), "start LinuxThemeWatcher");

    writeFileAtomic(kdeFile,
                    "[Colors:Window]\nBackgroundNormal=18,22,28\n"
                    "[General]\nAccentColor=42,130,218\n");
    waitForFlag(loop, fired);
    require(fired, "inotify theme modify callback fired");
    require(latest.dark, "live dark mode detected");
    require(latest.windowBg == Color{18, 22, 28, 255}, "live windowBg parsed");
    require(latest.accent == Color{42, 130, 218, 255}, "live accent parsed");

    fired = false;
    std::error_code ec;
    std::filesystem::remove(kdeFile, ec);
    waitForFlag(loop, fired);
    require(fired, "inotify theme delete callback fired");
    require(!latest.dark, "deleting kdeglobals reverts to daylight");
    require(latest.windowBg == themeTokens(Theme::Daylight).window, "reverted daylight windowBg");

    watcher.stop();
    std::filesystem::remove_all(dir, ec);
}

bool writeAllBlocking(int fd, std::string_view payload) {
    std::size_t off = 0;
    while (off < payload.size()) {
        const ssize_t n = ::write(fd, payload.data() + off, payload.size() - off);
        if (n > 0) {
            off += std::size_t(n);
            continue;
        }
        if (n < 0 && errno == EINTR) continue;
        return false;
    }
    return true;
}

bool readAllNonBlocking(int fd, std::string& out) {
    char buf[4096];
    for (;;) {
        const ssize_t n = ::read(fd, buf, sizeof buf);
        if (n > 0) {
            out.append(buf, std::size_t(n));
            continue;
        }
        if (n == 0) return true;
        if (errno == EINTR) continue;
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            pollfd p{fd, POLLIN, 0};
            if (::poll(&p, 1, 2000) <= 0) return false;
            continue;
        }
        return false;
    }
}

void linuxNonBlockingReadPipeLargeTransfer() {
    int fds[2]{-1, -1};
    require(detail::createNonBlockingReadPipe(fds), "create nonblocking-read pipe");
    const int readFlags = fcntl(fds[0], F_GETFL, 0);
    const int writeFlags = fcntl(fds[1], F_GETFL, 0);
    require(readFlags >= 0 && (readFlags & O_NONBLOCK) != 0, "read end is O_NONBLOCK");
    require(writeFlags >= 0 && (writeFlags & O_NONBLOCK) == 0, "write end is blocking");

    std::string payload(196u * 1024u, '\0');
    for (std::size_t i = 0; i < payload.size(); ++i) {
        payload[i] = static_cast<char>('a' + (i % 26u));
    }

    bool writeOk = false;
    std::thread writer([&] {
        writeOk = writeAllBlocking(fds[1], payload);
        ::close(fds[1]);
    });

    std::string received;
    received.reserve(payload.size());
    const bool readOk = readAllNonBlocking(fds[0], received);
    ::close(fds[0]);
    writer.join();

    require(writeOk, "blocking write end completes >128 KiB without EAGAIN truncation");
    require(readOk && received == payload, "nonblocking read end receives exact >128 KiB payload");
}
#endif

#if defined(__linux__) || defined(__FreeBSD__) || defined(__OpenBSD__)
void waitForWaylandConfigure(Window& window, EventLoop& loop) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (!window.isExposed() && std::chrono::steady_clock::now() < deadline) loop.runOnce(20);
    require(window.isExposed(), "Wayland initial configure");
}

bool privateDisplay() {
    const auto* display = std::getenv("WAYLAND_DISPLAY");
    return display && std::string_view(display) == "nuski-virt-input" && std::getenv("WAYLAND_SOCKET");
}

void pumpUntilClose(Window& window, EventLoop& loop) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
    while (!window.isClosed() && std::chrono::steady_clock::now() < deadline) loop.runOnce(20);
    require(window.isClosed(), "private Wayland server timed out");
}

std::string_view frameName(WindowDecorationMode mode) {
    switch (mode) {
    case WindowDecorationMode::System: return "system";
    case WindowDecorationMode::Client: return "client";
    case WindowDecorationMode::None: return "none";
    }
    return "invalid";
}

int waylandFrame(bool decorated) {
    if (!privateDisplay()) return 2;
    EventLoop loop;
    WindowConfig config;
    config.decorated = decorated;
    auto window = Window::createNative(config, loop);
    require(window && window->surfaceHandle().kind == SurfaceKind::Wayland, "Wayland frame test");
    // Each focus change asks the client for its current negotiated mode.
    // The title request goes back over the same ordered protocol stream.
    window->setEventCallback([&](const InputEvent& event) {
        if (std::holds_alternative<FocusEvent>(event))
            window->setTitle(frameName(window->decorationMode()));
    });
    // On a mixed desktop, creation can pump the initial configure before
    // returning. Tell the server when the callback can receive focus.
    window->setTitle("ready");
    pumpUntilClose(*window, loop);
    return 0;
}

std::string stateReport(Window& window, std::string events) {
    const auto normal = window.normalLogicalSize();
    // The compositor probe gives every tiled configuration a non-normal width.
    if (window.presentationState().maximized || float(window.logicalWidth()) != normal.width)
        require(!window.requestSize(420, 280), "reject resize while maximized or tiled on Wayland");
    return std::to_string(window.logicalWidth()) + "x" + std::to_string(window.logicalHeight()) +
           "/" + std::to_string(unsigned(normal.width)) + "x" + std::to_string(unsigned(normal.height)) +
           (window.presentationState().maximized ? "/max" : "/plain") +
           (window.isExposed() ? "/visible/" : "/suspended/") + events;
}

int waylandState() {
    if (!privateDisplay()) return 2;
    EventLoop loop;
    WindowConfig config;
    config.minWidth = 520;
    config.minHeight = 320;
    auto window = Window::createNative(config, loop);
    require(window && window->surfaceHandle().kind == SurfaceKind::Wayland, "Wayland state test");
    waitForWaylandConfigure(*window, loop);
    require(!window->requestSize(UINT32_MAX, 300), "reject oversized Wayland size");
    require(window->requestSize(500, 300), "resize floating Wayland window below minimum");
    std::string events;
    window->setPlatformEventCallback([&](const PlatformEvent& event) {
        if (std::holds_alternative<WindowStateEvent>(event)) events += 'S';
    });
    window->setEventCallback([&](const InputEvent& event) {
        if (std::holds_alternative<ResizeEvent>(event)) events += 'R';
        if (std::holds_alternative<FocusEvent>(event))
            window->setTitle(stateReport(*window, std::exchange(events, {})));
    });
    window->setMaximized(true);
    window->setTitle("ready");
    pumpUntilClose(*window, loop);
    return 0;
}

int waylandInput() {
    if (!privateDisplay()) return 2;
    EventLoop loop;
    WindowConfig config;
    config.decorated = false;
    auto window = Window::createNative(config, loop);
    require(window && window->surfaceHandle().kind == SurfaceKind::Wayland, "Wayland input test");
    const gfx::Image icons[] = {{1, 2, std::vector<std::uint8_t>(8)},
                                {1, 1, {255, 120, 20, 128}}, {2, 2, {1, 2}},
                                {2, 2, std::vector<std::uint8_t>(16, 255)}};
    window->setIcon(icons);
    window->setIcon({});
    std::vector<bool> focus;
    int leaves = 0;
    bool key = false;
    bool deliveredBeforeClose = false;
    window->setCloseInterceptor([&] {
        deliveredBeforeClose = key;
        return true;
    });
    window->setEventCallback([&](const InputEvent& e) {
        if (std::holds_alternative<KeyEvent>(e)) key = true;
        if (const auto* f = std::get_if<FocusEvent>(&e)) focus.push_back(f->focused);
    });
    window->setPlatformEventCallback([&](const PlatformEvent& e) {
        if (std::holds_alternative<PointerLeaveEvent>(e)) ++leaves;
    });
    pumpUntilClose(*window, loop);
    require(focus == std::vector<bool>{true, false, true}, "keyboard focus follows seat replacement");
    require(leaves == 1, "removing the active seat clears pointer focus");
    require(deliveredBeforeClose, "native close follows queued input");
    return 0;
}

int waylandErgonomics() {
    if (!privateDisplay()) return 2;
    EventLoop loop;
    WindowConfig config;
    config.decorated = false;
    auto window = Window::createNative(config, loop);
    require(window && window->surfaceHandle().kind == SurfaceKind::Wayland,
            "Wayland ergonomics test");
    require(window->setIdleInhibit(true), "idle inhibit enabled");
    require(window->setIdleInhibit(true), "idle inhibit idempotent enable");
    require(window->setIdleInhibit(false), "idle inhibit disabled");
    require(window->setIdleInhibit(false), "idle inhibit idempotent disable");
    require(window->setIdleInhibit(true), "idle inhibit re-enabled");
    std::vector<MouseButton> buttons;
    bool hidCursor = false;
    window->setEventCallback([&](const InputEvent& e) {
        const auto* btn = std::get_if<PointerButtonEvent>(&e);
        if (!btn || !btn->pressed) return;
        buttons.push_back(btn->button);
        if (btn->button == MouseButton::X1 && !hidCursor) {
            hidCursor = true;
            window->setCursor(CursorShape::Hidden);
        }
    });
    pumpUntilClose(*window, loop);
    require(buttons == std::vector<MouseButton>{MouseButton::X1, MouseButton::X2},
            "Wayland X1/X2 buttons");
    require(hidCursor, "Wayland hidden cursor requested");
    return 0;
}

int virtualWayland() {
    const char* name = std::getenv("WAYLAND_DISPLAY");
    if (!name || !std::string_view(name).starts_with("nuski-virt-") || std::getenv("WAYLAND_SOCKET")) {
        std::cerr << "Use scripts/run_virtual_wayland.py test_window --wayland\n";
        return 2;
    }
    EventLoop loop;
    auto window = Window::createNative({}, loop);
    require(window && window->surfaceHandle().kind == SurfaceKind::Wayland, "virtual Wayland");
    auto presenter = createSoftwarePresenter(window->surfaceHandle());
    Scene scene;
    for (int i = 0; i < 4; ++i) require(scene.present(*presenter).ok, "submit queued frames");
    verifyPixels(*presenter, window->physicalWidth(), window->physicalHeight());
    waitForWaylandConfigure(*window, loop);
    for (int i = 0; i < 12; ++i) loop.runOnce(20);
    require(!window->isClosed(), "Wayland disconnect");
    require(window->decorationMode() != WindowDecorationMode::None, "decorated Wayland top-level");
    WindowConfig frameless;
    frameless.decorated = false;
    auto bare = Window::createNative(frameless, loop);
    require(bare && bare->surfaceHandle().kind == SurfaceKind::Wayland, "frameless Wayland top-level");
    waitForWaylandConfigure(*bare, loop);
    require(bare->decorationMode() == WindowDecorationMode::None, "explicit frameless decoration");
    require(presenter->resize(window->physicalWidth(),window->physicalHeight(),window->scale()),
            "Wayland resize");
    require(scene.present(*presenter).ok, "present after release");
    window.reset();
    require(!scene.present(*presenter).ok, "expired surface");
    return 0;
}

// Exercise both software present paths without a WM generating extra traffic.
// Queue a ConfigureNotify immediately before a frame large enough to make XCB
// read from the socket during PutImage. No second input should be necessary.
void x11EventsDuringPaint(Window& window, EventLoop& loop, bool partial) {
    for (int i = 0; i < 12; ++i) loop.runOnce(5);
    const auto w = window.physicalWidth(), h = window.physicalHeight();
    std::vector<std::uint8_t> frame(std::size_t(w) * h * 4u);
    const auto next = window.logicalWidth() + 8u;
    require(window.requestSize(next, window.logicalHeight()), "queue X11 configure during paint");
    const std::array damage{gfx::RectF{0, 0, float(w), float(h)}};
    const bool ok = partial ? window.commitSoftwarePixels(frame, w, h, damage)
                            : window.commitSoftwarePixels(frame, w, h);
    require(ok, "X11 pixel submission");
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (window.logicalWidth() != next && std::chrono::steady_clock::now() < deadline) loop.runOnce(10);
    require(window.logicalWidth() == next, "X11 event stranded by software present");
}

int x11Frames(bool managed) {
    if (!std::getenv("NUSKI_PRIVATE_X11")) return 2;
    const bool fallback = privateDisplay();
    EventLoop loop;
    auto window = Window::createNative({}, loop);
    require(window && window->surfaceHandle().kind == SurfaceKind::Xcb, "expected an X11 window");
    const auto mode = managed ? WindowDecorationMode::System : WindowDecorationMode::Client;
    require(window->decorationMode() == mode, "X11 decoration follows the window manager");
    if (fallback) return 0;

    WindowConfig config;
    config.appId = "org.nuski.FrameProbe";
    config.decorated = false;
    auto bare = Window::createNative(config, loop);
    require(bare && bare->decorationMode() == WindowDecorationMode::None, "frameless X11 window");
    if (!managed) {
        x11EventsDuringPaint(*bare, loop, false);
        x11EventsDuringPaint(*bare, loop, true);
    }
    if (managed) {
        // The two size words push this icon just past the clipboard's 64 KiB chunks.
        std::array icons{gfx::Image{128, 128, {0x10, 0x20, 0x30, 0x40}}};
        icons[0].pixels.resize(128u * 128u * 4u);
        icons[0].pixels.back() = 0x7f;
        bare->setIcon(icons);
        // Drive MapNotify just as an application does before inspecting the
        // final property. Openbox may also write a fallback icon during mapping.
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (!bare->isExposed() && std::chrono::steady_clock::now() < deadline) loop.runOnce(20);
        require(bare->isExposed(), "X11 probe was mapped");
        // Keep both windows alive until the harness checks the real WM frames.
        std::cout << window->surfaceHandle().windowId << ' ' << bare->surfaceHandle().windowId << std::endl;
        require(std::cin.get() == '\n', "missing window manager measurements");
    }
    return 0;
}

void x11MinimizeMaximized(Window& window, EventLoop& loop) {
    window.minimize();
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!window.presentationState().minimized && std::chrono::steady_clock::now() < deadline)
        loop.runOnce(20);
    const auto state = window.presentationState();
    require(state.minimized && state.maximized, "minimized X11 window restores maximized");
    const auto normal = window.normalLogicalSize();
    require(normal.width == 500 && normal.height == 300, "X11 minimize preserved normal bounds");
    require(!window.requestSize(400, 260), "reject resize while minimized on X11");

    window.setMaximized(false);
    while (window.presentationState().maximized && std::chrono::steady_clock::now() < deadline)
        loop.runOnce(20);
    const auto unmaximized = window.presentationState();
    require(unmaximized.minimized && !unmaximized.maximized, "unmaximize iconic X11 window");

    window.hide();
    const auto withdrawn = window.presentationState();
    require(!withdrawn.minimized && !withdrawn.maximized, "withdrawal clears X11 state");
    window.setMaximized(false);
    require(window.requestSize(400, 260), "resize withdrawn X11 window after minimize");
}

std::unique_ptr<Window> showMaximizedX11Window(EventLoop& loop) {
    WindowConfig config;
    config.visible = false;
    auto window = Window::createNative(config, loop);
    require(window && window->surfaceHandle().kind == SurfaceKind::Xcb, "X11 state test");
    require(!window->requestSize(UINT32_MAX, 300), "reject oversized X11 size");
    window->setMaximized(true);
    loop.runOnce(20);
    require(!window->presentationState().maximized, "withdrawn X11 hint is not WM state");
    require(window->requestSize(500, 300), "resize withdrawn X11 window after maximize hint");
    window->setFullscreen(true);
    window->setFullscreen(false); // preserve the maximize atoms
    window->show();
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < deadline) {
        loop.runOnce(20);
        if (window->isExposed() && window->presentationState().maximized && window->logicalWidth() > 500)
            break;
    }
    require(window->isExposed() && window->presentationState().maximized, "mapped maximized");
    require(!window->requestSize(400, 260), "reject resize while maximized on X11");
    require(window->logicalWidth() > 500, "WM enlarged pre-map maximized window");
    const auto normal = window->normalLogicalSize();
    require(normal.width == 500 && normal.height == 300, "X11 preserved normal bounds");
    return window;
}

int x11Maximized() {
    if (!std::getenv("NUSKI_PRIVATE_X11")) return 2;
    EventLoop loop;
    auto minimized = showMaximizedX11Window(loop);
    x11MinimizeMaximized(*minimized, loop);

    bool closed = false;
    auto window = showMaximizedX11Window(loop);
    window->setEventCallback([&](const InputEvent& event) {
        if (!std::holds_alternative<CloseEvent>(event)) return;
        require(window->presentationState().maximized, "X11 still maximized during close");
        const auto normal = window->normalLogicalSize();
        require(normal.width == 500 && normal.height == 300, "X11 normal bounds during close");
        closed = true;
    });
    window->close();
    loop.pumpNonBlocking();
    require(closed, "X11 close callback delivered");
    return 0;
}

int displayScenario(std::string_view option) {
    if (option == "--wayland") return virtualWayland();
    if (option == "--wayland-input") return waylandInput();
    if (option == "--wayland-ergonomics") return waylandErgonomics();
    if (option == "--wayland-state") return waylandState();
    if (option == "--wayland-frame") return waylandFrame(true);
    if (option == "--wayland-bare") return waylandFrame(false);
    if (option == "--x11-system") return x11Frames(true);
    if (option == "--x11-client") return x11Frames(false);
    if (option == "--x11-maximized") return x11Maximized();
    return 2;
}
#endif
void pointerMoveCoalescingAndSingleFlightPaint() {
    HeadlessEventLoop loop;
    auto window = Window::createHeadless({}, loop);
    std::vector<std::string> log;
    int paints = 0;
    window->setEventCallback([&](const InputEvent& e) {
        if (auto* m = std::get_if<PointerMoveEvent>(&e)) {
            log.push_back("move:" + std::to_string(int(m->x)));
        } else if (auto* b = std::get_if<PointerButtonEvent>(&e)) {
            log.push_back(b->pressed ? "down" : "up");
        } else if (std::holds_alternative<PaintEvent>(e)) {
            ++paints;
            log.push_back("paint");
        }
    });
    window->setPlatformEventCallback([&](const PlatformEvent& e) {
        if (std::holds_alternative<PointerLeaveEvent>(e)) log.push_back("leave");
    });
    window->injectEvent(PointerButtonEvent{10.f, 10.f, MouseButton::Left, true, ModNone, 1});
    for (int i = 1; i <= 50; ++i)
        window->injectEvent(PointerMoveEvent{float(10 + i), 10.f, ModNone});
    window->requestFrame();
    window->requestFrame();
    window->injectEvent(PointerButtonEvent{60.f, 10.f, MouseButton::Left, false, ModNone, 1});
    window->injectEvent(PointerMoveEvent{70.f, 10.f, ModNone});
    window->injectEvent(PointerMoveEvent{-1e9f, -1e9f, ModNone});
    window->injectPlatformEvent(PointerLeaveEvent{});
    loop.run();
    const std::vector<std::string> expected{
        "down", "move:60", "paint", "up", "move:70", "move:-1000000000", "leave"};
    require(log == expected, "consecutive moves coalesce while keeping strict FIFO order");
    require(paints == 1, "single-flight requestFrame delivers one PaintEvent");
}

void mediaKeysAndExtraButtons() {
    static_assert(static_cast<unsigned>(MouseButton::None) == 0);
    static_assert(static_cast<unsigned>(MouseButton::Left) == 1);
    static_assert(static_cast<unsigned>(MouseButton::Right) == 2);
    static_assert(static_cast<unsigned>(MouseButton::Middle) == 3);
    static_assert(static_cast<unsigned>(MouseButton::X1) == 4);
    static_assert(static_cast<unsigned>(MouseButton::X2) == 5);
    static_assert(static_cast<unsigned>(Key::MediaPlayPause) ==
                  static_cast<unsigned>(Key::RightSuper) + 1);
    static_assert(static_cast<unsigned>(Key::VolumeMute) ==
                  static_cast<unsigned>(Key::MediaPlayPause) + 6);

    auto window = Window::createHeadless({});
    std::vector<MouseButton> buttons;
    window->setEventCallback([&](const InputEvent& event) {
        if (const auto* btn = std::get_if<PointerButtonEvent>(&event)) buttons.push_back(btn->button);
    });
    window->injectEvent(PointerButtonEvent{1.f, 2.f, MouseButton::X1, true});
    window->injectEvent(PointerButtonEvent{1.f, 2.f, MouseButton::X2, true});
    require(buttons == std::vector<MouseButton>{MouseButton::X1, MouseButton::X2},
            "X1 and X2 pointer buttons delivered");

    MultiClickTracker tracker;
    require(tracker.recordPress(MouseButton::Left, 4.f, 4.f, 0) == 1, "left click before X1");
    require(tracker.recordPress(MouseButton::X1, 4.f, 4.f, 100) == 1, "X1 starts own sequence");
    require(tracker.recordPress(MouseButton::X1, 4.f, 4.f, 200) == 2, "X1 double click");
    require(tracker.recordPress(MouseButton::X2, 4.f, 4.f, 250) == 1, "X2 starts own sequence");
#if defined(__linux__) || defined(__FreeBSD__) || defined(__OpenBSD__)
    require(detail::keyFromXkbKeysym(0x1008ff11u) == Key::VolumeDown, "XF86AudioLowerVolume");
    require(detail::keyFromXkbKeysym(0x1008ff12u) == Key::VolumeMute, "XF86AudioMute");
    require(detail::keyFromXkbKeysym(0x1008ff13u) == Key::VolumeUp, "XF86AudioRaiseVolume");
    require(detail::keyFromXkbKeysym(0x1008ff14u) == Key::MediaPlayPause, "XF86AudioPlay");
    require(detail::keyFromXkbKeysym(0x1008ff15u) == Key::MediaStop, "XF86AudioStop");
    require(detail::keyFromXkbKeysym(0x1008ff16u) == Key::MediaPrev, "XF86AudioPrev");
    require(detail::keyFromXkbKeysym(0x1008ff17u) == Key::MediaNext, "XF86AudioNext");
    require(detail::keyFromXkbKeysym(0x1008ff31u) == Key::MediaPlayPause, "XF86AudioPause");
    require(evdevKey(113u, true, ModNone).key == Key::VolumeMute, "evdev KEY_MUTE");
    require(evdevKey(114u, true, ModNone).key == Key::VolumeDown, "evdev KEY_VOLUMEDOWN");
    require(evdevKey(115u, true, ModNone).key == Key::VolumeUp, "evdev KEY_VOLUMEUP");
    require(evdevKey(128u, true, ModNone).key == Key::MediaStop, "evdev KEY_STOP");
    require(evdevKey(163u, true, ModNone).key == Key::MediaNext, "evdev KEY_NEXTSONG");
    require(evdevKey(164u, true, ModNone).key == Key::MediaPlayPause, "evdev KEY_PLAYPAUSE");
    require(evdevKey(165u, true, ModNone).key == Key::MediaPrev, "evdev KEY_PREVIOUSSONG");
    require(evdevKey(166u, true, ModNone).key == Key::MediaStop, "evdev KEY_STOPCD");
    require(evdevKey(200u, true, ModNone).key == Key::MediaPlayPause, "evdev KEY_PLAYCD");
    require(evdevKey(201u, true, ModNone).key == Key::MediaPlayPause, "evdev KEY_PAUSECD");
    require(evdevKey(207u, true, ModNone).key == Key::MediaPlayPause, "evdev KEY_PLAY");
#endif
}

void headlessControlsAndExternalPresent() {
    auto plain = Window::createHeadless(WindowConfig{.width = 320, .height = 200});
    require(!plain->flushPendingExternalPresent(320, 200), "externalPresent disabled");
    require(plain->setAlwaysOnTop(true), "headless always on top enable");
    require(plain->setAlwaysOnTop(false), "headless always on top disable");
    require(plain->setIdleInhibit(true), "headless idle inhibit enable");
    require(plain->setIdleInhibit(false), "headless idle inhibit disable");
    plain->close();
    require(!plain->setAlwaysOnTop(true), "closed headless rejects always on top");
    require(!plain->setIdleInhibit(true), "closed headless rejects idle inhibit");

    WindowConfig extConfig{.width = 320, .height = 200, .scale = 1.5f, .externalPresent = true};
    auto ext = Window::createHeadless(extConfig);
    const auto w = ext->physicalWidth();
    const auto h = ext->physicalHeight();
    require(ext->flushPendingExternalPresent(w, h), "matching external present handshake");
    require(!ext->flushPendingExternalPresent(w - 1, h), "width mismatch rejected");
    require(!ext->flushPendingExternalPresent(w, h - 1), "height mismatch rejected");
    ext->hide();
    require(!ext->flushPendingExternalPresent(w, h), "hidden window rejects external present");
    ext->show();
    require(ext->flushPendingExternalPresent(w, h), "re-shown window accepts external present");
    ext->minimize();
    require(!ext->flushPendingExternalPresent(w, h), "minimized window rejects external present");
    ext->close();
    require(!ext->flushPendingExternalPresent(w, h), "closed window rejects external present");
}

} // namespace

int main(int argc, [[maybe_unused]] char** argv) {
#if defined(__linux__) || defined(__FreeBSD__) || defined(__OpenBSD__)
    if (argc == 2) return displayScenario(argv[1]);
#endif
    if (argc != 1) return 2;
    lifecycle();
    cursorShapes();
    injection();
    framebuffer();
    exhaustiveInputVisit();
    fifoOrdering();
    pointerMoveCoalescingAndSingleFlightPaint();
    callbackState(false);
    callbackState(true);
    synchronousFrameWake();
    windowStateControls();
    headlessRestoreNotification();
    mediaKeysAndExtraButtons();
    headlessControlsAndExternalPresent();
#ifdef __APPLE__
    cocoaNormalBounds();
#endif
    logicalWindowLimits();
    physicalWindowLimits();
    normalBounds();
    notificationToast();
    multiClick();
    incrementalDamage();
    software();
    theme();
    uriListBasic();
    uriListRejections();
    uriListCaps();
    xftDpiParsing();
    xdndInlineAndDrop();
    xdndTypeListAndLeave();
    xdndLeaveCancelsPendingDrop();
    xdndOverlappingDrops();
    xdndWraparoundRejectsStaleTimestamp();
    xdndStaleIncrQuarantineAndTerminator();
    xdndMismatchedDropPreservesActive();
    xdndQuarantinedSlotAvoidsReuse();
    xdndCancelledZeroTimestampQuarantine();
    xdndQuarantinedTimestampCollision();
    xdndEnterSupersedesPendingDrop();
    xdndActiveIncrDuplicateDropAndNotify();
    xdndActiveIncrCancelQuarantinesSlot();
    xdndShouldDeleteStaleDropProperty();
    xdndLeaveSourceChecked();
    clipPropertyPoolTrackingAndCap();
    clipPropertyPoolTimestampAndIncrQuarantine();
    clipPropertyPoolLateIncrAnnouncement();
    clipPropertyPoolExactStaleCorrelation();
    latin1Utf8Conversion();
    wmClassPayload();
    incrBufferCap();
    outgoingIncrChunking();
    outgoingIncrCapsAndExpiry();
    outgoingIncrRequestorLifecycle();
    outgoingIncrNeverSilentlyDropsExpiry();
    outgoingIncrCancelAndUnsubscribe();
    waitPropertyNotifyDeferAndForeignIncr();
    x11IconPublication();
    localClipboardRegistryScopedByServer();
    timestampOrderingAndWraparound();
    timestampSequenceCorrelation();
    singleDialogResultStripping();
    themeEventAndDropApi();
    asyncFileDialogApi();
    asyncDialogMainLoopMarshal();
    asyncDialogReceiverDestroyedDuringWork();
    asyncDialogPoolSkipsExpiredReceiver();
#if defined(__linux__) || defined(__FreeBSD__) || defined(__OpenBSD__)
    xkbKeysymMapping();
#endif
#if defined(__linux__)
    linuxThemeWatcherLive();
    linuxThemeWatcherDconfReattach();
    linuxNonBlockingReadPipeLargeTransfer();
#endif
    return 0;
}
