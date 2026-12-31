// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/app/application.h>
#include "redraw_pacer.h"
#ifdef _WIN32
#include "../gpu/win32_pacing.h"
#endif
#include <nuski/a11y/platform_a11y.h>
#include <nuski/core/thread_pool.h>
#include <nuski/gpu/gpu_presenter.h>

#include <algorithm>
#include <chrono>
#include <thread>
#include <utility>

namespace nuski::app {
namespace {
using namespace window;
using SteadyClock = std::chrono::steady_clock;
constexpr int kDefaultTickIntervalMs = 16;
constexpr int kMinLiveTickIntervalMs = 8;
constexpr double kMaxTickDtSeconds = 0.05;

std::shared_ptr<ui::TextResources> systemFont() {
    if (auto font = gfx::defaultSystemFont()) {
        if (auto face = gfx::FontFace::loadFile(font->path, font->face_index))
            return std::make_shared<ui::TextResources>(std::move(*face));
    }
    for (const auto& font : gfx::discoverSystemFonts()) {
        if (auto face = gfx::FontFace::loadFile(font.path, font.face_index))
            return std::make_shared<ui::TextResources>(std::move(*face));
    }
    return {};
}

ThemeTokens systemTheme() {
    const auto t = querySystemTheme();
    return themeTokensFromPalette({t.dark, t.windowBg, t.surfaceBg, t.text, t.muted, t.accent,
                                   t.windowText, t.button, t.buttonText, t.alternateBase, t.linkVisited});
}

bool dispatchAction(const std::weak_ptr<WindowSession>& weak, const ui::SemanticActionRequest& action) {
    auto s = weak.lock();
    if (!s || !s->context().window || s->context().window->isClosed()) return false;
    if (!s->context().dispatchSemanticAction(s->root(), action)) return false;
    s->requestFrame();
    return true;
}
} // namespace

struct WindowSession::Redraw {
    app::detail::RedrawPacer pacer;
    EventLoop::TimerId timer{};
    bool notifying{}, requested{};
};

WindowConfig defaultWindowConfig() {
    WindowConfig config;
    config.renderer = RendererPolicy::GpuFirst;
    return config;
}

WindowSession::WindowSession(Window& window, std::unique_ptr<ui::Widget> root,
                             std::shared_ptr<ui::TextResources> resources, EventLoop& loop,
                             const WindowConfig& config, bool headless)
    : context_(std::move(resources), headless ? themeTokens() : systemTheme(), &loop),
      root_(std::move(root)), presenter_(gpu::createPresenter(window.surfaceHandle(), config.renderer, &window)),
      loop_(loop), headless_(headless) {
    // A failed presenter never acquires callback slots or dispatches a close to the root.
    if (!presenter_) return;
    context_.followSystemTheme = !headless;
    context_.window = &window;
    context_.presenter = presenter_.get();
    context_.scale = window.scale();
    if (config.lowLatencyMetal && !config.externalPresent && window.surfaceHandle().kind == window::SurfaceKind::Cocoa)
        redraw_ = std::make_unique<Redraw>();
}

void WindowSession::attachAccessibility(EventLoop& loop, const std::weak_ptr<WindowSession>& weak) {
    accessibility_ = std::make_unique<a11y::PlatformA11y>(
        loop, [weak](const auto& request) { return dispatchAction(weak, request); },
        context_.window->accessibilityHost());
    context_.addSemanticSnapshotObserver(accessibility_.get());
#ifdef _WIN32
    context_.window->setAccessibilityQuery([weak](void* host, std::uintptr_t w, std::intptr_t l) {
        auto s = weak.lock();
        return s && s->accessibility_ ? s->accessibility_->getObject(host, w, l) : std::intptr_t{};
    });
#endif
}

WindowSession::~WindowSession() { detach(); }

void WindowSession::detach() {
    cancelRedraw();
    cancelTickTimer();
    tickAwake_ = false;
    hasLastTick_ = false;
    auto* win = context_.window;
    if (!win) return;
    win->setCloseInterceptor({});
    win->setEventCallback({});
    win->setPlatformEventCallback({});
    win->setAccessibilityQuery({});
    if (accessibility_) context_.removeSemanticSnapshotObserver(accessibility_.get());
    accessibility_.reset();
    context_.dispatch(*root_, window::InputEvent{CloseEvent{}});
    if (auto closing = std::move(onClosing)) closing();
    context_.window = nullptr;
    context_.presenter = nullptr;
    presenter_.reset();
}

void WindowSession::show() {
    if (context_.window) context_.window->show();
}

void WindowSession::hide() {
    cancelRedraw();
    cancelTickTimer();
    hasLastTick_ = false;
    if (context_.window) context_.window->hide();
}

void WindowSession::cancelRedraw() noexcept {
    if (!redraw_) return;
    if (redraw_->timer) loop_.cancelTimer(redraw_->timer);
    *redraw_ = {};
}

void WindowSession::requestFrame() {
    if (redraw_ && redraw_->notifying) {
        redraw_->requested = true;
        return;
    }
    if (context_.window) context_.window->requestFrame();
}

void WindowSession::wakeTick() {
    if (!context_.window || context_.window->isClosed()) return;
    const bool wasAwake = tickAwake_;
    tickAwake_ = true;
    if (!wasAwake) hasLastTick_ = false;
    requestFrame();
}

bool WindowSession::isExposedWindow() const noexcept {
    auto* w = context_.window;
    return w && !w->isClosed() && w->isExposed();
}

bool WindowSession::canPaint() const noexcept {
    auto* w = context_.window;
    return isExposedWindow() && w->physicalWidth() && w->physicalHeight();
}

int WindowSession::tickIntervalMs() const noexcept {
    if (headless_ || !context_.window) return kDefaultTickIntervalMs;
    const auto refreshNs = context_.window->presentationRefreshNs();
    if (refreshNs == 0) return kDefaultTickIntervalMs;
    return std::clamp(int(refreshNs / 1000000u), kMinLiveTickIntervalMs, kDefaultTickIntervalMs);
}

double WindowSession::computeTickDt() noexcept {
    if (headless_) {
        const auto now = loop_.now();
        if (!hasLastTick_) {
            hasLastTick_ = true;
            lastHeadlessTick_ = now;
            return 0.0;
        }
        const auto diffMs = (now - lastHeadlessTick_).count();
        lastHeadlessTick_ = now;
        const double raw = diffMs > 0 ? double(diffMs) * 0.001 : 0.0;
        return std::clamp(raw, 0.0, kMaxTickDtSeconds);
    }
    const auto now = SteadyClock::now();
    if (!hasLastTick_) {
        hasLastTick_ = true;
        lastLiveTick_ = now;
        return 0.0;
    }
    const double raw = std::chrono::duration<double>(now - lastLiveTick_).count();
    lastLiveTick_ = now;
    return std::clamp(raw, 0.0, kMaxTickDtSeconds);
}

void WindowSession::cancelTickTimer() noexcept {
    if (!tickTimerId_) return;
    loop_.cancelTimer(tickTimerId_);
    tickTimerId_ = 0;
}

void WindowSession::scheduleTick() {
    if (tickTimerId_ || !isExposedWindow()) return;
    const std::weak_ptr<WindowSession> weak = self_;
    tickTimerId_ = loop_.addTimer(tickIntervalMs(), false, [weak] {
        if (auto s = weak.lock()) s->onTickTimer();
    });
}

void WindowSession::onTickTimer() {
    tickTimerId_ = 0;
    if (!tickAwake_ || !onTick || !isExposedWindow()) return;
    requestFrame();
}

void WindowSession::runTick() {
    if (!tickAwake_ || !onTick) return;
    auto tick = onTick;
    const double dt = computeTickDt();
    const bool keepTicking = tick(dt);
    if (!isExposedWindow()) {
        cancelTickTimer();
        return;
    }
    if (keepTicking) {
        scheduleTick();
        return;
    }
    tickAwake_ = false;
    hasLastTick_ = false;
    cancelTickTimer();
}

FrameReport WindowSession::render() {
    auto& w = *context_.window;
    if (!presenter_->resize(w.physicalWidth(), w.physicalHeight(), w.scale())) return {};
    const auto begin = SteadyClock::now();
    context_.RenderFrame(*root_, frame_, float(w.logicalWidth()), float(w.logicalHeight()), w.scale());
    const auto rendered = SteadyClock::now();
    const auto result = presenter_->present(frame_, context_.glyphs.atlas, context_.sprites.atlas,
                                            ui::UiContext::rgba(context_.theme.window));
    using Micros = std::chrono::duration<double, std::micro>;
    return {result, Micros(rendered - begin).count(), Micros(SteadyClock::now() - rendered).count(),
            frame_.prims().size()};
}

void WindowSession::paint() {
    if (painting_ || !canPaint()) return;
#ifdef _WIN32
    if (!headless_ && gpu::detail::deferWindowFrame(*presenter_, *context_.window)) return;
#endif
    struct Reset {
        bool& flag;
        ~Reset() { flag = false; }
    } reset{painting_};
    painting_ = true;
    runTick();
    if (!canPaint()) return;
    // Input, exposure or a tick may have overtaken a scheduled redraw.
    if (redraw_ && redraw_->timer) cancelRedraw();
    notifyFrame(render());
}

void WindowSession::notifyFrame(const FrameReport& report) {
    auto notify = onFrame;
    if (!notify) return cancelRedraw();
    if (!redraw_ || !report.result.drawableWaitNs) {
        cancelRedraw();
        return notify(report);
    }
    auto& r = *redraw_;
    r.pacer.observe(SteadyClock::now(), report.result.drawableWaitNs);
    r.notifying = true;
    r.requested = false;
    try {
        notify(report);
    } catch (...) {
        cancelRedraw();
        throw;
    }
    r.notifying = false;
    if (!r.requested || !canPaint()) return cancelRedraw();
    const int ms = r.pacer.remainingMs(SteadyClock::now());
    if (!ms) return requestFrame();
    r.timer = loop_.addTimer(ms, false, [weak = self_] {
        if (auto s = weak.lock()) {
            s->redraw_->timer = 0;
            if (s->canPaint()) s->requestFrame();
        }
    });
}

void WindowSession::input(const InputEvent& event) {
    if (context_.window->isClosed()) return;
    if (std::holds_alternative<PaintEvent>(event)) return paint();
    if (const auto* resize = std::get_if<ResizeEvent>(&event)) {
        cancelRedraw();
        context_.scale = resize->scale;
        return requestFrame();
    }
    if (auto* focus = std::get_if<FocusEvent>(&event)) {
        if (!focus->focused) {
            if (auto* w = context_.focused()) resumeFocus_ = WeakRef<ui::Widget>(*w);
        } else {
            // Preserve the active control across activation changes without
            // overriding a new focus choice or crossing a modal boundary.
            auto previous = std::exchange(resumeFocus_, {});
            previous.invoke([&](ui::Widget& w) {
                if (!context_.focused() && w.within(*root_->focusScope()) && w.interactive()) {
                    context_.focus(&w, ui::FocusReason::Restore);
                    requestFrame();
                }
            });
        }
    }
    context_.dispatch(*root_, event);
}

void WindowSession::platform(const PlatformEvent& event) {
    if (context_.window->isClosed()) return;
    if (auto* state = std::get_if<WindowStateEvent>(&event); state && state->minimized)
        if (auto* w = context_.focused()) resumeFocus_ = WeakRef<ui::Widget>(*w);
    context_.dispatch(*root_, event);
    if (std::holds_alternative<ThemeChangedEvent>(event) && context_.followSystemTheme) {
        if (auto notify = onThemeChanged) notify(context_.theme);
    }
    if (std::holds_alternative<WindowStateEvent>(event) && context_.window->isExposed()) requestFrame();
}

Application::Application() : owned_(std::make_unique<EventLoop>()), loop_(*owned_), windows_(loop_) {}
Application::Application(EventLoop& borrowed) : loop_(borrowed), windows_(loop_) {}
Application::~Application() {
    shuttingDown_ = true;
    for (auto& s : sessions_)
        if (auto retiring = std::move(s)) retiring->detach();
}

bool Application::setFont(gfx::FontFace font) {
    if (windows_.topLevelCount()) return false;
    resources_ = std::make_shared<ui::TextResources>(std::move(font));
    return true;
}

WindowHandle Application::createWindow(std::unique_ptr<ui::Widget> root, WindowConfig config) {
    return create(std::move(root), std::move(config), false);
}

WindowHandle Application::createHeadless(std::unique_ptr<ui::Widget> root, WindowConfig config) {
    config.renderer = RendererPolicy::Software;
    return create(std::move(root), std::move(config), true);
}

void Application::ensureSoftwarePool() {
    if (softwarePool_) return;
    const auto workers = std::clamp(std::thread::hardware_concurrency(), 2u, 4u);
    softwarePool_ = std::make_unique<ThreadPool>(workers);
}

WindowHandle Application::create(std::unique_ptr<ui::Widget> root, WindowConfig config, bool headless) {
    error_.clear();
    if (shuttingDown_ || !root) {
        error_ = "A live application and widget root are required";
        return {};
    }
    if (!resources_) resources_ = systemFont();
    if (!resources_) {
        error_ = "No usable UI font";
        return {};
    }
    const bool visible = std::exchange(config.visible, false);
    const auto h = headless ? windows_.createHeadless(config) : windows_.createNative(config);
    auto* win = windows_.get(h);
    if (!win) {
        error_ = "Window creation failed";
        return {};
    }
    auto s = std::shared_ptr<WindowSession>(new WindowSession(
        *win, std::move(root), resources_, loop_, config, headless));
    if (!s->presenter_) {
        error_ = "Presenter creation failed";
        windows_.close(h);
        return {};
    }
    ensureSoftwarePool();
    s->presenter_->setSoftwareThreadPool(softwarePool_.get());
    connect(h, s);
    if (!headless) s->attachAccessibility(loop_, s);
    if (visible) s->show();
    return h;
}

void Application::connect(WindowHandle h, const std::shared_ptr<WindowSession>& s) {
    if (h.index >= sessions_.size()) sessions_.resize(std::size_t(h.index) + 1);
    s->self_ = s;
    s->context_.windowGeneration = nextGeneration_++;
    sessions_[h.index] = s;
    auto* win = windows_.get(h);
    const std::weak_ptr<WindowSession> weak = s;
    win->setCloseInterceptor([weak] {
        auto session = weak.lock();
        if (!session) return true;
        auto ask = session->onCloseRequested;
        return !ask || ask();
    });
    win->setEventCallback([this, h, weak](const InputEvent& e) {
        auto session = weak.lock();
        if (!session) return;
        if (std::holds_alternative<CloseEvent>(e)) return retire(h);
        session->input(e);
    });
    win->setPlatformEventCallback([weak](const PlatformEvent& e) {
        if (auto session = weak.lock()) session->platform(e);
    });
}

void Application::retire(WindowHandle h) {
    if (auto s = std::move(sessions_[h.index])) s->detach();
}

WindowSession* Application::session(WindowHandle h) const noexcept {
    auto* window = windows_.get(h);
    if (!window || window->isClosed() || h.index >= sessions_.size()) return nullptr;
    return sessions_[h.index].get();
}

bool Application::close(WindowHandle h) { return windows_.close(h); }

void Application::run() {
    if (!windows_.topLevelCount()) return;
    windows_.quitOnLastWindowClosed(true);
    loop_.run();
    windows_.quitOnLastWindowClosed(false);
}

} // namespace nuski::app
