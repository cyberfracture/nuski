#include "nuski/gfx/atlas.h"

#include <algorithm>

namespace nuski::gfx {

namespace {

AtlasRect rectAt(unsigned x, unsigned y, unsigned width, unsigned height) {
    return {std::uint16_t(x), std::uint16_t(y), std::uint16_t(width), std::uint16_t(height)};
}

} // namespace

SkylineAtlas::SkylineAtlas(AtlasFormat format, unsigned maxPages)
    : format_(format == AtlasFormat::RGBA8 ? AtlasFormat::RGBA8 : AtlasFormat::R8),
      maxPages_(std::min(maxPages, 256u)) {}

std::optional<AtlasRect> SkylineAtlas::Page::place(unsigned width, unsigned height) {
    const auto bucket = (height + 5u) & ~3u;
    const auto gutterWidth = width + 2;
    if (gutterWidth > size || bucket > size) return {};
    for (auto& shelf : shelves) {
        if (shelf.height != bucket || shelf.nextX + gutterWidth > size) continue;
        const unsigned x = shelf.nextX;
        shelf.nextX += gutterWidth;
        return rectAt(x + 1, shelf.y + 1, width, height);
    }
    if (nextY + bucket > size) return {};
    shelves.push_back({nextY, bucket, gutterWidth});
    nextY += bucket;
    return rectAt(1, nextY - bucket + 1, width, height);
}

void SkylineAtlas::Page::markDirty(AtlasRect rect) {
    if (dirty.empty()) {
        dirty = rect;
        return;
    }
    const unsigned x = std::min(rect.x, dirty.x);
    const unsigned y = std::min(rect.y, dirty.y);
    dirty = rectAt(x, y, std::max(rect.x + rect.width, dirty.x + dirty.width) - x,
                         std::max(rect.y + rect.height, dirty.y + dirty.height) - y);
}

SkylineAtlas::Page SkylineAtlas::makePage(unsigned size) {
    Page page;
    page.pixels.resize(size * size * channels());
    page.size = size;
    page.epoch = ++epoch_;
    page.dirty = rectAt(0, 0, size, size);
    return page;
}

void SkylineAtlas::grow(Page& page) {
    const auto bytesPerRow = page.size * channels();
    std::vector<std::uint8_t> pixels(maxSize * maxSize * channels());
    for (unsigned y = 0; y < page.size; ++y) {
        std::copy_n(page.pixels.data() + y * bytesPerRow, bytesPerRow,
                    pixels.data() + y * maxSize * channels());
    }
    page.size = maxSize;
    page.pixels.swap(pixels);
    page.dirty = rectAt(0, 0, maxSize, maxSize);
}

std::optional<AtlasRegion> SkylineAtlas::placeExisting(unsigned width, unsigned height, bool growPages) {
    for (unsigned i = 0; i < pageCount(); ++i) {
        auto& page = pages_[i];
        if (!page.fences.empty()) continue;
        if (growPages) {
            if (page.size == maxSize) continue;
            grow(page);
        }
        if (auto rect = page.place(width, height)) return AtlasRegion{*rect, std::uint8_t(i), page.epoch};
    }
    return {};
}

std::optional<AtlasRegion> SkylineAtlas::replacePage(unsigned width, unsigned height) {
    const unsigned size = std::max(width, height) <= initialSize - 2 ? initialSize : maxSize;
    if (pageCount() < maxPages_) {
        const auto i = std::uint8_t(pageCount());
        pages_.push_back(makePage(size));
        auto& page = pages_.back();
        return AtlasRegion{*page.place(width, height), i, page.epoch};
    }
    for (unsigned i = 0; i < pageCount(); ++i) {
        auto& page = pages_[i];
        if (!page.fences.empty()) continue;
        page = makePage(page.size);
        return AtlasRegion{*page.place(width, height), std::uint8_t(i), page.epoch};
    }
    return {};
}

std::optional<AtlasRegion> SkylineAtlas::allocate(unsigned width, unsigned height) {
    if (width == 0 || height == 0 || width > maxSize - 2 || height > maxSize - 2) return {};
    if (auto region = placeExisting(width, height, false)) return region;
    if (auto region = placeExisting(width, height, true)) return region;
    return replacePage(width, height);
}

bool SkylineAtlas::valid(AtlasRegion region) const {
    const unsigned size = pageSize(region.page);
    const auto r = region.rect;
    return size && region.epoch == pageEpoch(region.page) && !r.empty() && r.x > 0 && r.y > 0 &&
           unsigned(r.x + r.width) < size && unsigned(r.y + r.height) < size;
}

bool SkylineAtlas::write(AtlasRegion region, std::span<const std::uint8_t> pixels, std::size_t stride) {
    if (!valid(region)) return false;
    auto& page = pages_[region.page];
    if (!page.fences.empty()) return false;
    const auto r = region.rect;
    const unsigned bytes = r.width * channels();
    if (stride == 0) stride = bytes;
    if (stride < bytes || pixels.size() < bytes || (pixels.size() - bytes) / stride < r.height - 1u)
        return false;

    for (unsigned y = 0; y < r.height + 2u; ++y) {
        const unsigned srcY = std::clamp(y, 1u, unsigned(r.height)) - 1;
        const auto* source = pixels.data() + srcY * stride;
        auto* target = page.pixels.data() + ((r.y + y - 1) * page.size + r.x - 1) * channels();
        std::copy_n(source, channels(), target);
        std::copy_n(source, bytes, target + channels());
        std::copy_n(source + bytes - channels(), channels(), target + channels() + bytes);
    }
    page.markDirty(rectAt(r.x - 1, r.y - 1, r.width + 2, r.height + 2));
    return true;
}

bool SkylineAtlas::pinPage(unsigned page, std::uint64_t frameFence) {
    if (page >= pageCount()) return false;
    auto& fences = pages_[page].fences;
    if (std::find(fences.begin(), fences.end(), frameFence) == fences.end()) fences.push_back(frameFence);
    return true;
}

void SkylineAtlas::releaseFrameFence(std::uint64_t frameFence) {
    for (auto& page : pages_) std::erase(page.fences, frameFence);
}

unsigned SkylineAtlas::pageSize(unsigned page) const {
    return page < pageCount() ? pages_[page].size : 0;
}

std::uint64_t SkylineAtlas::pageEpoch(unsigned page) const {
    return page < pageCount() ? pages_[page].epoch : 0;
}

std::span<const std::uint8_t> SkylineAtlas::pagePixels(unsigned page) const {
    if (page >= pageCount()) return {};
    return pages_[page].pixels;
}

AtlasRect SkylineAtlas::dirtyRect(unsigned page) const {
    if (page >= pageCount()) return {};
    return pages_[page].dirty;
}

void SkylineAtlas::clearDirty(unsigned page) {
    if (page < pageCount()) pages_[page].dirty = {};
}

} // namespace nuski::gfx
