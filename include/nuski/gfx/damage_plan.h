// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include "nuski/gfx/atlas.h"
#include "nuski/gfx/draw_list.h"
#include "nuski/gfx/types.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <vector>

namespace nuski::gfx {

struct RectI {
    std::int32_t x{}, y{}, width{}, height{};

    constexpr std::int32_t right() const noexcept { return x + width; }
    constexpr std::int32_t bottom() const noexcept { return y + height; }
    constexpr bool empty() const noexcept { return width <= 0 || height <= 0; }
    constexpr bool operator==(const RectI&) const = default;
};

RectF toOutwardRectF(RectI rect) noexcept;

struct DamagePlan {
    static constexpr unsigned kTileSize = 64;
    static constexpr std::size_t kMaxCoalescedRects = 4;

    unsigned width{};
    unsigned height{};
    unsigned tilesX{};
    unsigned tilesY{};
    unsigned dirtyTileCount{};
    bool fullRedraw{false};
    std::uint64_t frameHash{};
    std::span<const std::uint8_t> dirtyTiles{};
    std::array<RectI, kMaxCoalescedRects> damageRects{};
    std::size_t damageRectCount{};

    bool unchanged() const noexcept { return !fullRedraw && dirtyTileCount == 0; }
    std::span<const RectI> rects() const noexcept {
        return {damageRects.data(), damageRectCount};
    }
};

class DamageTracker {
public:
    static constexpr unsigned kTileSize = DamagePlan::kTileSize;
    static constexpr std::size_t kMaxCoalescedRects = DamagePlan::kMaxCoalescedRects;
    static constexpr std::uint64_t kMaxPixels = 64ull * 1024ull * 1024ull;

    static constexpr bool validDimensions(unsigned width, unsigned height) noexcept {
        if (width == 0 || height == 0) return false;
        const std::uint64_t w = width;
        const std::uint64_t h = height;
        const std::uint64_t maxDim = static_cast<std::uint64_t>(
            std::numeric_limits<std::int32_t>::max());
        if (w > maxDim || h > maxDim) return false;
        return w <= kMaxPixels / h;
    }

    static constexpr std::uint64_t tileCountFor(unsigned dim) noexcept {
        return (std::uint64_t(dim) + kTileSize - 1u) / kTileSize;
    }

    DamagePlan update(const DrawList& list, const SkylineAtlas& masks,
                      const SkylineAtlas& sprites, Rgba8 clearColor,
                      unsigned width, unsigned height, std::uint64_t surfaceEpoch = 0);

    DamagePlan plan(const DrawList& list, const SkylineAtlas& masks,
                    const SkylineAtlas& sprites, Rgba8 clearColor,
                    unsigned width, unsigned height, std::uint64_t surfaceEpoch = 0);

    void commit() noexcept;
    void invalidate() noexcept;

    bool hasHistory() const noexcept { return hasHistory_; }
    unsigned width() const noexcept { return width_; }
    unsigned height() const noexcept { return height_; }
    unsigned tilesX() const noexcept { return tilesX_; }
    unsigned tilesY() const noexcept { return tilesY_; }
    std::uint64_t lastFrameHash() const noexcept { return lastFrameHash_; }

    static void buildClipHashes(const DrawList& list, std::vector<std::uint64_t>& clipHashes);
    static void computeTileHashes(const DrawList& list, const SkylineAtlas& masks,
                                  const SkylineAtlas& sprites, Rgba8 clearColor,
                                  unsigned width, unsigned height, std::uint64_t surfaceEpoch,
                                  std::vector<std::uint64_t>& clipHashes,
                                  std::vector<std::uint64_t>& outTileHashes);
    static unsigned diffTileHashes(std::span<const std::uint64_t> prev,
                                   std::span<const std::uint64_t> next,
                                   std::vector<std::uint8_t>& dirtyTiles);
    static std::size_t coalesceDirtyTiles(std::span<const std::uint8_t> dirtyTiles,
                                          unsigned tilesX, unsigned tilesY,
                                          unsigned width, unsigned height,
                                          std::array<RectI, kMaxCoalescedRects>& outRects);
    static std::uint64_t digestTileHashes(std::span<const std::uint64_t> tileHashes,
                                          unsigned width, unsigned height,
                                          Rgba8 clearColor, std::uint64_t surfaceEpoch) noexcept;
    static bool isFullRedrawRatio(unsigned dirtyCount, std::size_t tileCount) noexcept {
        return std::uint64_t(dirtyCount) * 5u > std::uint64_t(tileCount) * 2u;
    }

private:
    struct AtlasEpochSnapshot {
        std::uint64_t identity{};
        std::vector<std::uint64_t> pageEpochs;
    };

    bool stateChanged(Rgba8 clearColor, unsigned width, unsigned height,
                      std::uint64_t surfaceEpoch) const noexcept;
    bool detectAtlasEpochReset(const SkylineAtlas& atlas,
                               const AtlasEpochSnapshot& prev) const noexcept;
    static void snapshotAtlasEpochs(const SkylineAtlas& atlas, AtlasEpochSnapshot& dst);
    DamagePlan buildFullPlan(unsigned width, unsigned height, unsigned tilesX, unsigned tilesY,
                             std::uint64_t frameHash);
    DamagePlan buildPartialPlan(unsigned width, unsigned height, unsigned tilesX, unsigned tilesY,
                                unsigned dirtyCount, std::uint64_t frameHash);

    unsigned width_{}, height_{};
    unsigned tilesX_{}, tilesY_{};
    Rgba8 cachedClearColor_{};
    std::uint64_t cachedSurfaceEpoch_{};
    std::uint64_t lastFrameHash_{};
    bool hasHistory_{false};
    bool hasPending_{false};

    unsigned pendingWidth_{}, pendingHeight_{};
    unsigned pendingTilesX_{}, pendingTilesY_{};
    Rgba8 pendingClearColor_{};
    std::uint64_t pendingSurfaceEpoch_{};
    std::uint64_t pendingFrameHash_{};

    AtlasEpochSnapshot maskEpochs_{};
    AtlasEpochSnapshot spriteEpochs_{};
    AtlasEpochSnapshot pendingMaskEpochs_{};
    AtlasEpochSnapshot pendingSpriteEpochs_{};

    std::vector<std::uint64_t> clipHashes_;
    std::vector<std::uint64_t> tileHashes_;
    std::vector<std::uint64_t> nextTileHashes_;
    std::vector<std::uint8_t> dirtyTiles_;
};

} // namespace nuski::gfx
