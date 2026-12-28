// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include "nuski/gfx/image.h"

#include <cstddef>
#include <cstdint>
#include <list>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace nuski::gfx {

// Document-owned, straight RGBA8 tiles. No allocations in the UI sprite atlas.
// Recency and eviction operate on whole images, including all their tiles.
class DocumentImageCache {
public:
    static constexpr std::size_t defaultByteBudget = 64u * 1024 * 1024;
    static constexpr unsigned maxTileSide = 1024;

    struct Tile {
        unsigned x{}, y{}; // Top-left pixel in the original image.
        Image image;
    };

    struct Entry {
        unsigned width{}, height{};
        std::vector<Tile> tiles; // Row-major, tightly packed at the edges.
    };

    explicit DocumentImageCache(std::size_t byteBudget = defaultByteBudget) : budget_(byteBudget) {}
    DocumentImageCache(const DocumentImageCache&) = delete;
    DocumentImageCache& operator=(const DocumentImageCache&) = delete;

    // Invalid or over-budget images leave the previous entry and LRU order intact.
    bool insert(std::uint64_t documentGeneration, std::string_view key, const Image& image);
    // Promotes a hit. The result is borrowed until replacement, eviction or clear.
    const Entry* find(std::uint64_t documentGeneration, std::string_view key);
    bool erase(std::uint64_t documentGeneration, std::string_view key);
    std::size_t purgeGeneration(std::uint64_t documentGeneration);
    void clear();

    std::uint64_t revision() const noexcept { return revision_; }
    // Zero denotes absence. Reading the revision does not change recency.
    std::uint64_t entryRevision(std::uint64_t documentGeneration, std::string_view key) const noexcept;
    std::size_t size() const noexcept { return entries_.size(); }
    std::size_t bytesUsed() const noexcept { return bytes_; }
    std::size_t byteBudget() const noexcept { return budget_; }

private:
    struct Node {
        std::uint64_t generation;
        std::string key;
        Entry entry;
        std::uint64_t contentRevision{};
    };
    // Views point into stable list nodes. Remove the index before freeing a node.
    using Key = std::pair<std::uint64_t, std::string_view>;
    using Index = std::map<Key, std::list<Node>::iterator>;
    Index::iterator remove(Index::iterator it);

    std::uint64_t revision_{0};
    std::size_t budget_, bytes_{};
    std::list<Node> entries_;
    Index index_;
};

} // namespace nuski::gfx
