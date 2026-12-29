// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/window/window.h>

#include <unordered_map>

namespace nuski::window::detail {

inline void advanceClipboardToken(std::uint64_t& token) noexcept {
    if (++token == 0) ++token;
}

template<class Buffer>
struct ClipboardWipe {
    Buffer& buffer;
    ~ClipboardWipe() { wipeBytes(buffer.data(), buffer.size() * sizeof(typename Buffer::value_type)); }
};

float validScale(float scale);
unsigned pixels(unsigned logical, float scale);
unsigned logicalFromPhysical(unsigned physical, float scale);

// xdg_toplevel.resize_edge to EWMH directions. Negative entries are invalid.
inline int resizeDirection(std::uint32_t edge) noexcept {
    constexpr int directions[]{-1, 1, 5, -1, 7, 0, 6, -1, 3, 2, 4};
    return edge < std::size(directions) ? directions[edge] : -1;
}

struct PixelRect {
    unsigned x{}, y{}, width{}, height{};
    bool empty() const noexcept { return width == 0 || height == 0; }
};

// Wayland counts UTF-8 bytes adjacent to the selection at delivery time.
struct SurroundingDeletion {
    std::uint32_t before{}, after{};
    bool empty() const noexcept { return !before && !after; }
};

PixelRect clampDamage(gfx::RectF rect, unsigned width, unsigned height);
void copyPixelRect(std::uint8_t* dst, const std::uint8_t* src, unsigned strideBytes, PixelRect rect);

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

gfx::RectF popupAnchor(const PopupConfig& config);
gfx::RectF placePopup(const PopupConfig& config, gfx::RectF area);

// The default implementation backs headless windows. Native windows override
// platform operations and share the same event, popup, and lifetime rules.
class WindowBase : public Window, public WeakAnchor {
public:
    explicit WindowBase(const WindowConfig& config, EventLoop* loop = nullptr);
    ~WindowBase() override;

    std::optional<gfx::RectF> popupRect() const noexcept override { return popupRect_; }
    bool configuredForDisplay() const noexcept { return ready_; }
    bool isVisible() const noexcept override { return !closed_ && config_.visible; }
    bool isExposed() const noexcept override;
    std::function<void()> onConfigured, onClosed;
    std::optional<gfx::RectF> testWorkArea_;
    gfx::RectF availableWorkArea() const noexcept override {
        return testWorkArea_.value_or(Window::availableWorkArea());
    }

    std::unique_ptr<Window> addPopup(const PopupConfig& config, EventLoop& loop) const;
    void finishClose();

    NativeSurfaceHandle surfaceHandle() const noexcept override { return handle_; }
    unsigned logicalWidth() const noexcept override { return config_.width; }
    unsigned logicalHeight() const noexcept override { return config_.height; }
    unsigned physicalWidth() const noexcept override { return handle_.widthPx; }
    unsigned physicalHeight() const noexcept override { return handle_.heightPx; }
    float scale() const noexcept override { return handle_.scale; }
    gfx::SizeF normalLogicalSize() const noexcept override {
        return {float(normalWidth_), float(normalHeight_)};
    }
    WindowStateEvent presentationState() const noexcept override { return state_; }
    WindowDecorationMode decorationMode() const noexcept override { return decorationMode_; }

    void setTitle(std::string_view title) override { config_.title = title; }
    void setCursor(CursorShape shape) override { cursor_ = shape; }
    void setImeCursorRect(gfx::RectF rect) override { ime_ = rect; }
    void setTextInputClient(TextInputClient client) override;
    bool hasTextInputClient() const noexcept { return bool(textClient_); }
    bool managesTextInput() const noexcept { return textBinding_ != 0; }
    void cancelPendingTextInput() noexcept { ++textBinding_; textQueue_.reset(); }
    std::optional<TextInputContext> textInputContext(TextInputQuery query = TextInputQuery::Identity) const;
    void submitTextInput(TextInputEdit edit, SurroundingDeletion deletion = {});
    bool applyingTextInput(const TextInputToken& original) const noexcept { return activeInput_ == original; }
    void show() override;
    void hide() override { config_.visible = false; }
    void setCloseInterceptor(CloseInterceptor callback) override;
    void close() override { injectEvent(CloseEvent{}); }
    bool isClosed() const noexcept override { return closed_; }

