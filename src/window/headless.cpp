#include <nuski/window/window.h>

#include <cmath>
#include <limits>

namespace nuski::window::detail {

void registerSurface(NativeSurfaceHandle, WeakRef<Window>);

inline float validScale(float scale) {
    return std::isfinite(scale) && scale > 0 ? scale : 1.f;
}

inline unsigned pixels(unsigned logical, float scale) {
    const double value = std::round(double(logical) * validScale(scale));
    return value > UINT32_MAX ? 0 : unsigned(value);
}

// Shared, platform-independent Window implementation. Native event sources queue
// callbacks so client code can destroy a window without unwinding a native dispatch.
class HeadlessWindow : public Window, public WeakAnchor {
public:
    explicit HeadlessWindow(const WindowConfig& config, EventLoop* loop = nullptr)
        : config_(config), loop_(loop) {
        resize({config.width, config.height, 0, 0, config.scale});
    }
    ~HeadlessWindow() override { detachLifetime(); }

    NativeSurfaceHandle surfaceHandle() const noexcept override { return handle_; }
    unsigned logicalWidth() const noexcept override { return config_.width; }
    unsigned logicalHeight() const noexcept override { return config_.height; }
    unsigned physicalWidth() const noexcept override { return handle_.widthPx; }
    unsigned physicalHeight() const noexcept override { return handle_.heightPx; }
    float scale() const noexcept override { return handle_.scale; }

    void setTitle(std::string_view title) override { config_.title = title; }
    void setCursor(CursorShape shape) override { cursor_ = shape; }
    void setImeCursorRect(gfx::RectF rect) override { ime_ = rect; }
    void show() override {
        if (closed_) return;
        config_.visible = true;
        requestFrame();
    }
    void hide() override { config_.visible = false; }
    void close() override { injectEvent(CloseEvent{}); }
    bool isClosed() const noexcept override { return closed_; }

    void requestFrame() override {
        if (closed_ || !config_.visible || framePending_) return;
        if (!loop_) return injectEvent(PaintEvent{});
        framePending_ = loop_->post(WeakRef<HeadlessWindow>(*this), [](HeadlessWindow& w) {
            w.framePending_ = false;
            if (w.config_.visible) w.injectEvent(PaintEvent{});
        });
    }

    void activate(std::string_view) override { injectEvent(FocusEvent{true}); }
    void requestActivationToken(std::string_view, std::function<void(std::string)> cb) override {
        if (cb) cb({});
    }

    void setClipboardText(std::string_view text) override { clipboard_ = text; }
    std::string clipboardText() const override { return clipboard_; }

    void setEventCallback(EventCallback callback) override { callback_ = std::move(callback); }
    void injectEvent(const InputEvent& event) override {
        if (closed_) return;
        if (auto* size = std::get_if<ResizeEvent>(&event)) {
            resize(*size);
            return deliver(currentSize());
        }
        if (std::holds_alternative<CloseEvent>(event)) {
            closed_ = true;
            hide();
        }
        deliver(event);
    }

    bool commitSoftwarePixels(std::span<const std::uint8_t> bytes, unsigned w, unsigned h) override {
        if (!validFrame(bytes, w, h)) return false;
        framebuffer_.assign(bytes.begin(), bytes.end());
        return true;
    }

protected:
    void attach(SurfaceKind kind, void* display, void* surface, unsigned id = 0) {
        handle_.kind = kind;
        handle_.display = display;
        handle_.surface = surface;
        handle_.windowId = id;
        registerSurface(handle_, WeakRef<Window>(*this, *this));
    }

    bool validFrame(std::span<const std::uint8_t> bytes, unsigned w, unsigned h) const {
        return !closed_ && w && h && w == physicalWidth() && h == physicalHeight()
            && w <= INT32_MAX / 4 / h && bytes.size() == std::size_t(w) * h * 4;
    }

    void resize(ResizeEvent size) {
        config_.width = size.logicalWidth;
        config_.height = size.logicalHeight;
        handle_.scale = config_.scale = validScale(size.scale);
        handle_.widthPx = size.physicalWidth ? size.physicalWidth : pixels(logicalWidth(), scale());
        handle_.heightPx = size.physicalHeight ? size.physicalHeight : pixels(logicalHeight(), scale());
        framebuffer_.clear();
    }

    ResizeEvent currentSize() const {
        return {logicalWidth(), logicalHeight(), physicalWidth(), physicalHeight(), scale()};
    }

    void deliver(const InputEvent& event) {
        if (!callback_) return;
        if (!loop_) return EventCallback(callback_)(event);
        loop_->post(WeakRef<HeadlessWindow>(*this), [event](HeadlessWindow& w) {
            if (auto fn = w.callback_) fn(event);
        });
    }

    WindowConfig config_;
    EventLoop* loop_;
    NativeSurfaceHandle handle_;
    CursorShape cursor_{};
    gfx::RectF ime_{};
    std::string clipboard_;

private:
    EventCallback callback_;
    bool closed_{}, framePending_{};
    std::vector<std::uint8_t> framebuffer_;
};

} // namespace nuski::window::detail

// The platform translation units include the private base above. Only this
// translation unit emits the public headless factory.
#ifndef NUSKI_WINDOW_BASE_ONLY
namespace nuski::window {
std::unique_ptr<Window> Window::createHeadless(const WindowConfig& config) {
    return std::make_unique<detail::HeadlessWindow>(config);
}
} // namespace nuski::window
#endif
