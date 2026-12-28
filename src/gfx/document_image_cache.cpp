// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "nuski/gfx/document_image_cache.h"

#include <algorithm>
#include <atomic>

namespace nuski::gfx {
namespace {

Image copyTile(const Image& source, unsigned x, unsigned y, unsigned width, unsigned height) {
    Image tile{width, height, {}};
    const std::size_t stride = std::size_t(width) * 4;
    tile.pixels.resize(stride * height);
    for (unsigned row = 0; row < height; ++row) {
        const auto start = (std::size_t(row + y) * source.width + x) * 4;
        std::copy_n(source.pixels.data() + start, stride, tile.pixels.data() + row * stride);
    }
    return tile;
}

DocumentImageCache::Entry slice(const Image& image) {
    constexpr auto side = DocumentImageCache::maxTileSide;
    DocumentImageCache::Entry result{image.width, image.height, {}};
    for (unsigned y = 0; y < image.height;) {
        const auto height = std::min(side, image.height - y);
        for (unsigned x = 0; x < image.width;) {
            const auto width = std::min(side, image.width - x);
            result.tiles.push_back({x, y, copyTile(image, x, y, width, height)});
            x += width;
        }
        y += height;
    }
    return result;
}

} // namespace

bool DocumentImageCache::insert(std::uint64_t documentGeneration, std::string_view key, const Image& image) {
    const auto pixels = std::uint64_t(image.width) * image.height;
    if (!pixels || pixels > budget_ / 4 || pixels * 4 != image.pixels.size()) return false;
    const auto bytes = image.pixels.size();

    // Finish copying first, even if the input is a tile about to be evicted.
    std::list<Node> staged;
    staged.push_back({documentGeneration, std::string(key), slice(image)});
    if (auto old = index_.find({documentGeneration, key}); old != index_.end()) remove(old);
    index_.emplace(Key{documentGeneration, staged.front().key}, staged.begin());
    entries_.splice(entries_.begin(), staged);
    while (bytes_ > budget_ - bytes) {
        const auto& oldest = entries_.back();
        remove(index_.find({oldest.generation, oldest.key}));
    }
    // Atlas entries can outlive a cache and its address can be reused.
    static std::atomic<std::uint64_t> nextContent{1};
    entries_.front().contentRevision = nextContent.fetch_add(1, std::memory_order_relaxed);
    ++revision_;
    bytes_ += bytes;
    return true;
}

const DocumentImageCache::Entry* DocumentImageCache::find(std::uint64_t documentGeneration,
                                                          std::string_view key) {
    auto it = index_.find({documentGeneration, key});
    if (it == index_.end()) return nullptr;
    entries_.splice(entries_.begin(), entries_, it->second);
    return &it->second->entry;
}

DocumentImageCache::Index::iterator DocumentImageCache::remove(Index::iterator it) {
    const auto node = it->second;
    bytes_ -= std::size_t(node->entry.width) * node->entry.height * 4;
    const auto next = index_.erase(it);
    entries_.erase(node);
    return next;
}

bool DocumentImageCache::erase(std::uint64_t documentGeneration, std::string_view key) {
    auto it = index_.find({documentGeneration, key});
    if (it == index_.end()) return false;
    remove(it);
    ++revision_;
    return true;
}

std::size_t DocumentImageCache::purgeGeneration(std::uint64_t documentGeneration) {
    const auto before = size();
    auto it = index_.lower_bound({documentGeneration, {}});
    while (it != index_.end() && it->first.first == documentGeneration) it = remove(it);
    if (size() != before) ++revision_;
    return before - size();
}

void DocumentImageCache::clear() {
    index_.clear();
    entries_.clear();
    bytes_ = 0;
    ++revision_;
}

std::uint64_t DocumentImageCache::entryRevision(std::uint64_t generation, std::string_view key) const noexcept {
    const auto it = index_.find({generation, key});
    return it == index_.end() ? 0 : it->second->contentRevision;
}

} // namespace nuski::gfx
