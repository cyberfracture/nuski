// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "nuski/gfx/draw_list.h"
#include "nuski/gfx/sdf_common.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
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

bool sameClipBits(const ClipRect& a, const ClipRect& b) {
    return std::memcmp(&a, &b, sizeof(ClipRect)) == 0;
}

std::uint64_t hashClipKey(std::uint16_t parent, const ClipRect& clip) {
    const auto words = std::bit_cast<std::array<std::uint32_t, 8>>(clip);
    std::uint64_t h = 14695981039346656037ull ^ parent;
    h *= 1099511628211ull;
    for (const auto w : words) {
        h ^= w;
        h *= 1099511628211ull;
    }
    h ^= h >> 33;
    h *= 0xff51afd7ed558ccdull;
    h ^= h >> 33;
    return h;
}

float sanitizeFinite(float value) noexcept {
    return std::isfinite(value) ? value : 0.0f;
}

void sanitizePrimParams(DrawPrim& prim) noexcept {
    prim.p0 = sanitizeFinite(prim.p0);
    prim.p1 = sanitizeFinite(prim.p1);
    prim.p2 = sanitizeFinite(prim.p2);
    prim.p3 = sanitizeFinite(prim.p3);
    prim.aux0 = sanitizeFinite(prim.aux0);
    prim.aux1 = sanitizeFinite(prim.aux1);
}

std::size_t nextTableSize(std::size_t minEntries) {
    std::size_t size = 16;
    const std::size_t target = std::max<std::size_t>(minEntries, 1) * 2;
    while (size < target) size <<= 1;
    return size;
}

RectF primCullBox(const DrawPrim& prim, RectF raw) noexcept {
    if ((prim.flags & Rotated) == 0 || prim.kind == static_cast<std::uint8_t>(PrimKind::Capsule)) {
        return raw;
    }
    const float c = sdf::unpackRotCos(prim.reserved);
    const float s = sdf::unpackRotSin(prim.reserved);
    const float rx = sdf::rotatedHalfExtentX(raw.width * 0.5f, raw.height * 0.5f, c, s);
    const float ry = sdf::rotatedHalfExtentY(raw.width * 0.5f, raw.height * 0.5f, c, s);
    const float cx = (prim.x0 + prim.x1) * 0.5f;
    const float cy = (prim.y0 + prim.y1) * 0.5f;
    return {cx - rx, cy - ry, 2.0f * rx, 2.0f * ry};
}

} // namespace

DrawList::DrawList() {
    clear();
}

void DrawList::growClipTable(std::size_t minEntries) {
    const std::size_t clamped = std::min<std::size_t>(minEntries, emptyClip);
    const std::size_t needed = nextTableSize(clamped);
    if (clipTable_.size() >= needed) return;
    clipTable_.assign(needed, 0);
    const std::size_t mask = needed - 1;
    for (std::size_t i = 1; i < clips_.size(); ++i) {
        std::size_t slot = static_cast<std::size_t>(hashClipKey(parents_[i], clips_[i])) & mask;
        while (clipTable_[slot] != 0) slot = (slot + 1) & mask;
        clipTable_[slot] = static_cast<std::uint16_t>(i);
    }
}

void DrawList::reserve(std::size_t primCount, std::size_t clipCount) {
    prims_.reserve(primCount);
    clips_.reserve(clipCount);
    parents_.reserve(clipCount);
    bounds_.reserve(clipCount);
    hasRoundedAncestor_.reserve(clipCount);
    stack_.reserve(clipCount);
    if (clipCount > 1) growClipTable(clipCount);
}

void DrawList::clear() {
    constexpr float extent = std::numeric_limits<float>::max() / 4;
    prims_.clear();
    clips_.clear();
    clips_.push_back({-extent, -extent, extent, extent, 0, 0, 0, 0});
    parents_.clear();
    parents_.push_back(0);
    bounds_.clear();
    bounds_.push_back({-extent, -extent, 2 * extent, 2 * extent});
    hasRoundedAncestor_.clear();
    hasRoundedAncestor_.push_back(0);
    stack_.clear();
    stack_.push_back(0);
    std::fill(clipTable_.begin(), clipTable_.end(), std::uint16_t{0});
}

std::uint16_t DrawList::internClip(ClipRect clip, RectF bounds, std::uint16_t parent) {
    if (clipTable_.empty() || clips_.size() * 2 >= clipTable_.size()) {
        growClipTable(clips_.size() + 1);
    }
    const std::size_t mask = clipTable_.size() - 1;
    std::size_t slot = static_cast<std::size_t>(hashClipKey(parent, clip)) & mask;
    while (clipTable_[slot] != 0) {
        const auto id = clipTable_[slot];
        if (parents_[id] == parent && sameClipBits(clips_[id], clip)) return id;
        slot = (slot + 1) & mask;
    }
    if (clips_.size() >= emptyClip) return emptyClip;
    const auto id = static_cast<std::uint16_t>(clips_.size());
    clips_.push_back(clip);
    parents_.push_back(parent);
    bounds_.push_back(bounds);
    hasRoundedAncestor_.push_back(
        static_cast<std::uint8_t>(rounded(clip) || hasRoundedAncestor_[parent] != 0));
    clipTable_[slot] = id;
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

void DrawList::appendFill(RectF box, Rgba8 color, std::uint32_t semanticId) {
    const auto clip = stack_.back();
    if (clip == emptyClip) return;
    // Use the same reconstructed bounds as append(), including subpixel collapse.
    const float right = box.right(), bottom = box.bottom();
    const RectF raw{box.x, box.y, right - box.x, bottom - box.y};
    if (!finiteBox(raw) || raw.empty() || raw.intersected(clipBounds(clip)).empty()) return;
    // All parameters and flags of a plain fill are zero. Construct once in place.
    auto& p = prims_.emplace_back();
    p.x0 = box.x;
    p.y0 = box.y;
    p.x1 = right;
    p.y1 = bottom;
    p.fill_rgba = color.a == 255 ? color.pack() : color.premultiply().pack();
    p.clip_id = clip;
    p.kind = std::uint8_t(PrimKind::RoundedRect);
    p.semantic_id = semanticId;
}

void DrawList::append(DrawPrim prim) {
    const auto clip = stack_.back();
    if (clip == emptyClip) return;
    const RectF raw{prim.x0, prim.y0, prim.x1 - prim.x0, prim.y1 - prim.y0};
    if (!finiteBox(raw) || raw.empty()) return;
    const RectF box = primCullBox(prim, raw);
    if (!finiteBox(box) || box.intersected(clipBounds(clip)).empty()) return;
    sanitizePrimParams(prim);
    prim.clip_id = clip;
    prims_.push_back(prim);
}

} // namespace nuski::gfx
