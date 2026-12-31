// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include "nuski/core/event_loop.h"
#include "nuski/core/theme.h"
#include "nuski/core/thread_pool.h"
#include "nuski/gfx/image.h"
#include "nuski/gfx/types.h"
#include "nuski/window/input.h"
#include "nuski/window/presenter.h"
#include "nuski/window/surface_handle.h"
#include "nuski/window/text_input.h"

#include <cstdint>
#include <functional>
#include <future>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace nuski { class TaskScope; }
namespace nuski::window {

// Who owns the top-level frame. A window manager may hide its frame, e.g. in tiling mode.
enum class WindowDecorationMode : std::uint8_t { None, System, Client };

// NotificationToast is a transient passive surface. It must never receive keyboard focus.
enum class WindowRole : std::uint8_t { TopLevel, NotificationToast, LayerSurface };
enum class ToastAnchor : std::uint8_t { BottomRight, TopRight, BottomLeft, TopLeft };

// Values match zwlr_layer_shell_v1. A zero dimension requires both opposing anchors.
enum class LayerShellLayer : std::uint32_t { Background, Bottom, Top, Overlay };
enum class LayerAnchor : std::uint32_t { None = 0, Top = 1, Bottom = 2, Left = 4, Right = 8 };
enum class LayerKeyboardMode : std::uint32_t { None, Exclusive, OnDemand };

constexpr LayerAnchor operator|(LayerAnchor a, LayerAnchor b) noexcept {
    return LayerAnchor(std::uint32_t(a) | std::uint32_t(b));
}
constexpr LayerAnchor operator&(LayerAnchor a, LayerAnchor b) noexcept {
    return LayerAnchor(std::uint32_t(a) & std::uint32_t(b));
}
constexpr LayerAnchor& operator|=(LayerAnchor& a, LayerAnchor b) noexcept {
    return a = a | b;
}

struct LayerShellConfig {
    LayerShellLayer layer = LayerShellLayer::Top;
    LayerAnchor anchor = LayerAnchor::Top | LayerAnchor::Left | LayerAnchor::Right;
    LayerKeyboardMode keyboardMode = LayerKeyboardMode::None;
    std::int32_t exclusiveZone = 0;
    std::int32_t marginTop = 0;
    std::int32_t marginRight = 0;
    std::int32_t marginBottom = 0;
    std::int32_t marginLeft = 0;
    std::string namespaceName;
};

struct WindowConfig {
    std::string title = "Nuski";
    std::string appId = "nuski";
    std::uint32_t width = 640;
    std::uint32_t height = 480;
    std::uint32_t minWidth = 240;
    std::uint32_t minHeight = 160;
    float scale = 1.0f;
    bool resizable = true;
    bool decorated = true;  // Prefer a system title bar. Set false for a frameless window.
    bool visible = true;
    RendererPolicy renderer = RendererPolicy::GpuFirst;
    WindowRole role = WindowRole::TopLevel;
    ToastAnchor toastAnchor = ToastAnchor::BottomRight;
    std::uint32_t toastMarginX = 16;
    std::uint32_t toastMarginY = 16;
    LayerShellConfig layerShell{};
    // After Nuski's bufferless initial and remap commits, the external presenter
    // owns all Wayland buffer attachments and commits, including null-buffer unmap.
    bool externalPresent = false;
    // For Nuski-owned Cocoa layers. Limit queued drawables and pace continuous onFrame redraws.
    bool lowLatencyMetal = true;
};

struct PopupConfig {
    int x = 0;
    int y = 0;
    std::uint32_t width = 200;
    std::uint32_t height = 120;
    // Parent-local logical units. An empty anchor uses (x, y) as a point.
    gfx::RectF anchorRect{};
    bool flipX = true;
    bool flipY = true;
    bool grabInput = false;
};

// Prefer below, left-aligned. Flip to the opposite edge when it fits,
// then slide into the work area without shrinking the popup.
gfx::RectF solvePopupPlacement(gfx::RectF anchorRect, gfx::SizeF popupSize,
                               gfx::RectF workArea, bool flipX = true, bool flipY = true) noexcept;

struct FileFilter {
    std::string name;
    std::vector<std::string> extensions;
};

struct FileDialogOptions {
    std::string title = "Open file";
    std::string initialDir;
    bool multiple = false;
    std::vector<FileFilter> filters;
    std::string defaultName;
};

struct SystemThemeInfo {
    bool dark = false;
    nuski::Color windowBg{244, 246, 249, 255};
    nuski::Color surfaceBg{255, 255, 255, 255};
    nuski::Color text{23, 35, 50, 255};
    nuski::Color muted{82, 97, 116, 255};
    nuski::Color accent{23, 103, 197, 255};
    std::string uiFontFamily;
    float uiFontSizePt = 10.0f;
    std::optional<nuski::Color> windowText{};
    std::optional<nuski::Color> button{};
    std::optional<nuski::Color> buttonText{};
    std::optional<nuski::Color> alternateBase{};
    std::optional<nuski::Color> linkVisited{};
};

// Snapshot on the loop thread. Availability can change before the next request.
struct TransferCapabilities {
    bool multiFormatClipboard{};
    bool clipboardWritable{};
    bool incomingDrag{};
    bool outgoingDrag{};
    bool dragReady{};
    bool deferredDrag{};
};

class Window {
public:
    using EventCallback = std::function<void(const InputEvent&)>;
    using PlatformEventCallback = std::function<void(const PlatformEvent&)>;
    using CloseInterceptor = std::function<bool()>;

