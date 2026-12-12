#include "nuski/gfx/draw_list.h"

#include <limits>

namespace nuski::gfx {

namespace {

bool finiteBox(RectF box) {
    return std::isfinite(box.x) && std::isfinite(box.y) &&
           std::isfinite(box.right()) && std::isfinite(box.bottom());
}

bool rounded(ClipRect clip) {
    return clip.r_tl > 0 || clip.r_tr > 0 || clip.r_br > 0 || clip.r_bl > 0;
}

} // namespace

DrawList::DrawList() {
    clear();
}

void DrawList::reserve(std::size_t primCount, std::size_t clipCount) {
    prims_.reserve(primCount);
    clips_.reserve(clipCount);
    parents_.reserve(clipCount);
    bounds_.reserve(clipCount);
    stack_.reserve(clipCount);
}

void DrawList::clear() {
    constexpr float extent = std::numeric_limits<float>::max() / 4;
    prims_.clear();
    clips_.assign(1, {-extent, -extent, extent, extent, 0, 0, 0, 0});
    parents_.assign(1, 0);
    bounds_.assign(1, {-extent, -extent, 2 * extent, 2 * extent});
    stack_.assign(1, 0);
}

std::uint16_t DrawList::internClip(ClipRect clip, RectF bounds, std::uint16_t parent) {
    for (std::size_t i = 1; i < clips_.size(); ++i) {
        if (parents_[i] == parent && clips_[i] == clip) return static_cast<std::uint16_t>(i);
    }
    if (clips_.size() >= emptyClip) return emptyClip;
    const auto id = static_cast<std::uint16_t>(clips_.size());
    clips_.push_back(clip);
    parents_.push_back(parent);
    bounds_.push_back(bounds);
    return id;
}

void DrawList::pushClip(RectF box, CornerRadii radii) {
    const auto parent = stack_.back();
    if (parent == emptyClip || box.empty() || !finiteBox(box)) {
        stack_.push_back(emptyClip);
        return;
    }
    const auto bounds = box.intersected(clipBounds(parent));
    if (bounds.empty()) {
        stack_.push_back(emptyClip);
        return;
    }
    const auto r = radii.fitted(box);
    ClipRect clip{box.x, box.y, box.right(), box.bottom(), r.tl, r.tr, r.br, r.bl};
    auto ancestor = parent;
    if (!rounded(clip)) {
        clip = {bounds.x, bounds.y, bounds.right(), bounds.bottom(), 0, 0, 0, 0};
        while (ancestor != 0 && !rounded(clips_[ancestor])) ancestor = parents_[ancestor];
    }
    if (clip == clips_[parent]) {
        stack_.push_back(parent);
        return;
    }
    stack_.push_back(internClip(clip, bounds, ancestor));
}

void DrawList::popClip() {
    if (stack_.size() > 1) stack_.pop_back();
}

void DrawList::append(DrawPrim prim) {
    const auto clip = stack_.back();
    if (clip == emptyClip) return;
    const RectF box{prim.x0, prim.y0, prim.x1 - prim.x0, prim.y1 - prim.y0};
    if (!finiteBox(box) || box.intersected(clipBounds(clip)).empty()) return;
    prim.clip_id = clip;
    prims_.push_back(prim);
}

} // namespace nuski::gfx