    void minimize() override;
    void setMaximized(bool maximized) override;
    void setFullscreen(bool fullscreen) override;
    void requestFrame() override;
    void activate(std::string_view) override {
        if (config_.role != WindowRole::NotificationToast) injectEvent(FocusEvent{true});
    }
    void requestActivationToken(std::string_view, std::function<void(std::string)> cb) override;

    void setClipboardText(std::string_view text) override;
    std::string clipboardText() const override { return clipboard_; }
    std::optional<gfx::Image> clipboardImage() const override {
        if (clipboardImage_.pixels.empty()) return {};
        return clipboardImage_;
    }
    void setClipboardImage(const gfx::Image& image) override;
    std::uint64_t clipboardChangeToken() const override { return clipboardToken_; }
    bool ownsClipboard(std::uint64_t expectedToken) const override;
    bool clearClipboard(std::uint64_t expectedToken) override;

    void setEventCallback(EventCallback callback) override;
    void injectEvent(const InputEvent& event) override;
    void setPlatformEventCallback(PlatformEventCallback callback) override;
    void injectPlatformEvent(const PlatformEvent& event) override;

    bool commitSoftwarePixels(std::span<const std::uint8_t> bytes, unsigned w, unsigned h) override;
    bool commitSoftwarePixels(std::span<const std::uint8_t> bytes, unsigned w, unsigned h,
                              std::span<const gfx::RectF> damage) override;

protected:
    virtual std::unique_ptr<WindowBase> makePopup(const WindowConfig& c, const PopupConfig& config,
                                                  EventLoop& loop) const;
    void queueNativeClose();
    void dismissChildren();
    void attach(SurfaceKind kind, void* display, void* surface, unsigned id = 0);
    bool validFrame(std::span<const std::uint8_t> bytes, unsigned w, unsigned h) const;
    void notifyVisible();
    void resize(ResizeEvent size);
    ResizeEvent currentSize() const;
    void emitWindowState(WindowStateEvent next);
    bool isFloatingNormalState() const noexcept {
        return !state_.maximized && !state_.fullscreen && !state_.minimized && !tiled_ &&
               !fullscreenTransition_;
    }
    void rememberNormalSize(unsigned width, unsigned height) noexcept {
        if (!isFloatingNormalState() || !width || !height) return;
        normalWidth_ = width;
        normalHeight_ = height;
    }

    std::optional<gfx::RectF> popupRect_;
    bool ready_{true};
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
    unsigned normalWidth_{}, normalHeight_{};
    bool tiled_{}, restoreMaximized_{}, fullscreenTransition_{};

private:
    void recordState(WindowStateEvent state) noexcept {
        state_ = state;
        restoreMaximized_ = state.maximized;
    }
    struct TextQueue {
        std::uint64_t binding{};
        std::optional<TextInputToken> expected;
    };
    std::shared_ptr<TextInputClient> textClient_;
    std::weak_ptr<TextQueue> textQueue_;
    std::uint64_t textBinding_{};
    std::optional<TextInputToken> activeInput_;
    // Return true only when subsequent input can follow this edit.
    using TextDelivery = std::function<bool(WindowBase&, const TextInputToken*)>;
    void enqueueText(TextDelivery deliver);
    void dispatchText(const std::shared_ptr<TextQueue>& queue, const TextDelivery& deliver);
    struct CoalescedMove {
        PointerMoveEvent event;
        bool active{true};
    };
    void wipeClipboard() noexcept;
    void requestClose();
    void sealPendingMove() noexcept { pendingMove_.reset(); }
    void cancelPendingMove() noexcept;
    void dispatchCoalescedMove(const std::shared_ptr<CoalescedMove>& slot);
    void deliverMove(const PointerMoveEvent& move);
    template<class Event, class Callback>
    void deliver(const Event& event, std::shared_ptr<Callback> WindowBase::*slot);

    std::shared_ptr<CloseInterceptor> interceptor_;
    bool checkingClose_{};
    gfx::Image clipboardImage_;
    mutable std::vector<WeakRef<WindowBase>> children_;
    std::shared_ptr<EventCallback> callback_;
    std::shared_ptr<PlatformEventCallback> platformCallback_;
    std::shared_ptr<CoalescedMove> pendingMove_;
    bool closed_{}, framePending_{};
    std::vector<std::uint8_t> framebuffer_;
};

} // namespace nuski::window::detail