    virtual ~Window() = default;
    TaskScope& tasks();

    virtual NativeSurfaceHandle surfaceHandle() const noexcept = 0;
    virtual std::uint32_t logicalWidth() const noexcept = 0;
    virtual std::uint32_t logicalHeight() const noexcept = 0;
    virtual std::uint32_t physicalWidth() const noexcept = 0;
    virtual std::uint32_t physicalHeight() const noexcept = 0;
    virtual float scale() const noexcept = 0;
    virtual gfx::SizeF normalLogicalSize() const noexcept {
        return {float(logicalWidth()), float(logicalHeight())};
    }
    virtual WindowStateEvent presentationState() const noexcept { return {}; }

    virtual bool setLayerKeyboardInteractivity(LayerKeyboardMode) { return false; }
    virtual bool setLayerSize(std::uint32_t, std::uint32_t) { return false; }
    // Logical pixels in top, right, bottom, left order.
    virtual bool setLayerMargins(std::int32_t, std::int32_t, std::int32_t, std::int32_t) { return false; }
    // In external mode the host must commit a null attachment after unmap;
    // remap sends the bufferless commit to solicit a fresh configure.
    virtual bool unmapLayerSurface() { return false; }
    virtual bool remapLayerSurface() { return false; }
    // Call immediately before presenting a buffer of the current physical size.
    virtual bool flushPendingExternalPresent(std::uint32_t, std::uint32_t) { return false; }
    virtual std::uint32_t pendingConfigureSerial() const noexcept { return 0; }
    virtual void setPrimarySelectionText(std::string_view) {}
    virtual std::string primarySelectionText() const { return {}; }
    // During a pointer press. Edges use xdg_toplevel.resize_edge on both backends.
    virtual bool startInteractiveMove() { return false; }
    virtual bool startInteractiveResize(std::uint32_t) { return false; }
    // Last compositor-reported refresh period for this surface. Zero if unknown or variable.
    virtual std::uint32_t presentationRefreshNs() const { return 0; }
    // True only after the compositor explicitly identifies CLOCK_MONOTONIC.
    virtual bool presentationClockIsMonotonic() const { return false; }
    // One shot, in compositor clock nanoseconds. Discarded frames report zero.
    virtual bool requestPresentationFeedback(std::function<void(std::uint64_t)>) { return false; }

    // Native host for accessibility, independent of the GPU surface. Borrowed.
    virtual void* accessibilityHost() const noexcept { return nullptr; }
    using AccessibilityQuery = std::function<std::intptr_t(void*, std::uintptr_t, std::intptr_t)>;
    virtual void setAccessibilityQuery(AccessibilityQuery) {}
    virtual TransferCapabilities transferCapabilities() const noexcept { return {}; }

    // Programmatic resize request. Native backends may reject roles they cannot resize.
    virtual bool requestSize(std::uint32_t width, std::uint32_t height) {
        (void)width;
        (void)height;
        return false;
    }

