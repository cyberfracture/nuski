#include <nuski/window/window.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <unordered_map>

namespace nuski::window::detail {

void registerSurface(NativeSurfaceHandle, WeakRef<Window>);

inline float validScale(float scale) {
    return std::isfinite(scale) && scale > 0 ? scale : 1.f;
}

inline unsigned pixels(unsigned logical, float scale) {
    const double value = std::round(double(logical) * validScale(scale));
    return value > UINT32_MAX ? 0 : unsigned(value);
}

struct PixelRect {
    unsigned x{}, y{}, width{}, height{};
    bool empty() const noexcept { return width == 0 || height == 0; }
};

inline PixelRect clampDamage(gfx::RectF r, unsigned w, unsigned h) {
    if (r.empty() || !std::isfinite(r.x) || !std::isfinite(r.y) ||
        !std::isfinite(r.width) || !std::isfinite(r.height))
        return {};
    const double x0 = std::clamp(std::floor(double(r.x)), 0.0, double(w));
    const double y0 = std::clamp(std::floor(double(r.y)), 0.0, double(h));
    const double x1 = std::clamp(std::ceil(double(r.x) + double(r.width)), 0.0, double(w));
    const double y1 = std::clamp(std::ceil(double(r.y) + double(r.height)), 0.0, double(h));
    if (x1 <= x0 || y1 <= y0) return {};
    return {unsigned(x0), unsigned(y0), unsigned(x1 - x0), unsigned(y1 - y0)};
}

inline void copyPixelRect(std::uint8_t* dst, const std::uint8_t* src,
                          unsigned strideBytes, PixelRect r) {
    const std::size_t rowBytes = std::size_t(r.width) * 4;
    const std::size_t xOff = std::size_t(r.x) * 4;
    for (unsigned row = r.y; row < r.y + r.height; ++row) {
        const std::size_t off = std::size_t(row) * strideBytes + xOff;
        std::memcpy(dst + off, src + off, rowBytes);
    }
}

// All registration and destruction happens on the event loop thread.
template<class Session>
std::shared_ptr<Session> sessionFor(EventLoop& loop) {
    static thread_local std::unordered_map<EventLoop*, std::weak_ptr<Session>> sessions;
    std::erase_if(sessions, [](const auto& entry) { return entry.second.expired(); });
    auto& current = sessions[&loop];
    if (auto session = current.lock()) return session;
    auto session = std::make_shared<Session>(loop);
    if (!session->init()) return {};
    current = session;
    return session;
}

inline gfx::RectF popupAnchor(const PopupConfig& config) {
    if (!config.anchorRect.empty()) return config.anchorRect;
    return {float(config.x), float(config.y), 0, 0};
}

inline bool validPopup(const PopupConfig& config) {
    if (!config.width || !config.height) return false;
    if (config.width > INT32_MAX || config.height > INT32_MAX) return false;
    const auto anchor = popupAnchor(config);
    return std::isfinite(anchor.right()) && std::isfinite(anchor.bottom());
}

inline gfx::RectF placePopup(const PopupConfig& config, gfx::RectF area) {
    return solvePopupPlacement(popupAnchor(config), {float(config.width), float(config.height)},
                               area, config.flipX, config.flipY);
}

// Shared, platform-independent Window implementation. Native event sources queue
// callbacks so client code can destroy a window without unwinding a native dispatch.
class HeadlessWindow : public Window, public WeakAnchor {
public:
    explicit HeadlessWindow(const WindowConfig& config, EventLoop* loop = nullptr)
        : config_(config), loop_(loop) {
        resize({config.width, config.height, 0, 0, config.scale});
    }
    ~HeadlessWindow() override {
        detachLifetime();
        dismissChildren();
    }

    std::optional<gfx::RectF> popupRect() const noexcept override { return popupRect_; }
    bool configuredForDisplay() const noexcept { return ready_; }
    std::function<void()> onConfigured, onClosed;

    std::unique_ptr<Window> addPopup(const PopupConfig& config, EventLoop& loop) const {
        if (closed_ || (loop_ && loop_ != &loop) || !validPopup(config)) return {};
        WindowConfig c;
        c.width = config.width;
        c.height = config.height;
        c.minWidth = c.minHeight = 1;
        c.scale = scale();
        c.decorated = c.resizable = false;
        auto child = makePopup(c, config, loop);
        if (!child || closed_) return {};
        std::erase_if(children_, [](const auto& ref) { return !ref.alive(); });
        children_.emplace_back(*child);
        return child;
    }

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
        if (state_.minimized) state_.minimized = false;
        requestFrame();
    }
    void hide() override { config_.visible = false; }
    void close() override { injectEvent(CloseEvent{}); }
    bool isClosed() const noexcept override { return closed_; }

