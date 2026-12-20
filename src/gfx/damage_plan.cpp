// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "nuski/gfx/damage_plan.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <utility>

namespace nuski::gfx {
namespace {

struct IntBox {
    unsigned x0{}, y0{}, x1{}, y1{};
};

struct ScanBounds {
    int left{}, right{}, top{}, bottom{};
    bool empty() const noexcept { return left >= right || top >= bottom; }
};

constexpr std::uint64_t kFnvOffset = 14695981039346656037ull;

std::uint64_t mixHash(std::uint64_t h, std::uint64_t v) noexcept {
    h ^= v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
    h *= 0xbf58476d1ce4e5b9ull;
    h ^= h >> 31;
    return h;
}

std::uint64_t hashClipRect(std::uint64_t parentHash, const ClipRect& clip) noexcept {
    const auto words = std::bit_cast<std::array<std::uint64_t, 4>>(clip);
    std::uint64_t h = mixHash(parentHash, 0xc6a4a7935bd1e995ull);
    for (const auto w : words) h = mixHash(h, w);
    return h;
}

std::uint64_t hashPrim(const DrawPrim& p, std::uint64_t clipHash,
                       const SkylineAtlas& masks, const SkylineAtlas& sprites) noexcept {
    const auto words = std::bit_cast<std::array<std::uint64_t, 8>>(p);
    std::uint64_t h = mixHash(clipHash, 0x9e3779b97f4a7c15ull);
    for (const auto w : words) h = mixHash(h, w);
    if (p.kind == std::uint8_t(PrimKind::GlyphMask)) {
        h = mixHash(h, masks.identity());
        h = mixHash(h, masks.pageMutationSerial(p.atlas_page));
        h = mixHash(h, masks.pageEpoch(p.atlas_page));
    } else if (p.kind == std::uint8_t(PrimKind::SpriteRgba)) {
        h = mixHash(h, sprites.identity());
        h = mixHash(h, sprites.pageMutationSerial(p.atlas_page));
        h = mixHash(h, sprites.pageEpoch(p.atlas_page));
    }
    return h;
}

int clampLimitInt(unsigned limit) noexcept {
    return static_cast<int>(
        std::min<unsigned>(limit, static_cast<unsigned>(std::numeric_limits<int>::max())));
}

int scanStart(float value, unsigned limit) noexcept {
    const int maxLimit = clampLimitInt(limit);
    if (!std::isfinite(value)) {
        return !std::isnan(value) && std::signbit(value) ? 0 : maxLimit;
    }
    return static_cast<int>(std::clamp(std::floor(double(value) - 0.5), 0.0, double(maxLimit)));
}

int scanEnd(float value, unsigned limit) noexcept {
    const int maxLimit = clampLimitInt(limit);
    if (!std::isfinite(value)) {
        return !std::isnan(value) && !std::signbit(value) ? maxLimit : 0;
    }
    return static_cast<int>(std::clamp(std::ceil(double(value) + 0.5), 0.0, double(maxLimit)));
}

int clipEdge(float value, unsigned limit) noexcept {
    const int maxLimit = clampLimitInt(limit);
    if (!std::isfinite(value)) {
        return !std::isnan(value) && !std::signbit(value) ? maxLimit : 0;
    }
    return static_cast<int>(std::clamp(std::ceil(double(value) - 0.5), 0.0, double(maxLimit)));
}

bool hasFinitePrimBounds(const DrawPrim& p) noexcept {
    return std::isfinite(p.x0) && std::isfinite(p.y0) &&
           std::isfinite(p.x1) && std::isfinite(p.y1);
}

bool hasNanClip(RectF b) noexcept {
    return std::isnan(b.x) || std::isnan(b.y) || std::isnan(b.width) || std::isnan(b.height);
}

bool canUseFastClip(const DrawList& list, std::uint16_t clipId,
                    unsigned width, unsigned height) noexcept {
    return !list.clipHasRoundedAncestor(clipId) && width <= 8388608u && height <= 8388608u;
}

ScanBounds primScanBounds(const DrawList& list, const DrawPrim& p,
                          unsigned width, unsigned height) noexcept {
    if (!hasFinitePrimBounds(p)) return {};
    const auto b = list.clipBounds(p.clip_id);
    if (hasNanClip(b)) return {};
    if (canUseFastClip(list, p.clip_id, width, height)) {
        return {std::max(scanStart(p.x0, width), clipEdge(b.x, width)),
                std::min(scanEnd(p.x1, width), clipEdge(b.right(), width)),
                std::max(scanStart(p.y0, height), clipEdge(b.y, height)),
                std::min(scanEnd(p.y1, height), clipEdge(b.bottom(), height))};
    }
    return {scanStart(std::max(b.x, p.x0), width), scanEnd(std::min(b.right(), p.x1), width),
            scanStart(std::max(b.y, p.y0), height), scanEnd(std::min(b.bottom(), p.y1), height)};
}

float roundDown(std::int64_t v) noexcept {
    const float f = static_cast<float>(v);
    return double(f) > double(v) ? std::nextafter(f, -std::numeric_limits<float>::infinity()) : f;
}

float roundUp(std::int64_t v) noexcept {
    const float f = static_cast<float>(v);
    return double(f) < double(v) ? std::nextafter(f, std::numeric_limits<float>::infinity()) : f;
}

float outwardSpan(float fx0, std::int64_t x1) noexcept {
    const double target = double(roundUp(x1)) - double(fx0);
    float span = static_cast<float>(target);
    if (double(span) < target) span = std::nextafter(span, std::numeric_limits<float>::infinity());
    return span;
}

IntBox uniteBoxes(IntBox a, IntBox b) noexcept {
    return {std::min(a.x0, b.x0), std::min(a.y0, b.y0),
            std::max(a.x1, b.x1), std::max(a.y1, b.y1)};
}

std::uint64_t boxArea(IntBox b) noexcept {
    return std::uint64_t(b.x1 - b.x0) * std::uint64_t(b.y1 - b.y0);
}

std::uint64_t mergeWaste(IntBox a, IntBox b) noexcept {
    const std::uint64_t combined = boxArea(uniteBoxes(a, b));
    const std::uint64_t parts = boxArea(a) + boxArea(b);
    return combined > parts ? combined - parts : 0;
}

void collapseToBoundingBox(std::vector<IntBox>& boxes, IntBox run) {
    IntBox bounds = run;
    for (const auto& b : boxes) bounds = uniteBoxes(bounds, b);
    boxes.assign(1, bounds);
}

void appendDamagedRun(std::vector<IntBox>& boxes, bool& collapsed, IntBox run) {
    if (collapsed) {
        boxes[0] = uniteBoxes(boxes[0], run);
        return;
    }
    for (auto& existing : boxes) {
        if (existing.x0 == run.x0 && existing.x1 == run.x1 && existing.y1 == run.y0) {
            existing.y1 = run.y1;
            return;
        }
    }
    if (boxes.size() >= 16) {
        collapseToBoundingBox(boxes, run);
        collapsed = true;
        return;
    }
    boxes.push_back(run);
}

void collectRowRuns(std::span<const std::uint8_t> dirtyTiles, unsigned ty,
                    unsigned tilesX, unsigned width, unsigned height,
                    std::vector<IntBox>& boxes, bool& collapsed) {
    const std::size_t rowOff = std::size_t(ty) * tilesX;
    const unsigned y0 = ty * DamageTracker::kTileSize;
    const unsigned y1 = std::min(y0 + DamageTracker::kTileSize, height);
    unsigned tx = 0;
    while (tx < tilesX) {
        if (dirtyTiles[rowOff + tx] == 0) {
            ++tx;
            continue;
        }
        const unsigned start = tx;
        while (tx < tilesX && dirtyTiles[rowOff + tx] != 0) ++tx;
        appendDamagedRun(boxes, collapsed,
                         {start * DamageTracker::kTileSize, y0,
                          std::min(tx * DamageTracker::kTileSize, width), y1});
    }
}

std::pair<std::size_t, std::size_t> findBestMergePair(const std::vector<IntBox>& boxes) noexcept {
    std::size_t bestI = 0;
    std::size_t bestJ = 1;
    std::uint64_t bestCost = std::numeric_limits<std::uint64_t>::max();
    for (std::size_t i = 0; i < boxes.size(); ++i) {
        for (std::size_t j = i + 1; j < boxes.size(); ++j) {
            const std::uint64_t cost = mergeWaste(boxes[i], boxes[j]);
            if (cost < bestCost) {
                bestCost = cost;
                bestI = i;
                bestJ = j;
            }
        }
    }
    return {bestI, bestJ};
}

void reduceBoxesToLimit(std::vector<IntBox>& boxes, std::size_t maxRects) noexcept {
    while (boxes.size() > maxRects) {
        const auto [i, j] = findBestMergePair(boxes);
        boxes[i] = uniteBoxes(boxes[i], boxes[j]);
        boxes.erase(boxes.begin() + static_cast<std::ptrdiff_t>(j));
    }
}

void mixPrimIntoTiles(std::vector<std::uint64_t>& tileHashes, unsigned tilesX,
                      unsigned tilesY, ScanBounds box, std::uint64_t primHash) noexcept {
    const unsigned tx0 = unsigned(box.left) / DamageTracker::kTileSize;
    const unsigned tx1 = unsigned(box.right - 1) / DamageTracker::kTileSize;
    const unsigned ty0 = unsigned(box.top) / DamageTracker::kTileSize;
    const unsigned ty1 = unsigned(box.bottom - 1) / DamageTracker::kTileSize;
    if (tx1 >= tilesX || ty1 >= tilesY) return;
    for (unsigned ty = ty0; ty <= ty1; ++ty) {
        const std::size_t rowOff = std::size_t(ty) * tilesX;
        for (unsigned tx = tx0; tx <= tx1; ++tx) {
            tileHashes[rowOff + tx] = mixHash(tileHashes[rowOff + tx], primHash);
        }
    }
}

} // namespace

RectF toOutwardRectF(RectI rect) noexcept {
    if (rect.empty()) return {};
    const std::int64_t x0 = rect.x;
    const std::int64_t y0 = rect.y;
    const std::int64_t x1 = x0 + rect.width;
    const std::int64_t y1 = y0 + rect.height;
    const float fx0 = roundDown(x0);
    const float fy0 = roundDown(y0);
    return {fx0, fy0, outwardSpan(fx0, x1), outwardSpan(fy0, y1)};
}

void DamageTracker::buildClipHashes(const DrawList& list, std::vector<std::uint64_t>& clipHashes) {
    const auto clips = list.clips();
    const auto parents = list.clipParents();
    clipHashes.resize(clips.size());
    if (clips.empty()) return;
    clipHashes[0] = kFnvOffset;
    for (std::size_t i = 1; i < clips.size(); ++i) {
        clipHashes[i] = hashClipRect(clipHashes[parents[i]], clips[i]);
    }
}

void DamageTracker::computeTileHashes(const DrawList& list, const SkylineAtlas& masks,
                                      const SkylineAtlas& sprites, Rgba8 clearColor,
                                      unsigned width, unsigned height, std::uint64_t surfaceEpoch,
                                      std::vector<std::uint64_t>& clipHashes,
                                      std::vector<std::uint64_t>& outTileHashes) {
    if (!validDimensions(width, height)) {
        outTileHashes.clear();
        return;
    }
    buildClipHashes(list, clipHashes);
    const std::uint64_t tilesX64 = tileCountFor(width);
    const std::uint64_t tilesY64 = tileCountFor(height);
    const std::uint64_t tileCount64 = tilesX64 * tilesY64;
    const unsigned tilesX = static_cast<unsigned>(tilesX64);
    const unsigned tilesY = static_cast<unsigned>(tilesY64);
    const std::uint64_t seed = mixHash(mixHash(kFnvOffset, clearColor.pack()), surfaceEpoch);
    outTileHashes.assign(static_cast<std::size_t>(tileCount64), seed);
    for (const auto& prim : list.prims()) {
        const ScanBounds box = primScanBounds(list, prim, width, height);
        if (box.empty()) continue;
        const std::uint64_t ph = hashPrim(prim, clipHashes[prim.clip_id], masks, sprites);
        mixPrimIntoTiles(outTileHashes, tilesX, tilesY, box, ph);
    }
}

unsigned DamageTracker::diffTileHashes(std::span<const std::uint64_t> prev,
                                       std::span<const std::uint64_t> next,
                                       std::vector<std::uint8_t>& dirtyTiles) {
    const std::size_t tileCount = next.size();
    if (prev.size() != tileCount) {
        dirtyTiles.assign(tileCount, 1);
        return static_cast<unsigned>(
            std::min<std::size_t>(tileCount, std::numeric_limits<unsigned>::max()));
    }
    dirtyTiles.assign(tileCount, 0);
    unsigned dirtyCount = 0;
    for (std::size_t i = 0; i < tileCount; ++i) {
        if (prev[i] != next[i]) {
            dirtyTiles[i] = 1;
            ++dirtyCount;
        }
    }
    return dirtyCount;
}

std::size_t DamageTracker::coalesceDirtyTiles(std::span<const std::uint8_t> dirtyTiles,
                                              unsigned tilesX, unsigned tilesY,
                                              unsigned width, unsigned height,
                                              std::array<RectI, kMaxCoalescedRects>& outRects) {
    if (!validDimensions(width, height)) return 0;
    if (tilesX != tileCountFor(width) || tilesY != tileCountFor(height)) return 0;
    const std::uint64_t totalTiles = std::uint64_t(tilesX) * std::uint64_t(tilesY);
    if (totalTiles == 0 || dirtyTiles.size() < totalTiles) return 0;
    std::vector<IntBox> boxes;
    bool collapsed = false;
    for (unsigned ty = 0; ty < tilesY; ++ty) {
        collectRowRuns(dirtyTiles, ty, tilesX, width, height, boxes, collapsed);
    }
    reduceBoxesToLimit(boxes, kMaxCoalescedRects);
    const std::size_t count = std::min(boxes.size(), kMaxCoalescedRects);
    for (std::size_t i = 0; i < count; ++i) {
        const IntBox& b = boxes[i];
        outRects[i] = {static_cast<std::int32_t>(b.x0), static_cast<std::int32_t>(b.y0),
                       static_cast<std::int32_t>(b.x1 - b.x0),
                       static_cast<std::int32_t>(b.y1 - b.y0)};
    }
    return count;
}

std::uint64_t DamageTracker::digestTileHashes(std::span<const std::uint64_t> tileHashes,
                                              unsigned width, unsigned height,
                                              Rgba8 clearColor,
                                              std::uint64_t surfaceEpoch) noexcept {
    std::uint64_t h = kFnvOffset;
    h = mixHash(h, (std::uint64_t(width) << 32) | height);
    h = mixHash(h, clearColor.pack());
    h = mixHash(h, surfaceEpoch);
    for (const std::uint64_t th : tileHashes) {
        h = mixHash(h, th);
    }
    return h == 0 ? 1ull : h;
}

bool DamageTracker::stateChanged(Rgba8 clearColor, unsigned width, unsigned height,
                                 std::uint64_t surfaceEpoch) const noexcept {
    if (!hasHistory_) return true;
    if (width != width_ || height != height_) return true;
    if (clearColor != cachedClearColor_) return true;
    return surfaceEpoch != cachedSurfaceEpoch_;
}

bool DamageTracker::detectAtlasEpochReset(const SkylineAtlas& atlas,
                                          const AtlasEpochSnapshot& prev) const noexcept {
    if (!hasHistory_) return false;
    if (prev.identity != atlas.identity()) return true;
    const unsigned count = atlas.pageCount();
    if (count < prev.pageEpochs.size()) return true;
    for (unsigned i = 0; i < prev.pageEpochs.size(); ++i) {
        if (atlas.pageEpoch(i) != prev.pageEpochs[i]) return true;
    }
    return false;
}

void DamageTracker::snapshotAtlasEpochs(const SkylineAtlas& atlas, AtlasEpochSnapshot& dst) {
    dst.identity = atlas.identity();
    const unsigned count = atlas.pageCount();
    dst.pageEpochs.resize(count);
    for (unsigned i = 0; i < count; ++i) {
        dst.pageEpochs[i] = atlas.pageEpoch(i);
    }
}

DamagePlan DamageTracker::buildFullPlan(unsigned width, unsigned height,
                                        unsigned tilesX, unsigned tilesY,
                                        std::uint64_t frameHash) {
    if (!validDimensions(width, height)) {
        dirtyTiles_.clear();
        return {};
    }
    const std::uint64_t tileCount64 = std::uint64_t(tilesX) * std::uint64_t(tilesY);
    if (tileCount64 == 0 || tileCount64 > std::numeric_limits<unsigned>::max()) {
        dirtyTiles_.clear();
        return {};
    }
    const std::size_t tileCount = static_cast<std::size_t>(tileCount64);
    dirtyTiles_.assign(tileCount, 1);
    DamagePlan out{};
    out.width = width;
    out.height = height;
    out.tilesX = tilesX;
    out.tilesY = tilesY;
    out.dirtyTileCount = static_cast<unsigned>(tileCount64);
    out.fullRedraw = true;
    out.frameHash = frameHash;
    out.dirtyTiles = dirtyTiles_;
    out.damageRects[0] = {0, 0, static_cast<std::int32_t>(width), static_cast<std::int32_t>(height)};
    out.damageRectCount = 1;
    return out;
}

DamagePlan DamageTracker::buildPartialPlan(unsigned width, unsigned height,
                                           unsigned tilesX, unsigned tilesY,
                                           unsigned dirtyCount, std::uint64_t frameHash) {
    DamagePlan out{};
    out.width = width;
    out.height = height;
    out.tilesX = tilesX;
    out.tilesY = tilesY;
    out.dirtyTileCount = dirtyCount;
    out.fullRedraw = false;
    out.frameHash = frameHash;
    out.dirtyTiles = dirtyTiles_;
    if (dirtyCount > 0) {
        out.damageRectCount = coalesceDirtyTiles(dirtyTiles_, tilesX, tilesY,
                                                 width, height, out.damageRects);
    }
    return out;
}

DamagePlan DamageTracker::plan(const DrawList& list, const SkylineAtlas& masks,
                               const SkylineAtlas& sprites, Rgba8 clearColor,
                               unsigned width, unsigned height, std::uint64_t surfaceEpoch) {
    hasPending_ = false;
    if (!validDimensions(width, height)) {
        dirtyTiles_.clear();
        return {};
    }
    const unsigned tilesX = static_cast<unsigned>(tileCountFor(width));
    const unsigned tilesY = static_cast<unsigned>(tileCountFor(height));
    computeTileHashes(list, masks, sprites, clearColor, width, height,
                      surfaceEpoch, clipHashes_, nextTileHashes_);
    const std::uint64_t frameHash =
        digestTileHashes(nextTileHashes_, width, height, clearColor, surfaceEpoch);
    pendingWidth_ = width;
    pendingHeight_ = height;
    pendingTilesX_ = tilesX;
    pendingTilesY_ = tilesY;
    pendingClearColor_ = clearColor;
    pendingSurfaceEpoch_ = surfaceEpoch;
    pendingFrameHash_ = frameHash;
    snapshotAtlasEpochs(masks, pendingMaskEpochs_);
    snapshotAtlasEpochs(sprites, pendingSpriteEpochs_);
    hasPending_ = true;

    const bool forceFull = stateChanged(clearColor, width, height, surfaceEpoch) ||
                           detectAtlasEpochReset(masks, maskEpochs_) ||
                           detectAtlasEpochReset(sprites, spriteEpochs_) ||
                           tileHashes_.size() != nextTileHashes_.size();
    if (forceFull) {
        return buildFullPlan(width, height, tilesX, tilesY, frameHash);
    }
    const unsigned dirtyCount = diffTileHashes(tileHashes_, nextTileHashes_, dirtyTiles_);
    if (isFullRedrawRatio(dirtyCount, nextTileHashes_.size())) {
        return buildFullPlan(width, height, tilesX, tilesY, frameHash);
    }
    return buildPartialPlan(width, height, tilesX, tilesY, dirtyCount, frameHash);
}

void DamageTracker::commit() noexcept {
    if (!hasPending_) return;
    tileHashes_.swap(nextTileHashes_);
    width_ = pendingWidth_;
    height_ = pendingHeight_;
    tilesX_ = pendingTilesX_;
    tilesY_ = pendingTilesY_;
    cachedClearColor_ = pendingClearColor_;
    cachedSurfaceEpoch_ = pendingSurfaceEpoch_;
    lastFrameHash_ = pendingFrameHash_;
    maskEpochs_.identity = pendingMaskEpochs_.identity;
    maskEpochs_.pageEpochs.swap(pendingMaskEpochs_.pageEpochs);
    spriteEpochs_.identity = pendingSpriteEpochs_.identity;
    spriteEpochs_.pageEpochs.swap(pendingSpriteEpochs_.pageEpochs);
    hasHistory_ = true;
    hasPending_ = false;
}

DamagePlan DamageTracker::update(const DrawList& list, const SkylineAtlas& masks,
                                 const SkylineAtlas& sprites, Rgba8 clearColor,
                                 unsigned width, unsigned height, std::uint64_t surfaceEpoch) {
    const DamagePlan result = plan(list, masks, sprites, clearColor, width, height, surfaceEpoch);
    commit();
    return result;
}

void DamageTracker::invalidate() noexcept {
    hasHistory_ = false;
    hasPending_ = false;
    tileHashes_.clear();
}

} // namespace nuski::gfx