    // Wayland updates this at configure time and requests a frame when ownership changes.
    virtual WindowDecorationMode decorationMode() const noexcept { return WindowDecorationMode::Client; }
    virtual void setTitle(std::string_view title) = 0;
    // Straight-alpha RGBA8. Empty or entirely invalid input restores the default icon.
    virtual void setIcon(std::span<const gfx::Image> icons) { (void)icons; }
    virtual void setCursor(CursorShape shape) = 0;
    virtual void setImeCursorRect(nuski::gfx::RectF logicalRect) = 0;
    // Optional native composition support. An empty client clears the previous session.
    virtual void setTextInputClient(TextInputClient) {}
    virtual void textInputChanged() {}
    virtual void show() = 0;
    virtual void hide() = 0;
    // Called synchronously on a close request. Return false to veto, or
    // install an empty callback to clear. Owner destruction is unconditional.
    virtual void setCloseInterceptor(CloseInterceptor) {}
    virtual void close() = 0;
    virtual bool isClosed() const noexcept = 0;
    // A shown window may be unexposed while minimized or fully obscured.
    virtual bool isVisible() const noexcept { return !isClosed(); }
    virtual bool isExposed() const noexcept { return isVisible(); }
    // Logical desktop coordinates, falling back to local bounds when unknown.
    virtual gfx::RectF availableWorkArea() const noexcept {
        return {0, 0, float(logicalWidth()), float(logicalHeight())};
    }
    virtual void requestFrame() = 0;
    virtual void minimize() {}
    virtual void setMaximized(bool maximized) { (void)maximized; }
    virtual void setFullscreen(bool fullscreen) { (void)fullscreen; }
    virtual bool setAlwaysOnTop(bool enabled) {
        (void)enabled;
        return false;
    }
    virtual bool setIdleInhibit(bool enabled) {
        (void)enabled;
        return false;
    }

    // Raises/activates this window using an optional Wayland xdg_activation_v1 token.
    virtual void activate(std::string_view activationToken = {}) = 0;
    // Requests a fresh activation token for a child app about to be launched.
    virtual void requestActivationToken(std::string_view appId,
                                        std::function<void(std::string)> callback) = 0;

    // Calls back before returning, with an empty handle if export is unavailable.
    virtual void exportPortalParentHandle(std::function<void(std::string)> cb) const;

    // Invalid or oversized writes leave the previous selection intact.
    virtual bool setClipboardData(ClipboardMimeData) { return false; }
    // Returns the first available representation in preference order.
    virtual ClipboardMimeData clipboardData(std::span<const std::string_view> preferredMimes) const {
        (void)preferredMimes;
        return {};
    }
    // Native backends require an active pointer press. Success means initiated.
    virtual bool startDrag(ClipboardMimeData, DragAction) { return false; }
    virtual bool startDrag(OutboundDragRequest request) {
        if (!request.deferredFormats.empty() || request.onFinished) return false;
        return startDrag(std::move(request.immediate), request.allowedActions);
    }
    virtual bool isLocalDragActive() const noexcept { return false; }
    virtual void cancelDrag() {}

    virtual void setClipboardText(std::string_view utf8) = 0;
    virtual std::string clipboardText() const = 0;
    virtual std::optional<gfx::Image> clipboardImage() const { return std::nullopt; }
    virtual void setClipboardImage(const gfx::Image&) {}
    // Capture after a write. Zero never authorizes clearing, even for an empty clipboard.
    virtual std::uint64_t clipboardChangeToken() const { return 0; }
    virtual bool ownsClipboard(std::uint64_t expectedToken) const {
        (void)expectedToken;
        return false;
    }
    virtual bool clearClipboard(std::uint64_t expectedToken) {
        (void)expectedToken;
        return false;
    }

    virtual void setEventCallback(EventCallback callback) = 0;
    // Headless helper to inject synthetic input events deterministically.
    virtual void injectEvent(const InputEvent& event) = 0;

    virtual void setPlatformEventCallback(PlatformEventCallback callback) { (void)callback; }
    virtual void injectPlatformEvent(const PlatformEvent& event) { (void)event; }

    // Platform SHM commit helper used by SoftwarePresenter / HybridPresenter on Wayland/XCB.
    virtual bool commitSoftwarePixels(std::span<const std::uint8_t> bgraPixels,
                                      std::uint32_t widthPx,
                                      std::uint32_t heightPx) = 0;
    virtual bool commitSoftwarePixels(std::span<const std::uint8_t> bgraPixels,
                                      std::uint32_t widthPx,
                                      std::uint32_t heightPx,
                                      std::span<const nuski::gfx::RectF> damage) {
        (void)damage;
        return commitSoftwarePixels(bgraPixels, widthPx, heightPx);
    }
    virtual void discardPendingSoftwarePixels() {}

    // Last configured popup bounds in parent-local logical units.
    virtual std::optional<gfx::RectF> popupRect() const noexcept { return {}; }

