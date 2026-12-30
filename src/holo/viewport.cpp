// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "nuski/holo/viewport.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace nuski::holo {

namespace {

constexpr float kDragThresholdPx = 3.0f;
constexpr float kDoubleClickSlopPx = 6.0f;
constexpr auto kDoubleClickWindow = std::chrono::milliseconds(380);

float clampUnit(float v) noexcept {
    return std::clamp(v, 0.0f, 1.0f);
}

bool validBounds(gfx::RectF box) noexcept {
    return box.width >= 1.0f && box.height >= 1.0f;
}

bool regionIsValid(const std::optional<gfx::AtlasRegion>& region,
                   const gfx::SkylineAtlas& atlas) noexcept {
    return region.has_value() && atlas.valid(*region);
}

bool isPreparedMatch(std::uint64_t preparedVersion, unsigned preparedW, unsigned preparedH,
                     std::uint64_t dirtyVersion, unsigned w, unsigned h) noexcept {
    return preparedVersion == dirtyVersion && preparedW == w && preparedH == h;
}

bool isCommittedMatch(std::uint64_t renderedVersion, unsigned renderedW, unsigned renderedH,
                      std::uint64_t preparedVersion, unsigned w, unsigned h,
                      bool regionValid) noexcept {
    return regionValid && renderedVersion == preparedVersion && renderedW == w &&
           renderedH == h;
}

bool shouldCommitPrepared(std::uint64_t preparedVersion, unsigned preparedW, unsigned preparedH,
                          std::uint64_t renderedVersion, unsigned renderedW, unsigned renderedH,
                          std::uint64_t dirtyVersion, unsigned w, unsigned h,
                          bool regionValid) noexcept {
    return isPreparedMatch(preparedVersion, preparedW, preparedH, dirtyVersion, w, h) &&
           !isCommittedMatch(renderedVersion, renderedW, renderedH, preparedVersion, w, h,
                             regionValid);
}

bool isRapidFollowupClick(bool hasLastClick,
                          std::chrono::steady_clock::time_point lastClickTime,
                          float lastClickX, float lastClickY, float x, float y,
                          std::chrono::steady_clock::time_point now) noexcept {
    if (!hasLastClick) return false;
    return (now - lastClickTime) <= kDoubleClickWindow &&
           std::hypot(x - lastClickX, y - lastClickY) <= kDoubleClickSlopPx;
}

bool shouldDrawHoverOverlay(bool hasCallback, bool hovered, bool hoverInside,
                            gfx::RectF box) noexcept {
    return hasCallback && hovered && hoverInside && validBounds(box);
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

ViewportState HoloViewport::makeViewportState(unsigned w, unsigned h,
                                              const HoloPalette& pal) const noexcept {
    ViewportState st{};
    st.fbWidth = w;
    st.fbHeight = h;
    st.hoverX = hoverX_;
    st.hoverY = hoverY_;
    st.hoverInside = hovered && hoverInside_;
    st.dragging = dragging_;
    st.orbit = orbit;
    st.geo = geo;
    st.palette = pal;
    return st;
}

void HoloViewport::renderIntoBuffers(unsigned w, unsigned h, float scale) {
    const HoloPalette pal = holoPalette(palettePreset);
    fb_.resizeFillBg(w, h, pal.bg);
    annotations_.clear();
    if (onRenderAnnotated || onRender) {
        const ViewportState st = makeViewportState(w, h, pal);
        if (onRenderAnnotated) {
            onRenderAnnotated(fb_, annotations_, st);
        } else {
            onRender(fb_, st);
        }
    }
    applyPostFx(fb_, afterglowBuf_, resolvedPostFx(scale), pal);
    preparedVersion_ = dirtyVersion_;
    preparedW_ = w;
    preparedH_ = h;
}

bool HoloViewport::needsPrepare(float scale) const noexcept {
    if (!visible || !validBounds(bounds)) return false;
    const unsigned w = targetPixelDim(bounds.width, scale, HoloFb::kMaxWidth);
    const unsigned h = targetPixelDim(bounds.height, scale, HoloFb::kMaxHeight);
    return needsRerender(w, h) &&
           !isPreparedMatch(preparedVersion_, preparedW_, preparedH_, dirtyVersion_, w, h);
}

void HoloViewport::prepareRender(float scale) {
    if (!visible || !validBounds(bounds)) return;
    const unsigned w = targetPixelDim(bounds.width, scale, HoloFb::kMaxWidth);
    const unsigned h = targetPixelDim(bounds.height, scale, HoloFb::kMaxHeight);
    if (needsPrepare(scale)) {
        renderIntoBuffers(w, h, scale);
    }
}

void HoloViewport::commitPrepared(ui::UiContext& c) {
    if (preparedVersion_ != dirtyVersion_ || preparedW_ == 0u || preparedH_ == 0u) return;
    if (c.sprites.atlas.maxPages() < 6u) {
        c.sprites.setMaxPages(6u);
    }
    auto region = c.sprites.updateStreaming(streamKey_, fb_.width(), fb_.height(),
                                            fb_.pixels(), fb_.strideBytes());
    if (region) {
        lastRegion_ = region;
        ++uploadCount_;
    }
    renderedVersion_ = preparedVersion_;
    renderedW_ = preparedW_;
    renderedH_ = preparedH_;
}

void HoloViewport::renderAndUpload(unsigned w, unsigned h, ui::UiContext& c) {
    renderIntoBuffers(w, h, c.scale);
    commitPrepared(c);
}

void HoloViewport::paint(gfx::Painter& p, ui::UiContext& c) {
    if (!validBounds(bounds)) return;
    const unsigned w = targetPixelDim(bounds.width, c.scale, HoloFb::kMaxWidth);
    const unsigned h = targetPixelDim(bounds.height, c.scale, HoloFb::kMaxHeight);
    const bool regionValid = regionIsValid(lastRegion_, c.sprites.atlas);
    if (shouldCommitPrepared(preparedVersion_, preparedW_, preparedH_, renderedVersion_,
                             renderedW_, renderedH_, dirtyVersion_, w, h, regionValid)) {
        commitPrepared(c);
    } else if (needsRerender(w, h) || !regionValid) {
        renderAndUpload(w, h, c);
    }
    if (!regionIsValid(lastRegion_, c.sprites.atlas)) return;
    p.setSpriteAtlas(&c.sprites.atlas);
    const gfx::RectF phys = c.physical(bounds);
    const std::uint16_t flags =
        resolveSpriteFlags(bilinearFilter, crispNearestWhenNative, renderedW_, renderedH_, phys);
    p.drawSprite(phys, *lastRegion_, {255, 255, 255, 255}, flags);
    renderAnnotations(p, c, annotations_, bounds, renderedW_, renderedH_);
    if (shouldDrawHoverOverlay(static_cast<bool>(onHoverOverlay), hovered, hoverInside_, bounds)) {
        onHoverOverlay(p, c,
                       makeViewportState(renderedW_, renderedH_, holoPalette(palettePreset)),
                       bounds);
    }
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
    const auto now = std::chrono::steady_clock::now();
    if (e.pressed) {
        c.focus(this, ui::FocusReason::Pointer);
        const bool isDoubleClick =
            e.clickCount >= 2u ||
            isRapidFollowupClick(hasLastClick_, lastClickTime_, lastClickX_, lastClickY_,
                                 e.x, e.y, now);
        if (isDoubleClick && onDoubleClicked) {
            hasLastClick_ = false;
            dragging_ = false;
            states.pressed = false;
            onDoubleClicked(clampUnit(hoverX_ / bounds.width),
                            clampUnit(hoverY_ / bounds.height), e.button);
            return true;
        }
        dragging_ = true;
        draggedPastThreshold_ = false;
        states.pressed = true;
        pressX_ = dragLastX_ = e.x;
        pressY_ = dragLastY_ = e.y;
        return true;
    }
    const bool wasClick = dragging_ && !draggedPastThreshold_ && hoverInside_;
    dragging_ = false;
    draggedPastThreshold_ = false;
    states.pressed = false;
    if (wasClick) {
        hasLastClick_ = true;
        lastClickX_ = e.x;
        lastClickY_ = e.y;
        lastClickTime_ = now;
        if (onClicked) {
            onClicked(clampUnit(hoverX_ / bounds.width), clampUnit(hoverY_ / bounds.height),
                      e.button);
        }
    } else {
        hasLastClick_ = false;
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
    const bool wasInside = hoverInside_;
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
    } else if (onHoverOverlay && (hoverInside_ || wasInside)) {
        requestFrame();
    }
    return false;
}

bool HoloViewport::onScroll(const ui::ScrollEvent& e, ui::UiContext&) {
    if (!states.enabled || !interactiveZoom || !std::isfinite(e.deltaY) || e.deltaY == 0.0f) {
        return false;
    }
    const float factor = e.deltaY < 0.0f ? 1.12f : (1.0f / 1.12f);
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
