// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/ui/ui_context.h>
#include <nuski/window/window_manager.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace nuski { class ThreadPool; }
namespace nuski::gpu { class HybridPresenter; }
namespace nuski::a11y { class PlatformA11y; }

namespace nuski::app {

struct FrameReport {
    window::PresentResult result;
    double renderUs{}, presentUs{};
    std::size_t primitives{};
};

// Borrowed on the loop thread until the final CloseEvent or Application teardown.
// The session owns the native callback slots. Use these hooks for application code.
class WindowSession final {
public:
    ~WindowSession();
    WindowSession(const WindowSession&) = delete;
    WindowSession& operator=(const WindowSession&) = delete;

    ui::Widget& root() const noexcept { return *root_; }
    ui::UiContext& context() noexcept { return context_; }
    void show();
    void hide();
    void requestFrame();
    void wakeTick();
    std::function<bool()> onCloseRequested;
    std::function<void()> onClosing;
    std::function<void(const FrameReport&)> onFrame;
    std::function<void(const ThemeTokens&)> onThemeChanged;
    std::function<bool(double dtSeconds)> onTick;

private:
    friend class Application;
    WindowSession(window::Window&, std::unique_ptr<ui::Widget>, std::shared_ptr<ui::TextResources>,
                  EventLoop&, const window::WindowConfig&, bool headless);
    void attachAccessibility(EventLoop&, const std::weak_ptr<WindowSession>&);
    void input(const window::InputEvent&);
    void platform(const window::PlatformEvent&);
    void paint();
    FrameReport render();
    void detach();
    bool canPaint() const noexcept;
    bool isExposedWindow() const noexcept;
    int tickIntervalMs() const noexcept;
    double computeTickDt() noexcept;
    void runTick();
    void scheduleTick();
    void cancelTickTimer() noexcept;
    void onTickTimer();
    struct Redraw;
    std::unique_ptr<Redraw> redraw_;
    void cancelRedraw() noexcept;
    void notifyFrame(const FrameReport&);

    ui::UiContext context_;
    std::unique_ptr<ui::Widget> root_;
    std::unique_ptr<gpu::HybridPresenter> presenter_;
    std::unique_ptr<a11y::PlatformA11y> accessibility_;
    gfx::DrawList frame_;
    bool painting_{};
    WeakRef<ui::Widget> resumeFocus_;
    EventLoop& loop_;
    bool headless_{};
    std::weak_ptr<WindowSession> self_;
    EventLoop::TimerId tickTimerId_{};
    bool tickAwake_{true};
    bool hasLastTick_{};
    Clock::Time lastHeadlessTick_{};
    std::chrono::steady_clock::time_point lastLiveTick_{};
};

// Passing an explicit WindowConfig always respects its renderer, including HybridAuto.
[[nodiscard]] window::WindowConfig defaultWindowConfig();

class Application final {
public:
    Application();
    explicit Application(EventLoop& borrowed);
    ~Application();
    Application(const Application&) = delete;
    Application& operator=(const Application&) = delete;

    EventLoop& loop() const noexcept { return loop_; }
    // Set before creating windows to use a bundled font or a deterministic test face.
    bool setFont(gfx::FontFace font);
    [[nodiscard]] window::WindowHandle createWindow(std::unique_ptr<ui::Widget> root,
                                                    window::WindowConfig config = defaultWindowConfig());
    [[nodiscard]] window::WindowHandle createHeadless(std::unique_ptr<ui::Widget> root,
                                                      window::WindowConfig config = {});
    [[nodiscard]] WindowSession* session(window::WindowHandle) const noexcept;
    [[nodiscard]] const std::string& lastError() const noexcept { return error_; }
    bool close(window::WindowHandle);
    void run();

private:
    void ensureSoftwarePool();
    window::WindowHandle create(std::unique_ptr<ui::Widget>, window::WindowConfig, bool headless);
    void connect(window::WindowHandle, const std::shared_ptr<WindowSession>&);
    void retire(window::WindowHandle);
    std::unique_ptr<EventLoop> owned_;
    EventLoop& loop_;
    window::WindowManager windows_;
    std::shared_ptr<ui::TextResources> resources_;
    std::unique_ptr<ThreadPool> softwarePool_;
    std::vector<std::shared_ptr<WindowSession>> sessions_;
    std::string error_;
    std::uint64_t nextGeneration_{1};
    bool shuttingDown_{};
};

} // namespace nuski::app
