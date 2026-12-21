// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/window/window.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <unordered_map>

namespace nuski::window::detail {

void registerSurface(NativeSurfaceHandle, WeakRef<Window>);

inline void advanceClipboardToken(std::uint64_t& token) noexcept {
    if (++token == 0) ++token;
}

template<class Buffer>
struct ClipboardWipe {
    Buffer& buffer;
    ~ClipboardWipe() { wipeBytes(buffer.data(), buffer.size() * sizeof(typename Buffer::value_type)); }
};

inline float validScale(float scale) {
    if (!std::isfinite(scale) || scale <= 0.f) return 1.f;
    return std::clamp(scale, 0.25f, 16.0f);
}

inline unsigned pixels(unsigned logical, float scale) {
    if (logical == 0u) return 0u;
    const double value = std::round(double(logical) * double(validScale(scale)));
    if (!std::isfinite(value) || value < 1.0) return 1u;
    return value >= double(UINT32_MAX) ? UINT32_MAX : unsigned(value);
}

inline unsigned logicalFromPhysical(unsigned physical, float scale) {
    if (physical == 0u) return 0u;
    const double value = std::round(double(physical) / double(validScale(scale)));
    if (!std::isfinite(value) || value < 1.0) return 1u;
    return value >= double(UINT32_MAX) ? UINT32_MAX : unsigned(value);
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
        : config_(config), loop_(loop),
          decorationMode_(config.decorated ? WindowDecorationMode::Client : WindowDecorationMode::None) {
        resize({config.width, config.height, 0, 0, config.scale});
    }
    ~HeadlessWindow() override {
        wipeClipboard();
        detachLifetime();
        dismissChildren();
    }

    std::optional<gfx::RectF> popupRect() const noexcept override { return popupRect_; }
    bool configuredForDisplay() const noexcept { return ready_; }
    bool isVisible() const noexcept override { return !closed_ && config_.visible; }
    bool isExposed() const noexcept override {
        return isVisible() && ready_ && !state_.minimized && physicalWidth() && physicalHeight();
    }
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
    WindowDecorationMode decorationMode() const noexcept override { return decorationMode_; }

    void setTitle(std::string_view title) override { config_.title = title; }
    void setIcon(std::span<const gfx::Image> icons) override {
        iconCount_ = std::count_if(icons.begin(), icons.end(), validIcon);
    }
    void setCursor(CursorShape shape) override { cursor_ = shape; }
    void setImeCursorRect(gfx::RectF rect) override { ime_ = rect; }
    void show() override {
        if (closed_) return;
        config_.visible = true;
        if (state_.minimized) state_.minimized = false;
        notifyVisible();
        requestFrame();
    }
    void hide() override { config_.visible = false; }
    void setCloseInterceptor(CloseInterceptor callback) override {
        interceptor_ = callback ? std::make_shared<CloseInterceptor>(std::move(callback)) : nullptr;
    }
    void close() override { injectEvent(CloseEvent{}); }
    bool isClosed() const noexcept override { return closed_; }

    // Also used for irreversible native surface loss and parent teardown.
    void finishClose() {
        if (closed_) return;
        closed_ = true;
        dismissChildren();
        hide();
        // Queue retirement behind the final user callback. An immediate
        // callback on a standalone window may destroy the window.
        auto retire = onClosed;
        deliver(CloseEvent{});
        if (retire) retire();
    }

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

    void setClipboardText(std::string_view text) override {
        wipeClipboard();
        clipboard_ = text;
        ownsClipboard_ = true;
        advanceClipboardToken(clipboardToken_);
    }
    std::string clipboardText() const override { return clipboard_; }
    std::optional<gfx::Image> clipboardImage() const override { return clipboardImage_; }
    void setClipboardImage(const gfx::Image& image) override {
        if (!image.width || !image.height || image.width > SIZE_MAX / 4 / image.height ||
            image.pixels.size() != std::size_t(image.width) * image.height * 4) return;
        wipeClipboard();
        clipboardImage_ = image;
        ownsClipboard_ = true;
        advanceClipboardToken(clipboardToken_);
    }
    std::uint64_t clipboardChangeToken() const override { return clipboardToken_; }
    bool ownsClipboard(std::uint64_t expectedToken) const override {
        return expectedToken != 0 && ownsClipboard_ && expectedToken == clipboardToken_;
    }
    bool clearClipboard(std::uint64_t expectedToken) override {
        if (!ownsClipboard(expectedToken)) return false;
        wipeClipboard();
        advanceClipboardToken(clipboardToken_);
        return true;
    }

    void setEventCallback(EventCallback callback) override { callback_ = std::move(callback); }
    void injectEvent(const InputEvent& event) override {
        if (closed_) return;
        if (auto* size = std::get_if<ResizeEvent>(&event)) {
            resize(*size);
            return deliver(currentSize());
        }
        if (std::holds_alternative<CloseEvent>(event)) return requestClose();
        deliver(event);
    }

    void setPlatformEventCallback(PlatformEventCallback callback) override {
        platformCallback_ = std::move(callback);
    }
    void injectPlatformEvent(const PlatformEvent& event) override {
        if (closed_) return;
        if (auto* state = std::get_if<WindowStateEvent>(&event)) state_ = *state;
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
            child.invoke([](HeadlessWindow& w) { w.finishClose(); });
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

    void notifyVisible() {
        if (ready_ && config_.visible && onConfigured) onConfigured();
    }

    void resize(ResizeEvent size) {
        const float nextScale = validScale(size.scale);
        const unsigned nextPhysW =
            size.physicalWidth ? size.physicalWidth : pixels(size.logicalWidth, nextScale);
        const unsigned nextPhysH =
            size.physicalHeight ? size.physicalHeight : pixels(size.logicalHeight, nextScale);
        const bool unchanged = config_.width == size.logicalWidth &&
                               config_.height == size.logicalHeight &&
                               handle_.widthPx == nextPhysW &&
                               handle_.heightPx == nextPhysH &&
                               handle_.scale == nextScale;
        config_.width = size.logicalWidth;
        config_.height = size.logicalHeight;
        handle_.scale = config_.scale = nextScale;
        handle_.widthPx = nextPhysW;
        handle_.heightPx = nextPhysH;
        if (!unchanged) framebuffer_.clear();
    }

    ResizeEvent currentSize() const {
        return {logicalWidth(), logicalHeight(), physicalWidth(), physicalHeight(), scale()};
    }

    void emitWindowState(WindowStateEvent next) {
        if (state_.minimized == next.minimized && state_.maximized == next.maximized &&
            state_.fullscreen == next.fullscreen)
            return;
        injectPlatformEvent(next);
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
    WindowDecorationMode decorationMode_;
    NativeSurfaceHandle handle_;
    CursorShape cursor_{};
    gfx::RectF ime_{};
    std::string clipboard_;
    std::uint64_t clipboardToken_{};
    bool ownsClipboard_{};
    WindowStateEvent state_{};

private:
    void wipeClipboard() noexcept {
        ownsClipboard_ = false;
        wipeString(clipboard_);
        if (clipboardImage_) {
            auto& pixels = clipboardImage_->pixels;
            wipeBytes(pixels.data(), pixels.size());
            clipboardImage_.reset();
        }
    }

    void requestClose() {
        if (checkingClose_) return;
        // Keep a mutable callable alive even if it replaces itself.
        auto callback = interceptor_;
        if (!callback) return finishClose();
        const WeakRef<HeadlessWindow> self(*this);
        checkingClose_ = true;
        bool allow = false;
        try {
            allow = (*callback)();
        } catch (...) {
            // Never unwind through a native dispatcher. Treat failure as a veto.
        }
        self.invoke([allow](HeadlessWindow& w) {
            w.checkingClose_ = false;
            if (allow) w.finishClose();
        });
    }

    std::shared_ptr<CloseInterceptor> interceptor_;
    bool checkingClose_{};
    std::size_t iconCount_{};
    std::optional<gfx::Image> clipboardImage_;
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
float finiteOr(float value, float fallback) noexcept {
    return std::isfinite(value) ? value : fallback;
}

float nonNegativeFinite(float value) noexcept {
    return (std::isfinite(value) && value > 0.f) ? value : 0.f;
}

float safeAdd(float a, float b, float fallback) noexcept {
    const double sum = double(a) + double(b);
    if (!std::isfinite(sum)) return fallback;
    const float result = static_cast<float>(sum);
    return std::isfinite(result) ? result : fallback;
}

float placeAxis(float start, float alternate, float extent, float low, float high, bool flip) noexcept {
    const float safeLow = finiteOr(low, 0.f);
    const float safeHigh = std::max(safeLow, finiteOr(high, safeLow));
    const float safeExtent = nonNegativeFinite(extent);
    const float last = std::max(safeLow, safeAdd(safeHigh, -safeExtent, safeLow));
    const float s = finiteOr(start, safeLow);
    const float alt = finiteOr(alternate, safeLow);
    if (flip && (s < safeLow || s > last) && alt >= safeLow && alt <= last) return alt;
    return std::clamp(s, safeLow, last);
}
} // namespace

gfx::RectF solvePopupPlacement(gfx::RectF anchor, gfx::SizeF size, gfx::RectF area,
                               bool flipX, bool flipY) noexcept {
    const float areaX = finiteOr(area.x, 0.f);
    const float areaY = finiteOr(area.y, 0.f);
    const float areaRight = safeAdd(areaX, nonNegativeFinite(area.width), areaX);
    const float areaBottom = safeAdd(areaY, nonNegativeFinite(area.height), areaY);
    const float w = nonNegativeFinite(size.width);
    const float h = nonNegativeFinite(size.height);
    const float ancX = finiteOr(anchor.x, areaX);
    const float ancY = finiteOr(anchor.y, areaY);
    const float ancRight = safeAdd(ancX, nonNegativeFinite(anchor.width), ancX);
    const float ancBottom = safeAdd(ancY, nonNegativeFinite(anchor.height), ancY);
    const float x = placeAxis(ancX, safeAdd(ancRight, -w, areaX), w, areaX, areaRight, flipX);
    const float y = placeAxis(ancBottom, safeAdd(ancY, -h, areaY), h, areaY, areaBottom, flipY);
    return {x, y, w, h};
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
