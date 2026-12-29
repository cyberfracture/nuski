// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "native_transfer.h"
#include <nuski/core/task_scope.h>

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
      decorationMode_(config.role != WindowRole::TopLevel || !config.decorated
                          ? WindowDecorationMode::None
                          : WindowDecorationMode::Client),
      normalWidth_(config.width), normalHeight_(config.height) {
    resize({config.width, config.height, 0, 0, config.scale});
}

WindowBase::~WindowBase() {
    stopTasks();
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
    WeakRef<WindowBase> self(*this);
    notifyVisible();
    if (self.alive()) requestFrame();
}

void WindowBase::setCloseInterceptor(CloseInterceptor callback) {
    interceptor_ = callback ? std::make_shared<CloseInterceptor>(std::move(callback)) : nullptr;
}

// Also used for irreversible native surface loss and parent teardown.
void WindowBase::finishClose() {
    if (closed_) return;
    closed_ = true;
    textClient_.reset();
    ++textBinding_;
    stopTasks();
    cancelPendingMove();
    WeakRef<WindowBase> self(*this);
    dismissChildren();
    if (!self.alive()) return;
    hide();
    // Hiding can synchronously cancel a drag whose callback releases the window.
    if (!self.alive()) return;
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
        if (w.closed_ || !w.config_.visible) return;
        if (auto current = w.callback_) (*current)(InputEvent{PaintEvent{}});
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
    // Allocate first so a failed copy leaves the previous offer intact.
    auto copy = image;
    wipeClipboard();
    clipboardImage_ = std::move(copy);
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

void WindowBase::cancelPendingMove() noexcept {
    if (pendingMove_) pendingMove_->active = false;
    pendingMove_.reset();
}

static bool isCoalescableMove(const PointerMoveEvent& move) noexcept {
    return move.x != -1e9f || move.y != -1e9f;
}

void WindowBase::dispatchCoalescedMove(const std::shared_ptr<CoalescedMove>& slot) {
    if (!slot->active) return;
    slot->active = false;
    if (pendingMove_ == slot) pendingMove_.reset();
    if (closed_) return;
    if (auto current = callback_) (*current)(InputEvent{slot->event});
}

void WindowBase::deliverMove(const PointerMoveEvent& move) {
    auto fn = callback_;
    if (!fn) return;
    if (!loop_) return (*fn)(InputEvent{move});
    if (pendingMove_ && pendingMove_->active) {
        pendingMove_->event = move;
        return;
    }
    auto slot = std::make_shared<CoalescedMove>(CoalescedMove{move, true});
    pendingMove_ = slot;
    const bool posted = loop_->post(WeakRef<WindowBase>(*this),
                                    [slot](WindowBase& w) { w.dispatchCoalescedMove(slot); });
    if (!posted && pendingMove_ == slot) cancelPendingMove();
}

template<class Event, class Callback>
void WindowBase::deliver(const Event& event, std::shared_ptr<Callback> WindowBase::*slot) {
    sealPendingMove();
    // Keep the active callable alive if it replaces itself or closes the window.
    auto fn = this->*slot;
    if (!fn) return;
    if (!loop_) return (*fn)(event);
    loop_->post(WeakRef<WindowBase>(*this), [event, slot](WindowBase& w) {
        if (auto current = w.*slot) (*current)(event);
    });
}

static bool orderedTextEvent(const InputEvent& event, const WindowBase& window) {
    // A dead editor must not swallow the next Tab or application shortcut.
    if (auto* key = std::get_if<KeyEvent>(&event))
        return key->pressed && window.hasTextInputClient() &&
               (!key->text.empty() || window.textInputContext().has_value());
    return std::holds_alternative<TextInputEvent>(event) || std::holds_alternative<ImePreeditEvent>(event);
}

void WindowBase::injectEvent(const InputEvent& event) {
    if (closed_) return;
    if (orderedTextEvent(event, *this)) {
        return enqueueText([event](WindowBase& w, const TextInputToken*) {
            auto current = w.callback_;
            if (!current) return false;
            (*current)(event);
            // Escape can end a composition. Its revision invalidates an IME
            // result that was already queued in the same native event pump.
            auto* key = std::get_if<KeyEvent>(&event);
            return !key || key->key != Key::Escape;
        });
    }
    if (auto* move = std::get_if<PointerMoveEvent>(&event); move && isCoalescableMove(*move)) {
        return deliverMove(*move);
    }
    if (auto* size = std::get_if<ResizeEvent>(&event)) {
        resize(*size);
        return deliver(InputEvent{currentSize()}, &WindowBase::callback_);
    }
    if (std::holds_alternative<CloseEvent>(event)) return requestClose();
    deliver(event, &WindowBase::callback_);
}

static void deliverDrag(const Window::PlatformEventCallback& callback, const PlatformEvent& event) {
    try {
        callback(event);
    } catch (...) {
        // A failed client callback must not unwind through a native dispatcher.
        std::visit([](const auto& value) {
            if constexpr (requires { value.chosenAction; })
                if (value.chosenAction) *value.chosenAction = DragAction::None;
        }, event);
    }
}

void WindowBase::injectPlatformEvent(const PlatformEvent& event) {
    if (closed_) return;
    if (auto* state = std::get_if<WindowStateEvent>(&event)) recordState(*state);
    // Drag decisions are needed before the native protocol reply. Never
    // enqueue a copy carrying pointers into the caller's stack.
    if (std::holds_alternative<DragEnterEvent>(event) || std::holds_alternative<DragMoveEvent>(event) ||
        std::holds_alternative<DragLeaveEvent>(event) || std::holds_alternative<DragDropEvent>(event)) {
        if (auto callback = platformCallback_) deliverDrag(*callback, event);
        return;
    }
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

class HeadlessWindow final : public MimeWindow {
    ClipboardMimeData selection_;
    std::string primary_;
    struct Drag {
        ClipboardMimeData data;
        std::vector<std::string> types;
        DragAction allowed{};
        DragChoice choice;
        std::shared_ptr<NativeDrag> outcome;
        ~Drag() { wipeData(data); }
    };
    std::shared_ptr<Drag> drag_;
    float x_{}, y_{};
    bool alwaysOnTop_{};
    bool idleInhibited_{};

    template<class Event>
    void negotiate() {
        auto drag = drag_;
        drag->choice = negotiateDrag<Event>(*this, x_, y_, drag->types, drag->allowed, drag->choice);
    }
    void endDrag(bool drop) {
        auto drag = std::exchange(drag_, {});
        if (!drag || isClosed()) return;
        auto* entry = findMime(drag->data, drag->choice.mime);
        if (!drop || !entry || drag->choice.action == DragAction::None)
            return injectPlatformEvent(DragLeaveEvent{});
        const bool accepted = deliverDrop(*this, x_, y_, drag->allowed, drag->choice, byteView(*entry));
        drag->outcome->complete(accepted);
    }
    void trackDrag(const InputEvent& event) {
        if (auto* move = std::get_if<PointerMoveEvent>(&event)) {
            x_ = move->x;
            y_ = move->y;
            if (drag_) negotiate<DragMoveEvent>();
        } else if (auto* button = std::get_if<PointerButtonEvent>(&event)) {
            x_ = button->x;
            y_ = button->y;
            if (!button->pressed) endDrag(true);
        } else if (auto* focus = std::get_if<FocusEvent>(&event)) {
            if (!focus->focused) endDrag(false);
        } else if (auto* key = std::get_if<KeyEvent>(&event)) {
            if (key->pressed && key->key == Key::Escape) endDrag(false);
        }
    }

public:
    using MimeWindow::MimeWindow;
    ~HeadlessWindow() override {
        wipeData(selection_);
        wipeString(primary_);
    }
    void setPrimarySelectionText(std::string_view text) override {
        if (isClosed() || text.size() > ClipboardMimeData::kMaxBytes) return;
        wipeString(primary_);
        primary_ = text;
    }
    std::string primarySelectionText() const override { return primary_; }
    void show() override {
        if (isClosed()) return;
        if (state_.minimized) {
            WeakRef<HeadlessWindow> self(*this);
            auto next = state_;
            next.minimized = false;
            emitWindowState(next);
            if (!self.alive() || isClosed()) return;
        }
        WindowBase::show();
    }
    bool requestSize(std::uint32_t width, std::uint32_t height) override {
        if (isClosed() || width == 0 || height == 0 || !isFloatingNormalState()) return false;
        injectEvent(ResizeEvent{width, height, 0, 0, scale()});
        return true;
    }
    TransferCapabilities transferCapabilities() const noexcept override {
        return {true, !isClosed(), true, true, isVisible() && !drag_, false};
    }
    bool setClipboardData(ClipboardMimeData data) override {
        if (isClosed() || !data.valid()) return false;
        wipeData(selection_);
        selection_ = std::move(data);
        ownsClipboard_ = true;
        advanceClipboardToken(clipboardToken_);
        return true;
    }
    ClipboardMimeData clipboardData(std::span<const std::string_view> types) const override {
        return preferredData(selection_, types);
    }
    bool clearClipboard(std::uint64_t token) override {
        if (!WindowBase::clearClipboard(token)) return false;
        wipeData(selection_);
        return true;
    }
    bool startDrag(ClipboardMimeData data, DragAction allowed) override {
        OutboundDragRequest request;
        request.immediate = std::move(data);
        request.allowedActions = allowed;
        return startDrag(std::move(request));
    }
    void cancelDrag() override { endDrag(false); }
    bool startDrag(OutboundDragRequest request) override {
        // Loopback has no external destination. Never feed a widget's own
        // public representations back to it as a second, inbound drag.
        if (request.localPointerEvents || !request.deferredFormats.empty()) return false;
        if (!isVisible() || drag_ || !request.immediate.valid() || !validActions(request.allowedActions))
            return false;
        drag_ = std::make_shared<Drag>();
        drag_->outcome = std::make_shared<NativeDrag>(request);
        drag_->data = std::move(request.immediate);
        drag_->allowed = request.allowedActions;
        for (const auto& entry : drag_->data.entries) drag_->types.push_back(entry.mimeType);
        drag_->choice.action = firstAction(drag_->allowed);
        negotiate<DragEnterEvent>();
        return true;
    }
    void injectEvent(const InputEvent& event) override {
        if (isClosed()) return;
        WeakRef<HeadlessWindow> self(*this);
        trackDrag(event);
        if (self.alive()) WindowBase::injectEvent(event);
    }
    void injectPlatformEvent(const PlatformEvent& event) override {
        // Keep the callback alive until the target has seen the final event.
        std::shared_ptr<Drag> retired;
        if (std::holds_alternative<DragLeaveEvent>(event) || std::holds_alternative<DragDropEvent>(event))
            retired = std::exchange(drag_, {});
        WindowBase::injectPlatformEvent(event);
    }
    bool setAlwaysOnTop(bool enabled) override {
        if (isClosed()) return false;
        alwaysOnTop_ = enabled;
        return true;
    }
    bool setIdleInhibit(bool enabled) override {
        if (isClosed()) return false;
        idleInhibited_ = enabled;
        return true;
    }
    bool flushPendingExternalPresent(std::uint32_t w, std::uint32_t h) override {
        return config_.externalPresent && isExposed() &&
               w == physicalWidth() && h == physicalHeight();
    }
    void hide() override {
        if (isClosed()) idleInhibited_ = false;
        WindowBase::hide();
        endDrag(false);
    }
};

std::unique_ptr<WindowBase> WindowBase::makePopup(const WindowConfig& c,
                                                  const PopupConfig& config,
                                                  EventLoop& loop) const {
    auto child = std::make_unique<HeadlessWindow>(c, &loop);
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
    rememberNormalSize(size.logicalWidth, size.logicalHeight);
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
    handle_.scale120 = static_cast<unsigned>(std::lround(nextScale * 120.f));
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
    auto& pixels = clipboardImage_.pixels;
    wipeBytes(pixels.data(), pixels.size());
    clipboardImage_ = {};
}

// Keep native close requests in the same FIFO as input from the display.
// Programmatic close() still runs the interceptor synchronously.
void WindowBase::queueNativeClose() {
    if (!loop_) return close();
    sealPendingMove();
    loop_->post(WeakRef<WindowBase>(*this), [](WindowBase& w) { w.close(); });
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
TaskScope& Window::tasks() {
    if (isClosed()) throw std::logic_error("Window closed");
    if (!tasks_) tasks_ = std::make_shared<TaskScope>();
    return *tasks_;
}

void Window::stopTasks() noexcept {
    if (tasks_) tasks_->close();
}
bool ClipboardMimeData::valid() const noexcept {
    if (entries.empty() || entries.size() > kMaxFormats) return false;
    std::size_t left = kMaxBytes;
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const auto& entry = entries[i];
        if (!detail::validMime(entry.mimeType) || entry.bytes.size() > left) return false;
        for (std::size_t j = 0; j < i; ++j)
            if (detail::sameMime(entries[j].mimeType, entry.mimeType)) return false;
        left -= entry.bytes.size();
    }
    return true;
}

void Window::exportPortalParentHandle(std::function<void(std::string)> cb) const {
    if (!cb) return;
    const auto handle = surfaceHandle();
    if (isClosed() || handle.kind != SurfaceKind::Xcb || !handle.windowId) return cb({});
    char hex[8];
    auto end = std::to_chars(hex, hex + sizeof hex, handle.windowId, 16).ptr;
    cb("x11:" + std::string(hex, end));
}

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
    return std::make_unique<detail::HeadlessWindow>(config);
}
std::unique_ptr<Window> Window::createHeadless(const WindowConfig& config, EventLoop& loop) {
    return std::make_unique<detail::HeadlessWindow>(config, &loop);
}
} // namespace nuski::window
