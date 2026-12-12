#pragma once

#include "nuski/core/event_loop.h"
#include "nuski/core/theme.h"
#include "nuski/gfx/types.h"
#include "nuski/window/input.h"
#include "nuski/window/presenter.h"
#include "nuski/window/surface_handle.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace nuski::window {

struct WindowConfig {
    std::string title = "Nuski";
    std::string appId = "nuski";
    std::uint32_t width = 640;
    std::uint32_t height = 480;
    std::uint32_t minWidth = 240;
    std::uint32_t minHeight = 160;
    float scale = 1.0f;
    bool resizable = true;
    bool decorated = true;
    bool visible = true;
    RendererPolicy renderer = RendererPolicy::HybridAuto;
};

struct PopupConfig {
    int x = 0;
    int y = 0;
    std::uint32_t width = 200;
    std::uint32_t height = 120;
};

struct FileDialogOptions {
    std::string title = "Open file";
    std::string initialDir;
    bool multiple = false;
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
};

class Window {
public:
    using EventCallback = std::function<void(const InputEvent&)>;

    virtual ~Window() = default;

    virtual NativeSurfaceHandle surfaceHandle() const noexcept = 0;
    virtual std::uint32_t logicalWidth() const noexcept = 0;
    virtual std::uint32_t logicalHeight() const noexcept = 0;
    virtual std::uint32_t physicalWidth() const noexcept = 0;
    virtual std::uint32_t physicalHeight() const noexcept = 0;
    virtual float scale() const noexcept = 0;

    virtual void setTitle(std::string_view title) = 0;
    virtual void setCursor(CursorShape shape) = 0;
    virtual void setImeCursorRect(nuski::gfx::RectF logicalRect) = 0;
    virtual void show() = 0;
    virtual void hide() = 0;
    virtual void close() = 0;
    virtual bool isClosed() const noexcept = 0;
    virtual void requestFrame() = 0;

    // Raises/activates this window using an optional Wayland xdg_activation_v1 token.
    virtual void activate(std::string_view activationToken = {}) = 0;
    // Requests a fresh activation token for a child app about to be launched.
    virtual void requestActivationToken(std::string_view appId,
                                        std::function<void(std::string)> callback) = 0;

    virtual void setClipboardText(std::string_view utf8) = 0;
    virtual std::string clipboardText() const = 0;

    virtual void setEventCallback(EventCallback callback) = 0;
    // Headless helper to inject synthetic input events deterministically.
    virtual void injectEvent(const InputEvent& event) = 0;

    // Platform SHM commit helper used by SoftwarePresenter / HybridPresenter on Wayland/XCB.
    virtual bool commitSoftwarePixels(std::span<const std::uint8_t> bgraPixels,
                                      std::uint32_t widthPx,
                                      std::uint32_t heightPx) = 0;

    static std::unique_ptr<Window> createHeadless(const WindowConfig& config);
    static std::unique_ptr<Window> createNative(const WindowConfig& config,
                                                nuski::EventLoop& loop);
};

SystemThemeInfo querySystemTheme();
std::vector<std::string> openFileDialog(const Window* parent, const FileDialogOptions& options);

} // namespace nuski::window
