// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/holo/annotation.h>
#include <nuski/holo/backdrop_cache.h>
#include <nuski/holo/fb.h>
#include <nuski/holo/geo.h>
#include <nuski/holo/mesh3d.h>
#include <nuski/holo/postfx.h>
#include <nuski/holo/stage25d.h>
#include <nuski/ui/ui_context.h>
#include <nuski/ui/widget.h>

#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace nuski::holo {

struct ViewportState {
    unsigned fbWidth{};
    unsigned fbHeight{};
    float hoverX{-1.0f};
    float hoverY{-1.0f};
    bool hoverInside{false};
    bool dragging{false};
    OrbitCamera orbit{};
    GeoCamera geo{};
    HoloPalette palette{};
};

// First-class interactive streaming framebuffer widget bridging HoloFb to Nuski::ui/gpu.
class HoloViewport : public ui::Widget {
public:
    using RenderCallback = std::function<void(HoloFb&, const ViewportState&)>;
    using AnnotatedRenderCallback = std::function<void(HoloFb&, AnnotationList&, const ViewportState&)>;
    using ClickCallback = std::function<void(float normX, float normY, ui::MouseButton button)>;
    using DoubleClickCallback =
        std::function<void(float normX, float normY, ui::MouseButton button)>;
    using HoverOverlayCallback =
        std::function<void(gfx::Painter&, ui::UiContext&, const ViewportState&, gfx::RectF bounds)>;

    explicit HoloViewport(RenderCallback callback = {});
    ~HoloViewport() override;

    RenderCallback onRender;
    AnnotatedRenderCallback onRenderAnnotated;
    ClickCallback onClicked;
    DoubleClickCallback onDoubleClicked;
    HoverOverlayCallback onHoverOverlay;

    OrbitCamera orbit{};
    GeoCamera geo{};
    PostFxConfig postFx{};
    PalettePreset palettePreset{PalettePreset::MintCRT};
    bool interactiveOrbit{true};
    bool interactiveGeo{false};
    bool interactiveZoom{true};
    bool bilinearFilter{true};
    bool crispNearestWhenNative{true};

    void invalidate() noexcept;
    void resetCamera();
    void resetAfterglow() noexcept { afterglowBuf_.clear(); }
    void setStreamKey(std::string key);
    const std::string& streamKey() const noexcept { return streamKey_; }

    HoloFb& framebuffer() noexcept { return fb_; }
    const HoloFb& framebuffer() const noexcept { return fb_; }
    const AnnotationList& annotations() const noexcept { return annotations_; }
    std::uint64_t uploadCount() const noexcept { return uploadCount_; }
    std::optional<gfx::AtlasRegion> lastRegion() const noexcept { return lastRegion_; }

    // Two-stage thread-safe parallel rasterization API: call `prepareRender(scale)`
    // across worker threads (writes only to this viewport's own buffers), then call
    // `commitPrepared(c)` or `paint(p, c)` on the UI thread to upload into SpriteAtlas.
    bool needsPrepare(float scale) const noexcept;
    void prepareRender(float scale);
    void commitPrepared(ui::UiContext& c);

    void paint(gfx::Painter& p, ui::UiContext& c) override;
    bool onPointer(const ui::PointerButtonEvent& e, ui::UiContext& c) override;
    bool onMove(const ui::PointerMoveEvent& e, ui::UiContext& c) override;
    bool onScroll(const ui::ScrollEvent& e, ui::UiContext& c) override;
    bool canConsumeScroll(float dx, float dy) const override;
    void onCancel() override;
    window::CursorShape cursorShape() const override;

private:
    unsigned targetPixelDim(float logicalPx, float scale, unsigned limit) const noexcept;
    bool needsRerender(unsigned w, unsigned h) const noexcept;
    PostFxConfig resolvedPostFx(float scale) const noexcept;
    void renderAndUpload(unsigned w, unsigned h, ui::UiContext& c);
    void renderIntoBuffers(unsigned w, unsigned h, float scale);
    ViewportState makeViewportState(unsigned w, unsigned h, const HoloPalette& pal) const noexcept;
    void applyDragDelta(float dx, float dy);
    bool handleLeftPointer(const ui::PointerButtonEvent& e, ui::UiContext& c);

    std::string streamKey_;
    HoloFb fb_;
    AnnotationList annotations_;
    std::vector<std::uint8_t> afterglowBuf_;
    std::optional<gfx::AtlasRegion> lastRegion_;
    std::uint64_t dirtyVersion_{1};
    std::uint64_t preparedVersion_{0};
    std::uint64_t renderedVersion_{0};
    std::uint64_t uploadCount_{0};
    unsigned preparedW_{0};
    unsigned preparedH_{0};
    unsigned renderedW_{0};
    unsigned renderedH_{0};
    float pressX_{0.0f};
    float pressY_{0.0f};
    float dragLastX_{0.0f};
    float dragLastY_{0.0f};
    float hoverX_{-1.0f};
    float hoverY_{-1.0f};
    bool hoverInside_{false};
    bool dragging_{false};
    bool draggedPastThreshold_{false};
    bool hasLastClick_{false};
    float lastClickX_{0.0f};
    float lastClickY_{0.0f};
    std::chrono::steady_clock::time_point lastClickTime_{};
};

} // namespace nuski::holo