    static std::unique_ptr<Window> createPopup(const Window& parent, const PopupConfig& config,
                                               nuski::EventLoop& loop);
    static std::unique_ptr<Window> createHeadlessPopup(const Window& parent, const PopupConfig& config,
                                                       nuski::EventLoop& loop);
    static std::unique_ptr<Window> createHeadless(const WindowConfig& config);
    static std::unique_ptr<Window> createHeadless(const WindowConfig& config,
                                                  nuski::EventLoop& loop);
    static std::unique_ptr<Window> createNative(const WindowConfig& config,
                                                nuski::EventLoop& loop);

protected:
    void stopTasks() noexcept;

private:
    std::shared_ptr<TaskScope> tasks_;
};

SystemThemeInfo querySystemTheme();
std::vector<std::string> openFileDialog(const Window* parent, const FileDialogOptions& options);
std::optional<std::string> saveFileDialog(const Window* parent, const FileDialogOptions& options);
std::optional<std::string> selectFolderDialog(const Window* parent, const FileDialogOptions& options);

namespace detail {
inline bool validIcon(const gfx::Image& image) noexcept {
    return image.width > 0 && image.width <= 1024 && image.height > 0 && image.height <= 1024 &&
           image.pixels.size() == std::size_t(image.width) * image.height * 4u;
}

inline void wipeBytes(void* data, std::size_t size) noexcept {
    auto* bytes = static_cast<volatile unsigned char*>(data);
    for (std::size_t i = 0; i < size; ++i) bytes[i] = 0;
}

inline void wipeString(std::string& s) noexcept {
    wipeBytes(s.data(), s.size());
    s.clear();
}

template<class T, class Work, class Done>
[[nodiscard]] Future<bool> postFileDialogToMainLoop(EventLoop& loop, WeakRef<T> receiver,
                                                    Work&& work, Done&& done) {
    struct State {
        State(Work&& w, Done&& d)
            : work(std::forward<Work>(w)), done(std::forward<Done>(d)) {}
        State(const State&) = delete;
        State& operator=(const State&) = delete;
        ~State() { finish(false); }
        void finish(bool delivered) noexcept {
            if (!settled) {
                settled = true;
                promise.set_value(delivered);
            }
        }
        std::decay_t<Work> work;
        std::decay_t<Done> done;
        std::promise<bool> promise;
        bool settled{false};
    };
    auto state = std::make_shared<State>(std::forward<Work>(work), std::forward<Done>(done));
    auto future = state->promise.get_future();
    const bool posted = loop.post([receiver, state] {
        if (!receiver.alive()) {
            state->finish(false);
            return;
        }
        auto result = std::invoke(state->work);
        const bool delivered = receiver.invoke([&](T& target) {
            std::invoke(state->done, target, std::move(result));
        });
        state->finish(delivered);
    });
    if (!posted) state->finish(false);
    return future;
}

template<class T, class Work, class Done>
[[nodiscard]] Future<bool> submitFileDialogToPool(ThreadPool& pool, EventLoop& loop,
                                                  WeakRef<T> receiver, Work&& work, Done&& done) {
    using Result = std::invoke_result_t<std::decay_t<Work>&>;
    auto guardedWork = [receiver, work = std::forward<Work>(work)]() mutable -> Result {
        if (!receiver.alive()) return {};
        return std::invoke(work);
    };
    return pool.submitTo(loop, receiver, std::move(guardedWork), std::forward<Done>(done));
}
} // namespace detail

template<class T, class Done>
[[nodiscard]] Future<bool> openFileDialogAsync(ThreadPool& pool, EventLoop& loop,
                                               WeakRef<T> receiver, FileDialogOptions options,
                                               Done&& done) {
    auto work = [options = std::move(options)] { return openFileDialog(nullptr, options); };
#ifdef __APPLE__
    (void)pool;
    return detail::postFileDialogToMainLoop(loop, receiver, std::move(work),
                                            std::forward<Done>(done));
#else
    return detail::submitFileDialogToPool(pool, loop, receiver, std::move(work),
                                          std::forward<Done>(done));
#endif
}

template<class T, class Done>
[[nodiscard]] Future<bool> saveFileDialogAsync(ThreadPool& pool, EventLoop& loop,
                                               WeakRef<T> receiver, FileDialogOptions options,
                                               Done&& done) {
    auto work = [options = std::move(options)] { return saveFileDialog(nullptr, options); };
#ifdef __APPLE__
    (void)pool;
    return detail::postFileDialogToMainLoop(loop, receiver, std::move(work),
                                            std::forward<Done>(done));
#else
    return detail::submitFileDialogToPool(pool, loop, receiver, std::move(work),
                                          std::forward<Done>(done));
#endif
}

template<class T, class Done>
[[nodiscard]] Future<bool> selectFolderDialogAsync(ThreadPool& pool, EventLoop& loop,
                                                   WeakRef<T> receiver, FileDialogOptions options,
                                                   Done&& done) {
    auto work = [options = std::move(options)] { return selectFolderDialog(nullptr, options); };
#ifdef __APPLE__
    (void)pool;
    return detail::postFileDialogToMainLoop(loop, receiver, std::move(work),
                                            std::forward<Done>(done));
#else
    return detail::submitFileDialogToPool(pool, loop, receiver, std::move(work),
                                          std::forward<Done>(done));
#endif
}

} // namespace nuski::window
