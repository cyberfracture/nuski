// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "nuski/holo/viewport.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace nuski::holo {

namespace {

constexpr float kDragThresholdPx = 3.0f;

float clampUnit(float v) noexcept {
    return std::clamp(v, 0.0f, 1.0f);
}

bool validBounds(gfx::RectF box) noexcept {
    return box.width >= 1.0f && box.height >= 1.0f;
}

std::uint16_t resolveSpriteFlags(bool bilinearFilter, bool crispNearestWhenNative,
                                 unsigned renderedW, unsigned renderedH,
                                 gfx::RectF physBounds) noexcept {
    if (!bilinearFilter) return 0u;
    const unsigned physW = static_cast<unsigned>(std::round(std::max(0.0f, physBounds.width)));
    const unsigned physH = static_cast<unsigned>(std::round(std::max(0.0f, physBounds.height)));
    if (crispNearestWhenNative && renderedW == physW && renderedH == physH) {
        return 0u;
    }
    return static_cast<std::uint16_t>(gfx::Bilinear);
}

} // namespace

HoloViewport::HoloViewport(RenderCallback callback)
    : ui::Widget(ui::SemanticRole::Image, "HoloViewport"),
      onRender(std::move(callback)),
      streamKey_("holo:" + std::to_string(nodeId())) {
    states.focusable = true;
    focusCornerRadius = 0;
    minSize = {48.0f, 36.0f};
}

HoloViewport::~HoloViewport() {
    if (auto* ctx = contextPtr()) {
        ctx->sprites.releaseStreaming(streamKey_);
    }
}

void HoloViewport::invalidate() noexcept {
    ++dirtyVersion_;
    requestFrame();
}

void HoloViewport::resetCamera() {
    orbit.reset();
    geo.reset();
    afterglowBuf_.clear();
    invalidate();
}

void HoloViewport::setStreamKey(std::string key) {
    if (key.empty() || key == streamKey_) return;
    if (auto* ctx = contextPtr()) {
        ctx->sprites.releaseStreaming(streamKey_);
    }
    streamKey_ = std::move(key);
    lastRegion_.reset();
    invalidate();
}

unsigned HoloViewport::targetPixelDim(float logicalPx, float scale, unsigned limit) const noexcept {
    const float safeScale = scale > 0.0f ? scale : 1.0f;
    const float raw = std::round(std::max(1.0f, logicalPx * safeScale));
    const unsigned clamped = static_cast<unsigned>(std::clamp(raw, 1.0f, static_cast<float>(limit)));
    return clamped;
}

bool HoloViewport::needsRerender(unsigned w, unsigned h) const noexcept {
    if (renderedVersion_ != dirtyVersion_) return true;
    if (renderedW_ != w || renderedH_ != h) return true;
    return postFx.afterglow || (postFx.loupe && hoverInside_);
}

PostFxConfig HoloViewport::resolvedPostFx(float scale) const noexcept {
    PostFxConfig cfg = postFx;
    if (cfg.loupe && hoverInside_ && cfg.loupeX < 0.0f) {
        const float safeScale = scale > 0.0f ? scale : 1.0f;
        cfg.loupeX = hoverX_ * safeScale;
        cfg.loupeY = hoverY_ * safeScale;
    }
    return cfg;
}

void HoloViewport::renderAndUpload(unsigned w, unsigned h, ui::UiContext& c) {
    const HoloPalette pal = holoPalette(palettePreset);
    fb_.resizeFillBg(w, h, pal.bg);
    annotations_.clear();
    if (onRenderAnnotated || onRender) {
        ViewportState st{};
        st.fbWidth = w;
        st.fbHeight = h;
        st.hoverX = hoverX_;
        st.hoverY = hoverY_;
        st.hoverInside = hoverInside_;
        st.dragging = dragging_;
        st.orbit = orbit;
        st.geo = geo;
        st.palette = pal;
        if (onRenderAnnotated) {
            onRenderAnnotated(fb_, annotations_, st);
        } else {
            onRender(fb_, st);
        }
    }
    applyPostFx(fb_, afterglowBuf_, resolvedPostFx(c.scale), pal);
    if (c.sprites.atlas.maxPages() < 6u) {
        c.sprites.setMaxPages(6u);
    }
    auto region = c.sprites.updateStreaming(streamKey_, fb_.width(), fb_.height(),
                                            fb_.pixels(), fb_.strideBytes());
    if (region) {
        lastRegion_ = region;
        ++uploadCount_;
    }
    renderedVersion_ = dirtyVersion_;
    renderedW_ = w;
    renderedH_ = h;
}

