// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace nuski::gfx {

enum class AtlasFormat : std::uint8_t { R8 = 1, RGBA8 = 4 };

struct AtlasRect {
    std::uint16_t x{}, y{}, width{}, height{};

    constexpr bool empty() const { return width == 0 || height == 0; }
    constexpr bool operator==(const AtlasRect&) const = default;
};

struct AtlasRegion {
    AtlasRect rect;
    std::uint8_t page{};
    std::uint64_t epoch{};
};

class SkylineAtlas {
public:
    static constexpr unsigned initialSize = 1024;
    static constexpr unsigned maxSize = 2048;

    // RGBA8 texels are premultiplied sRGB. Upload rows are tightly packed by default.
    explicit SkylineAtlas(AtlasFormat format, unsigned maxPages = 4);
    SkylineAtlas(const SkylineAtlas& other);
    SkylineAtlas& operator=(const SkylineAtlas& other);
    SkylineAtlas(SkylineAtlas&& other) noexcept;
    SkylineAtlas& operator=(SkylineAtlas&& other) noexcept;
    ~SkylineAtlas() = default;
    std::optional<AtlasRegion> allocate(unsigned width, unsigned height);
    std::optional<AtlasRegion> allocateStreaming(unsigned width, unsigned height,
                                                 std::optional<unsigned> excludePage = std::nullopt);
    bool write(AtlasRegion region, std::span<const std::uint8_t> pixels, std::size_t stride = 0);
    bool valid(AtlasRegion region) const;

    // A fence token pins a page until that exact token is released.
    bool pinPage(unsigned page, std::uint64_t frameFence);
    bool pinPageForRead(unsigned page, std::uint64_t frameFence);
    bool pageReadPinned(unsigned page) const noexcept;
    bool pageStreaming(unsigned page) const noexcept;
    unsigned maxPages() const noexcept { return maxPages_; }
    void setMaxPages(unsigned maxPages);
    bool resetStreamingPageIfUnpinned(unsigned page);
    void releaseFrameFence(std::uint64_t frameFence);
    void touchPage(unsigned page);
    void touchPage(unsigned page) const;

    std::uint64_t identity() const noexcept { return identity_; }
    AtlasFormat format() const { return format_; }
    unsigned pageCount() const { return static_cast<unsigned>(pages_.size()); }
    unsigned pageSize(unsigned page) const;
    std::uint64_t pageEpoch(unsigned page) const;
    // Changes for overwrites and growth, but not for first writes to new slots.
    std::uint64_t pageContentEpoch(unsigned page) const;
    std::uint64_t pageMutationSerial(unsigned page) const;
    std::span<const std::uint8_t> pagePixels(unsigned page) const;
    AtlasRect dirtyRect(unsigned page) const;
    // Per-consumer history is independent of the legacy dirty rectangle.
    AtlasRect dirtyRectSince(unsigned page, std::uint64_t sinceSerial) const noexcept;
    void clearDirty(unsigned page);

private:
    struct Shelf { unsigned y, height, nextX; };
    struct Page {
        unsigned size{}, nextY{};
        std::uint64_t epoch{};
        std::uint64_t mutationSerial{};
        std::uint64_t contentEpoch{1};
        mutable std::uint64_t lastUsedTick{};
        bool streaming{false};
        struct Mutation {
            std::uint64_t serial{};
            AtlasRect rect;
            bool fullPage{};
        };
        std::array<Mutation, 64> history{};
        std::vector<Shelf> shelves;
        std::vector<std::uint64_t> fences;
        std::vector<std::uint64_t> readFences;
        std::vector<AtlasRect> freshSlots;
        std::vector<std::uint8_t> pixels;
        AtlasRect dirty;

        std::optional<AtlasRect> place(unsigned width, unsigned height);
        void markDirty(AtlasRect rect, bool fullPage = false);
        bool unlocked() const { return fences.empty() && readFences.empty(); }
    };

    void grow(Page& page);
    bool consumeFreshSlot(Page& page, AtlasRect rect);
    std::optional<unsigned> findEvictablePage(bool streaming,
                                              std::optional<unsigned> excludePage = std::nullopt) const;
    std::optional<AtlasRegion> placeOnPage(unsigned index, unsigned width, unsigned height,
                                           bool growPage);
    std::optional<AtlasRegion> placeExisting(unsigned width, unsigned height, bool growPages,
                                             bool streaming = false,
                                             std::optional<unsigned> excludePage = std::nullopt);
    std::optional<AtlasRegion> replacePage(unsigned width, unsigned height, bool streaming = false,
                                           std::optional<unsigned> excludePage = std::nullopt);
    std::optional<AtlasRegion> fallbackExcludedStreaming(unsigned page, unsigned width,
                                                         unsigned height);
    unsigned channels() const { return static_cast<unsigned>(format_); }
    Page makePage(unsigned size, std::uint64_t previousSerial = 0, bool streaming = false);

    AtlasFormat format_;
    unsigned maxPages_;
    std::uint64_t identity_{};
    mutable std::uint64_t useTick_{};
    std::vector<Page> pages_;
};

} // namespace nuski::gfx
