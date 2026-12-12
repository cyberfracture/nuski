#pragma once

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
    std::optional<AtlasRegion> allocate(unsigned width, unsigned height);
    bool write(AtlasRegion region, std::span<const std::uint8_t> pixels, std::size_t stride = 0);
    bool valid(AtlasRegion region) const;

    // A fence token pins a page until that exact token is released.
    bool pinPage(unsigned page, std::uint64_t frameFence);
    void releaseFrameFence(std::uint64_t frameFence);

    AtlasFormat format() const { return format_; }
    unsigned pageCount() const { return static_cast<unsigned>(pages_.size()); }
    unsigned pageSize(unsigned page) const;
    std::uint64_t pageEpoch(unsigned page) const;
    std::span<const std::uint8_t> pagePixels(unsigned page) const;
    AtlasRect dirtyRect(unsigned page) const;
    void clearDirty(unsigned page);

private:
    struct Shelf { unsigned y, height, nextX; };
    struct Page {
        unsigned size{}, nextY{};
        std::uint64_t epoch{};
        std::vector<Shelf> shelves;
        std::vector<std::uint64_t> fences;
        std::vector<std::uint8_t> pixels;
        AtlasRect dirty;

        std::optional<AtlasRect> place(unsigned width, unsigned height);
        void markDirty(AtlasRect rect);
    };

    void grow(Page& page);
    std::optional<AtlasRegion> placeExisting(unsigned width, unsigned height, bool growPages);
    std::optional<AtlasRegion> replacePage(unsigned width, unsigned height);
    unsigned channels() const { return static_cast<unsigned>(format_); }
    Page makePage(unsigned size);

    AtlasFormat format_;
    unsigned maxPages_;
    std::uint64_t epoch_{};
    std::vector<Page> pages_;
};

} // namespace nuski::gfx