void HoloViewport::paint(gfx::Painter& p, ui::UiContext& c) {
    if (!validBounds(bounds)) return;
    const unsigned w = targetPixelDim(bounds.width, c.scale, HoloFb::kMaxWidth);
    const unsigned h = targetPixelDim(bounds.height, c.scale, HoloFb::kMaxHeight);
    const bool regionValid = lastRegion_ && c.sprites.atlas.valid(*lastRegion_);
    if (needsRerender(w, h) || !regionValid) {
        renderAndUpload(w, h, c);
    }
    if (!lastRegion_ || !c.sprites.atlas.valid(*lastRegion_)) return;
    p.setSpriteAtlas(&c.sprites.atlas);
    const gfx::RectF phys = c.physical(bounds);
    const std::uint16_t flags =
        resolveSpriteFlags(bilinearFilter, crispNearestWhenNative, renderedW_, renderedH_, phys);
    p.drawSprite(phys, *lastRegion_, {255, 255, 255, 255}, flags);
    renderAnnotations(p, c, annotations_, bounds, renderedW_, renderedH_);
}

void HoloViewport::applyDragDelta(float dx, float dy) {
    if (interactiveGeo) {
        geo.orbitDrag(dx, dy, std::max(1.0f, bounds.width));
        invalidate();
        return;
    }
    if (interactiveOrbit) {
        orbit.orbitDrag(dx, dy);
        invalidate();
    }
}

bool HoloViewport::handleLeftPointer(const ui::PointerButtonEvent& e, ui::UiContext& c) {
    if (e.pressed) {
        c.focus(this, ui::FocusReason::Pointer);
        dragging_ = true;
        draggedPastThreshold_ = false;
        states.pressed = true;
        pressX_ = dragLastX_ = e.x;
        pressY_ = dragLastY_ = e.y;
        return true;
    }
    const bool wasClick = dragging_ && !draggedPastThreshold_ && hoverInside_;
    dragging_ = false;
    states.pressed = false;
    if (wasClick && onClicked) {
        onClicked(clampUnit(hoverX_ / bounds.width), clampUnit(hoverY_ / bounds.height), e.button);
    }
    return true;
}

bool HoloViewport::onPointer(const ui::PointerButtonEvent& e, ui::UiContext& c) {
    if (!states.enabled || !validBounds(bounds)) return false;
    hoverX_ = e.x - bounds.x;
    hoverY_ = e.y - bounds.y;
    hoverInside_ = ui::contains(bounds, e.x, e.y);
    if (e.pressed && e.button == ui::MouseButton::Right) {
        resetCamera();
        return true;
    }
    if (e.button != ui::MouseButton::Left) return false;
    return handleLeftPointer(e, c);
}

bool HoloViewport::onMove(const ui::PointerMoveEvent& e, ui::UiContext&) {
    if (!validBounds(bounds)) return false;
    hoverX_ = e.x - bounds.x;
    hoverY_ = e.y - bounds.y;
    hoverInside_ = ui::contains(bounds, e.x, e.y);
    if (dragging_) {
        const float dx = e.x - dragLastX_;
        const float dy = e.y - dragLastY_;
        dragLastX_ = e.x;
        dragLastY_ = e.y;
        if (std::hypot(e.x - pressX_, e.y - pressY_) >= kDragThresholdPx) {
            draggedPastThreshold_ = true;
        }
        applyDragDelta(dx, dy);
        return true;
    }
    if (postFx.loupe && hoverInside_) {
        requestFrame();
    }
    return false;
}

bool HoloViewport::onScroll(const ui::ScrollEvent& e, ui::UiContext&) {
    if (!states.enabled || !interactiveZoom || e.deltaY == 0.0f) return false;
    const float factor = e.deltaY > 0.0f ? 1.12f : (1.0f / 1.12f);
    if (interactiveGeo) {
        geo.zoomBy(factor);
    } else {
        orbit.zoomBy(factor);
    }
    invalidate();
    return true;
}

bool HoloViewport::canConsumeScroll(float, float dy) const {
    return states.enabled && interactiveZoom && dy != 0.0f;
}

void HoloViewport::onCancel() {
    dragging_ = false;
    draggedPastThreshold_ = false;
    states.pressed = false;
}

window::CursorShape HoloViewport::cursorShape() const {
    if (dragging_) return window::CursorShape::Grabbing;
    if (interactiveOrbit || interactiveGeo) return window::CursorShape::Grab;
    return window::CursorShape::Crosshair;
}

} // namespace nuski::holo