    void minimize() override {
        if (closed_) return;
        auto next = state_;
        next.minimized = true;
        emitWindowState(next);
    }
    void setMaximized(bool maximized) override {
        if (closed_) return;
        auto next = state_;
        next.maximized = maximized;
        if (maximized) next.minimized = false;
        emitWindowState(next);
    }
    void setFullscreen(bool fullscreen) override {
        if (closed_) return;
        auto next = state_;
        next.fullscreen = fullscreen;
        if (fullscreen) next.minimized = false;
        emitWindowState(next);
    }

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
            dismissChildren();
            hide();
            // Queue retirement behind the final user callback, independently
            // of whether the application has installed or replaced it.
            if (onClosed) {
                deliver(event);
                return onClosed();
            }
        }
        deliver(event);
    }

    void setPlatformEventCallback(PlatformEventCallback callback) override {
        platformCallback_ = std::move(callback);
    }
    void injectPlatformEvent(const PlatformEvent& event) override {
        if (closed_) return;
        deliverPlatform(event);
    }

    bool commitSoftwarePixels(std::span<const std::uint8_t> bytes, unsigned w, unsigned h) override {
        return commitSoftwarePixels(bytes, w, h, {});
    }
    bool commitSoftwarePixels(std::span<const std::uint8_t> bytes, unsigned w, unsigned h,
                              std::span<const gfx::RectF> damage) override {
        if (!validFrame(bytes, w, h)) return false;
        if (damage.empty() || framebuffer_.size() != bytes.size()) {
            framebuffer_.assign(bytes.begin(), bytes.end());
            return true;
        }
        for (const auto& rect : damage) {
            const auto r = clampDamage(rect, w, h);
            if (!r.empty()) copyPixelRect(framebuffer_.data(), bytes.data(), w * 4, r);
        }
        return true;
    }

protected:
    virtual std::unique_ptr<HeadlessWindow> makePopup(const WindowConfig& c,
                                                      const PopupConfig& config,
                                                      EventLoop& loop) const {
        auto child = std::make_unique<HeadlessWindow>(c, &loop);
        child->popupRect_ = placePopup(config, {0, 0, float(logicalWidth()), float(logicalHeight())});
        return child;
    }

    void dismissChildren() {
        // Native popup stacks (notably xdg_popup) unwind newest first.
        while (!children_.empty()) {
            auto child = children_.back();
            children_.pop_back();
            child.invoke([](HeadlessWindow& w) { w.close(); });
        }
    }

    std::optional<gfx::RectF> popupRect_;
    bool ready_{true};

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

    void emitWindowState(WindowStateEvent next) {
        if (state_.minimized == next.minimized && state_.maximized == next.maximized &&
            state_.fullscreen == next.fullscreen)
            return;
        state_ = next;
        injectPlatformEvent(state_);
    }

    void deliver(const InputEvent& event) {
        if (!callback_) return;
        if (!loop_) return EventCallback(callback_)(event);
        loop_->post(WeakRef<HeadlessWindow>(*this), [event](HeadlessWindow& w) {
            if (auto fn = w.callback_) fn(event);
        });
    }

    void deliverPlatform(const PlatformEvent& event) {
        if (!platformCallback_) return;
        if (!loop_) return PlatformEventCallback(platformCallback_)(event);
        loop_->post(WeakRef<HeadlessWindow>(*this), [event](HeadlessWindow& w) {
            if (auto fn = w.platformCallback_) fn(event);
        });
    }

    WindowConfig config_;
    EventLoop* loop_;
    NativeSurfaceHandle handle_;
    CursorShape cursor_{};
    gfx::RectF ime_{};
    std::string clipboard_;
    WindowStateEvent state_{};

private:
    mutable std::vector<WeakRef<HeadlessWindow>> children_;
    EventCallback callback_;
    PlatformEventCallback platformCallback_;
    bool closed_{}, framePending_{};
    std::vector<std::uint8_t> framebuffer_;
};

} // namespace nuski::window::detail

// The platform translation units include the private base above. Only this
// translation unit emits the public headless factory.
#ifndef NUSKI_WINDOW_BASE_ONLY
namespace nuski::window {
namespace {
float placeAxis(float start, float alternate, float extent, float low, float high, bool flip) {
    const float last = std::max(low, high - extent);
    if (flip && (start < low || start > last) && alternate >= low && alternate <= last)
        return alternate;
    return std::clamp(start, low, last);
}
} // namespace

gfx::RectF solvePopupPlacement(gfx::RectF anchor, gfx::SizeF size, gfx::RectF area,
                               bool flipX, bool flipY) noexcept {
    const auto x = placeAxis(anchor.x, anchor.right() - size.width, size.width,
                             area.x, area.right(), flipX);
    const auto y = placeAxis(anchor.bottom(), anchor.y - size.height, size.height,
                             area.y, area.bottom(), flipY);
    return {x, y, size.width, size.height};
}

std::unique_ptr<Window> Window::createPopup(const Window& parent, const PopupConfig& config,
                                            EventLoop& loop) {
    auto* owner = dynamic_cast<const detail::HeadlessWindow*>(&parent);
    return owner ? owner->addPopup(config, loop) : nullptr;
}
std::unique_ptr<Window> Window::createHeadlessPopup(const Window& parent, const PopupConfig& config,
                                                    EventLoop& loop) {
    if (parent.surfaceHandle().kind != SurfaceKind::Headless) return {};
    return createPopup(parent, config, loop);
}
std::unique_ptr<Window> Window::createHeadless(const WindowConfig& config) {
    return std::make_unique<detail::HeadlessWindow>(config);
}
std::unique_ptr<Window> Window::createHeadless(const WindowConfig& config, EventLoop& loop) {
    return std::make_unique<detail::HeadlessWindow>(config, &loop);
}
} // namespace nuski::window
#endif
