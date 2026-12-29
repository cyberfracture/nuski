// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "nuski/gfx/atlas.h"

#include <algorithm>
#include <atomic>
#include <utility>

namespace nuski::gfx {

namespace {

std::uint64_t nextAtlasIdentity() noexcept {
    static std::atomic<std::uint64_t> nextIdentity{1};
    return nextIdentity.fetch_add(1, std::memory_order_relaxed);
}

std::uint64_t nextPageEpoch() noexcept {
    static std::atomic<std::uint64_t> nextEpoch{1};
    return nextEpoch.fetch_add(1, std::memory_order_relaxed);
}

AtlasRect rectAt(unsigned x, unsigned y, unsigned width, unsigned height) {
    return {std::uint16_t(x), std::uint16_t(y), std::uint16_t(width), std::uint16_t(height)};
}

template <class PageT>
bool canFitAtSize(const PageT& page, unsigned width, unsigned height, unsigned limit) {
    const unsigned bucket = (height + 5u) & ~3u;
    const unsigned gutterWidth = width + 2u;
    if (gutterWidth > limit || bucket > limit) return false;
    for (const auto& shelf : page.shelves) {
        if (shelf.height == bucket && shelf.nextX + gutterWidth <= limit) return true;
    }
    return page.nextY + bucket <= limit;
}

bool validWriteBuffer(AtlasRect r, unsigned channels, std::size_t dataSize, std::size_t& stride) {
    const unsigned bytes = r.width * channels;
    if (stride == 0) stride = bytes;
    return stride >= bytes && dataSize >= bytes && (dataSize - bytes) / stride >= r.height - 1u;
}

bool overlapsWithGutters(AtlasRect a, AtlasRect b) {
    return a.x < b.x + b.width + 2 && b.x < a.x + a.width + 2 &&
           a.y < b.y + b.height + 2 && b.y < a.y + a.height + 2;
}

bool containsRect(AtlasRect outer, AtlasRect inner) noexcept {
    if (inner.x < outer.x || inner.y < outer.y) return false;
    return outer.x + outer.width >= inner.x + inner.width &&
           outer.y + outer.height >= inner.y + inner.height;
}

bool validAllocSize(unsigned width, unsigned height) noexcept {
    constexpr unsigned limit = SkylineAtlas::maxSize - 2u;
    return width > 0 && height > 0 && width <= limit && height <= limit;
}

void recordFreshSlot(std::vector<AtlasRect>& slots, AtlasRect rect) {
    // A delayed first write beyond this bound is conservatively an overwrite.
    if (slots.size() == 256) slots.erase(slots.begin());
    slots.push_back(rect);
}

} // namespace

SkylineAtlas::SkylineAtlas(AtlasFormat format, unsigned maxPages)
    : format_(format == AtlasFormat::RGBA8 ? AtlasFormat::RGBA8 : AtlasFormat::R8),
      maxPages_(std::min(maxPages, 256u)),
      identity_(nextAtlasIdentity()) {}

SkylineAtlas::SkylineAtlas(const SkylineAtlas& other)
    : format_(other.format_),
      maxPages_(other.maxPages_),
      identity_(nextAtlasIdentity()),
      useTick_(other.useTick_),
      pages_(other.pages_) {}

SkylineAtlas& SkylineAtlas::operator=(const SkylineAtlas& other) {
    if (this == &other) return *this;
    format_ = other.format_;
    maxPages_ = other.maxPages_;
    identity_ = nextAtlasIdentity();
    useTick_ = std::max(useTick_, other.useTick_);
    pages_ = other.pages_;
    return *this;
}

SkylineAtlas::SkylineAtlas(SkylineAtlas&& other) noexcept
    : format_(other.format_),
      maxPages_(other.maxPages_),
      identity_(std::exchange(other.identity_, nextAtlasIdentity())),
      useTick_(other.useTick_),
      pages_(std::move(other.pages_)) {}

SkylineAtlas& SkylineAtlas::operator=(SkylineAtlas&& other) noexcept {
    if (this == &other) return *this;
    format_ = other.format_;
    maxPages_ = other.maxPages_;
    identity_ = std::exchange(other.identity_, nextAtlasIdentity());
    useTick_ = std::max(useTick_, other.useTick_);
    pages_ = std::move(other.pages_);
    other.pages_.clear();
    return *this;
}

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

static AtlasRect unionRect(AtlasRect dirty, AtlasRect rect) {
    if (dirty.empty()) return rect;
    const unsigned x = std::min(rect.x, dirty.x);
    const unsigned y = std::min(rect.y, dirty.y);
    return rectAt(x, y, std::max(rect.x + rect.width, dirty.x + dirty.width) - x,
                       std::max(rect.y + rect.height, dirty.y + dirty.height) - y);
}

void SkylineAtlas::Page::markDirty(AtlasRect rect, bool fullPage) {
    ++mutationSerial;
    history[mutationSerial % history.size()] = {mutationSerial, rect, fullPage};
    dirty = unionRect(dirty, rect);
}

SkylineAtlas::Page SkylineAtlas::makePage(unsigned size, std::uint64_t previousSerial,
                                          bool streaming) {
    Page page;
    page.pixels.resize(size * size * channels());
    page.size = size;
    page.epoch = nextPageEpoch();
    page.mutationSerial = previousSerial;
    page.lastUsedTick = ++useTick_;
    page.streaming = streaming;
    page.markDirty(rectAt(0, 0, size, size), true);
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
    page.freshSlots.clear();
    ++page.contentEpoch;
    page.markDirty(rectAt(0, 0, maxSize, maxSize), true);
}

bool SkylineAtlas::consumeFreshSlot(Page& page, AtlasRect rect) {
    const auto it = std::find_if(page.freshSlots.begin(), page.freshSlots.end(),
                                 [rect](AtlasRect slot) { return containsRect(slot, rect); });
    if (it == page.freshSlots.end()) return false;
    page.freshSlots.erase(it);
    return true;
}

std::optional<unsigned> SkylineAtlas::findEvictablePage(
    bool streaming, std::optional<unsigned> excludePage) const {
    std::optional<unsigned> victim;
    for (unsigned i = 0; i < pageCount(); ++i) {
        if (pages_[i].streaming != streaming || !pages_[i].unlocked()) continue;
        if (excludePage == i) continue;
        if (!victim || pages_[i].lastUsedTick < pages_[*victim].lastUsedTick) victim = i;
    }
    return victim;
}

std::optional<AtlasRegion> SkylineAtlas::placeOnPage(
    unsigned index, unsigned width, unsigned height, bool growPage) {
    auto& page = pages_[index];
    if (!page.fences.empty()) return {};
    if (growPage) {
        if (!page.readFences.empty() || page.size == maxSize) return {};
        if (!canFitAtSize(page, width, height, maxSize)) return {};
        grow(page);
    }
    auto rect = page.place(width, height);
    if (!rect) return {};
    page.lastUsedTick = ++useTick_;
    return AtlasRegion{*rect, std::uint8_t(index), page.epoch};
}

std::optional<AtlasRegion> SkylineAtlas::placeExisting(
    unsigned width, unsigned height, bool growPages, bool streaming,
    std::optional<unsigned> excludePage) {
    for (unsigned i = 0; i < pageCount(); ++i) {
        if (pages_[i].streaming != streaming || excludePage == i) continue;
        if (auto region = placeOnPage(i, width, height, growPages)) return region;
    }
    return {};
}

std::optional<AtlasRegion> SkylineAtlas::replacePage(
    unsigned width, unsigned height, bool streaming, std::optional<unsigned> excludePage) {
    const unsigned size =
        (!streaming && std::max(width, height) <= initialSize - 2) ? initialSize : maxSize;
    if (pageCount() < maxPages_) {
        const auto i = std::uint8_t(pageCount());
        pages_.push_back(makePage(size, 0, streaming));
        auto& page = pages_.back();
        return AtlasRegion{*page.place(width, height), i, page.epoch};
    }
    const auto victim = findEvictablePage(streaming, excludePage);
    if (!victim) return {};
    auto& page = pages_[*victim];
    if (streaming && page.size >= size) {
        resetStreamingPageIfUnpinned(*victim);
    } else {
        page = makePage(std::max(page.size, size), page.mutationSerial, streaming);
    }
    return AtlasRegion{*page.place(width, height), std::uint8_t(*victim), page.epoch};
}

std::optional<AtlasRegion> SkylineAtlas::fallbackExcludedStreaming(
    unsigned page, unsigned width, unsigned height) {
    if (page >= pageCount() || !pages_[page].streaming) return {};
    if (auto region = placeOnPage(page, width, height, false)) return region;
    if (auto region = placeOnPage(page, width, height, true)) return region;
    if (!resetStreamingPageIfUnpinned(page)) return {};
    return placeOnPage(page, width, height, false);
}

std::optional<AtlasRegion> SkylineAtlas::allocate(unsigned width, unsigned height) {
    if (!validAllocSize(width, height)) return {};
    auto region = placeExisting(width, height, false, false);
    if (!region) region = placeExisting(width, height, true, false);
    if (!region) region = replacePage(width, height, false);
    if (!region) return {};
    recordFreshSlot(pages_[region->page].freshSlots, region->rect);
    return region;
}

std::optional<AtlasRegion> SkylineAtlas::allocateStreaming(
    unsigned width, unsigned height, std::optional<unsigned> excludePage) {
    if (!validAllocSize(width, height)) return {};
    auto region = placeExisting(width, height, false, true, excludePage);
    if (!region) region = placeExisting(width, height, true, true, excludePage);
    if (!region) region = replacePage(width, height, true, excludePage);
    if (!region && excludePage) region = fallbackExcludedStreaming(*excludePage, width, height);
    if (!region) return {};
    recordFreshSlot(pages_[region->page].freshSlots, region->rect);
    return region;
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
    if (!validWriteBuffer(region.rect, channels(), pixels.size(), stride)) return false;
    if (!consumeFreshSlot(page, region.rect)) {
        if (!page.readFences.empty()) return false;
        // A caller can write a subrectangle of an allocation. Its enclosing
        // slot must no longer admit a first write under a later read fence.
        std::erase_if(page.freshSlots, [&](AtlasRect slot) {
            return overlapsWithGutters(slot, region.rect);
        });
        ++page.contentEpoch;
    }

    const auto r = region.rect;
    const unsigned bytes = r.width * channels();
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
    pages_[page].lastUsedTick = ++useTick_;
    return true;
}

bool SkylineAtlas::pinPageForRead(unsigned page, std::uint64_t frameFence) {
    if (page >= pageCount()) return false;
    auto& fences = pages_[page].readFences;
    if (std::find(fences.begin(), fences.end(), frameFence) == fences.end()) fences.push_back(frameFence);
    pages_[page].lastUsedTick = ++useTick_;
    return true;
}

bool SkylineAtlas::pageReadPinned(unsigned page) const noexcept {
    return page < pages_.size() && !pages_[page].readFences.empty();
}

bool SkylineAtlas::pageStreaming(unsigned page) const noexcept {
    return page < pages_.size() && pages_[page].streaming;
}

void SkylineAtlas::setMaxPages(unsigned maxPages) {
    maxPages_ = std::clamp(maxPages, 4u, 8u);
}

bool SkylineAtlas::resetStreamingPageIfUnpinned(unsigned page) {
    if (page >= pageCount()) return false;
    auto& p = pages_[page];
    if (!p.streaming || !p.unlocked()) return false;
    p.nextY = 0;
    p.shelves.clear();
    p.freshSlots.clear();
    p.epoch = nextPageEpoch();
    ++p.contentEpoch;
    p.lastUsedTick = ++useTick_;
    p.markDirty(rectAt(0, 0, p.size, p.size), true);
    return true;
}

void SkylineAtlas::releaseFrameFence(std::uint64_t frameFence) {
    for (auto& page : pages_) {
        std::erase(page.fences, frameFence);
        std::erase(page.readFences, frameFence);
    }
}

void SkylineAtlas::touchPage(unsigned page) {
    std::as_const(*this).touchPage(page);
}

void SkylineAtlas::touchPage(unsigned page) const {
    if (page < pageCount()) pages_[page].lastUsedTick = ++useTick_;
}

unsigned SkylineAtlas::pageSize(unsigned page) const {
    return page < pageCount() ? pages_[page].size : 0;
}

std::uint64_t SkylineAtlas::pageEpoch(unsigned page) const {
    return page < pageCount() ? pages_[page].epoch : 0;
}

std::uint64_t SkylineAtlas::pageContentEpoch(unsigned page) const {
    return page < pageCount() ? pages_[page].contentEpoch : 0;
}

std::uint64_t SkylineAtlas::pageMutationSerial(unsigned page) const {
    return page < pageCount() ? pages_[page].mutationSerial : 0;
}

std::span<const std::uint8_t> SkylineAtlas::pagePixels(unsigned page) const {
    if (page >= pageCount()) return {};
    return pages_[page].pixels;
}

AtlasRect SkylineAtlas::dirtyRect(unsigned page) const {
    if (page >= pageCount()) return {};
    return pages_[page].dirty;
}

AtlasRect SkylineAtlas::dirtyRectSince(unsigned page, std::uint64_t sinceSerial) const noexcept {
    if (page >= pageCount()) return {};
    const auto& p = pages_[page];
    if (sinceSerial >= p.mutationSerial) return {};
    const auto full = rectAt(0, 0, p.size, p.size);
    if (!sinceSerial || p.mutationSerial - sinceSerial > p.history.size()) return full;
    AtlasRect result{};
    for (auto serial = p.mutationSerial; serial > sinceSerial; --serial) {
        const auto& change = p.history[serial % p.history.size()];
        if (change.serial != serial || change.fullPage) return full;
        result = unionRect(result, change.rect);
    }
    return result;
}

void SkylineAtlas::clearDirty(unsigned page) {
    if (page < pageCount()) pages_[page].dirty = {};
}

} // namespace nuski::gfx
