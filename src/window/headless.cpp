// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "window_base.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>

namespace nuski::window::detail {

void registerSurface(NativeSurfaceHandle, WeakRef<Window>);

float validScale(float scale) {
    if (!std::isfinite(scale) || scale <= 0.f) return 1.f;
    return std::clamp(scale, 0.25f, 16.0f);
}

unsigned pixels(unsigned logical, float scale) {
    if (logical == 0u) return 0u;
    const double value = std::round(double(logical) * double(validScale(scale)));
    if (!std::isfinite(value) || value < 1.0) return 1u;
    return value >= double(UINT32_MAX) ? UINT32_MAX : unsigned(value);
}

unsigned logicalFromPhysical(unsigned physical, float scale) {
    if (physical == 0u) return 0u;
    const double value = std::round(double(physical) / double(validScale(scale)));
    if (!std::isfinite(value) || value < 1.0) return 1u;
    return value >= double(UINT32_MAX) ? UINT32_MAX : unsigned(value);
}

PixelRect clampDamage(gfx::RectF r, unsigned w, unsigned h) {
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

void copyPixelRect(std::uint8_t* dst, const std::uint8_t* src,
                   unsigned strideBytes, PixelRect r) {
    const std::size_t rowBytes = std::size_t(r.width) * 4;
    const std::size_t xOff = std::size_t(r.x) * 4;
    for (unsigned row = r.y; row < r.y + r.height; ++row) {
        const std::size_t off = std::size_t(row) * strideBytes + xOff;
        std::memcpy(dst + off, src + off, rowBytes);
    }
}

gfx::RectF popupAnchor(const PopupConfig& config) {
    if (!config.anchorRect.empty()) return config.anchorRect;
    return {float(config.x), float(config.y), 0, 0};
}

static bool validPopup(const PopupConfig& config) {
    if (!config.width || !config.height) return false;
    if (config.width > INT32_MAX || config.height > INT32_MAX) return false;
    const auto anchor = popupAnchor(config);
    return std::isfinite(anchor.right()) && std::isfinite(anchor.bottom());
}

gfx::RectF placePopup(const PopupConfig& config, gfx::RectF area) {
    return solvePopupPlacement(popupAnchor(config), {float(config.width), float(config.height)},
                               area, config.flipX, config.flipY);
}

WindowBase::WindowBase(const WindowConfig& config, EventLoop* loop)
    : config_(config), loop_(loop),
      decorationMode_(config.decorated ? WindowDecorationMode::Client : WindowDecorationMode::None) {
    resize({config.width, config.height, 0, 0, config.scale});
}

WindowBase::~WindowBase() {
    wipeClipboard();
    detachLifetime();
    dismissChildren();
}

bool WindowBase::isExposed() const noexcept {
    return isVisible() && ready_ && !state_.minimized && physicalWidth() && physicalHeight();
}

std::unique_ptr<Window> WindowBase::addPopup(const PopupConfig& config, EventLoop& loop) const {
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

void WindowBase::show() {
    if (closed_) return;
    config_.visible = true;
    if (state_.minimized) state_.minimized = false;
    notifyVisible();
    requestFrame();
}

void WindowBase::setCloseInterceptor(CloseInterceptor callback) {
    interceptor_ = callback ? std::make_shared<CloseInterceptor>(std::move(callback)) : nullptr;
}

// Also used for irreversible native surface loss and parent teardown.
void WindowBase::finishClose() {
    if (closed_) return;
    closed_ = true;
    dismissChildren();
    hide();
    // Queue retirement behind the final user callback. An immediate
    // callback on a standalone window may destroy the window.
    auto retire = onClosed;
    deliver(InputEvent{CloseEvent{}}, &WindowBase::callback_);
    if (retire) retire();
}

void WindowBase::minimize() {
    if (closed_) return;
    auto next = state_;
    next.minimized = true;
    emitWindowState(next);
}

void WindowBase::setMaximized(bool maximized) {
    if (closed_) return;
    auto next = state_;
    next.maximized = maximized;
    if (maximized) next.minimized = false;
    emitWindowState(next);
}

void WindowBase::setFullscreen(bool fullscreen) {
    if (closed_) return;
    auto next = state_;
    next.fullscreen = fullscreen;
    if (fullscreen) next.minimized = false;
    emitWindowState(next);
}

void WindowBase::requestFrame() {
    if (closed_ || !config_.visible || framePending_) return;
    if (!loop_) return injectEvent(PaintEvent{});
    // A synchronous wake hook may already have dispatched the post when post() returns.
    framePending_ = true;
    const bool posted = loop_->post(WeakRef<WindowBase>(*this), [](WindowBase& w) {
        w.framePending_ = false;
        if (w.config_.visible) w.injectEvent(PaintEvent{});
    });
    if (!posted) framePending_ = false;
}

void WindowBase::requestActivationToken(std::string_view, std::function<void(std::string)> cb) {
    if (cb) cb({});
}

void WindowBase::setClipboardText(std::string_view text) {
    wipeClipboard();
    clipboard_ = text;
    ownsClipboard_ = true;
    advanceClipboardToken(clipboardToken_);
}

void WindowBase::setClipboardImage(const gfx::Image& image) {
    if (!image.width || !image.height || image.width > SIZE_MAX / 4 / image.height ||
        image.pixels.size() != std::size_t(image.width) * image.height * 4) return;
    wipeClipboard();
    clipboardImage_ = image;
    ownsClipboard_ = true;
    advanceClipboardToken(clipboardToken_);
}

bool WindowBase::ownsClipboard(std::uint64_t expectedToken) const {
    return expectedToken != 0 && ownsClipboard_ && expectedToken == clipboardToken_;
}

bool WindowBase::clearClipboard(std::uint64_t expectedToken) {
    if (!ownsClipboard(expectedToken)) return false;
    wipeClipboard();
    advanceClipboardToken(clipboardToken_);
    return true;
}

void WindowBase::setEventCallback(EventCallback callback) {
    callback_ = callback ? std::make_shared<EventCallback>(std::move(callback)) : nullptr;
}

void WindowBase::setPlatformEventCallback(PlatformEventCallback callback) {
    platformCallback_ = callback ? std::make_shared<PlatformEventCallback>(std::move(callback)) : nullptr;
}

template<class Event, class Callback>
void WindowBase::deliver(const Event& event, std::shared_ptr<Callback> WindowBase::*slot) {
    // Keep the active callable alive if it replaces itself or closes the window.
    auto fn = this->*slot;
    if (!fn) return;
    if (!loop_) return (*fn)(event);
    loop_->post(WeakRef<WindowBase>(*this), [event, slot](WindowBase& w) {
        if (auto current = w.*slot) (*current)(event);
    });
}

void WindowBase::injectEvent(const InputEvent& event) {
    if (closed_) return;
    if (auto* size = std::get_if<ResizeEvent>(&event)) {
        resize(*size);
        return deliver(InputEvent{currentSize()}, &WindowBase::callback_);
    }
    if (std::holds_alternative<CloseEvent>(event)) return requestClose();
    deliver(event, &WindowBase::callback_);
}

void WindowBase::injectPlatformEvent(const PlatformEvent& event) {
    if (closed_) return;
    if (auto* state = std::get_if<WindowStateEvent>(&event)) state_ = *state;
    deliver(event, &WindowBase::platformCallback_);
}

bool WindowBase::commitSoftwarePixels(std::span<const std::uint8_t> bytes, unsigned w, unsigned h) {
    return commitSoftwarePixels(bytes, w, h, {});
}

bool WindowBase::commitSoftwarePixels(std::span<const std::uint8_t> bytes, unsigned w, unsigned h,
                                      std::span<const gfx::RectF> damage) {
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

std::unique_ptr<WindowBase> WindowBase::makePopup(const WindowConfig& c,
                                                  const PopupConfig& config,
                                                  EventLoop& loop) const {
    auto child = std::make_unique<WindowBase>(c, &loop);
    child->popupRect_ = placePopup(config, {0, 0, float(logicalWidth()), float(logicalHeight())});
    return child;
}

void WindowBase::dismissChildren() {
    // Native popup stacks (notably xdg_popup) unwind newest first.
    while (!children_.empty()) {
        auto child = children_.back();
        children_.pop_back();
        child.invoke([](WindowBase& w) { w.finishClose(); });
    }
}

void WindowBase::attach(SurfaceKind kind, void* display, void* surface, unsigned id) {
    handle_.kind = kind;
    handle_.display = display;
    handle_.surface = surface;
    handle_.windowId = id;
    registerSurface(handle_, WeakRef<Window>(*this, *this));
}

bool WindowBase::validFrame(std::span<const std::uint8_t> bytes, unsigned w, unsigned h) const {
    return !closed_ && w && h && w == physicalWidth() && h == physicalHeight()
        && w <= INT32_MAX / 4 / h && bytes.size() == std::size_t(w) * h * 4;
}

void WindowBase::notifyVisible() {
    if (ready_ && config_.visible && onConfigured) onConfigured();
}

void WindowBase::resize(ResizeEvent size) {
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

ResizeEvent WindowBase::currentSize() const {
    return {logicalWidth(), logicalHeight(), physicalWidth(), physicalHeight(), scale()};
}

void WindowBase::emitWindowState(WindowStateEvent next) {
    if (state_.minimized == next.minimized && state_.maximized == next.maximized &&
        state_.fullscreen == next.fullscreen)
        return;
    injectPlatformEvent(next);
}

void WindowBase::wipeClipboard() noexcept {
    ownsClipboard_ = false;
    wipeString(clipboard_);
    if (clipboardImage_) {
        auto& pixels = clipboardImage_->pixels;
        wipeBytes(pixels.data(), pixels.size());
        clipboardImage_.reset();
    }
}

void WindowBase::requestClose() {
    if (checkingClose_) return;
    // Keep a mutable callable alive even if it replaces itself.
    auto callback = interceptor_;
    if (!callback) return finishClose();
    const WeakRef<WindowBase> self(*this);
    checkingClose_ = true;
    bool allow = false;
    try {
        allow = (*callback)();
    } catch (...) {
        // Never unwind through a native dispatcher. Treat failure as a veto.
    }
    self.invoke([allow](WindowBase& w) {
        w.checkingClose_ = false;
        if (allow) w.finishClose();
    });
}

} // namespace nuski::window::detail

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
    auto* owner = dynamic_cast<const detail::WindowBase*>(&parent);
    return owner ? owner->addPopup(config, loop) : nullptr;
}
std::unique_ptr<Window> Window::createHeadlessPopup(const Window& parent, const PopupConfig& config,
                                                    EventLoop& loop) {
    if (parent.surfaceHandle().kind != SurfaceKind::Headless) return {};
    return createPopup(parent, config, loop);
}
std::unique_ptr<Window> Window::createHeadless(const WindowConfig& config) {
    return std::make_unique<detail::WindowBase>(config);
}
std::unique_ptr<Window> Window::createHeadless(const WindowConfig& config, EventLoop& loop) {
    return std::make_unique<detail::WindowBase>(config, &loop);
}
} // namespace nuski::window
