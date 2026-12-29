// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include "nuski/holo/fb.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <list>
#include <unordered_map>
#include <vector>

namespace nuski::holo {

struct BackdropKey {
    std::uint64_t signature{};
    std::uint16_t width{};
    std::uint16_t height{};

    bool operator==(const BackdropKey&) const = default;
};

struct BackdropKeyHash {
    std::size_t operator()(const BackdropKey& key) const noexcept {
        std::uint64_t h = key.signature ^ 0x9e3779b97f4a7c15ull;
        h ^= (static_cast<std::uint64_t>(key.width) << 16u) | key.height;
        h *= 0xbf58476d1ce4e5b9ull;
        h ^= h >> 31u;
        return static_cast<std::size_t>(h);
    }
};

struct BackdropEntry {
    std::vector<std::uint8_t> rgba;
    std::vector<std::array<float, 4>> auxSegs;
};

// Bounded LRU cache for rendered HoloFb backdrops with 2-hit drag admission filtering.
class BackdropCache {
public:
    static constexpr std::size_t kDefaultMaxBytes = 12u * 1024u * 1024u;

    explicit BackdropCache(std::size_t maxBytes = kDefaultMaxBytes,
                           bool twoHitAdmit = true) noexcept;

    void setTwoHitAdmit(bool enabled) noexcept { twoHitAdmit_ = enabled; }
    bool twoHitAdmit() const noexcept { return twoHitAdmit_; }
    std::size_t maxBytes() const noexcept { return maxBytes_; }

    // Copies cached pixels into `fb` on hit; invokes `renderFn(fb)` on miss.
    // Returns true on cache hit, false on miss.
    template <typename Fn>
    bool getOrRender(const BackdropKey& key, HoloFb& fb, Fn&& renderFn) {
        struct Box {
            Fn& fn;
        } box{renderFn};
        return getOrRenderRaw(key, fb, &box, [](void* ctx, HoloFb& target) {
            static_cast<Box*>(ctx)->fn(target);
        });
    }

    // Copies cached pixels and returns cached auxiliary segments on hit; invokes
    // `renderFn(fb, segs)` on miss and returns a non-null pointer to the segments.
    template <typename Fn>
    const std::vector<std::array<float, 4>>* getOrRenderWithSegs(
        const BackdropKey& key, HoloFb& fb, Fn&& renderFn) {
        struct Box {
            Fn& fn;
        } box{renderFn};
        return getOrRenderWithSegsRaw(
            key, fb, &box,
            [](void* ctx, HoloFb& target, std::vector<std::array<float, 4>>& segs) {
                static_cast<Box*>(ctx)->fn(target, segs);
            });
    }

    void clear() noexcept;
    std::size_t totalBytes() const noexcept { return totalBytes_; }
    std::size_t entryCount() const noexcept { return index_.size(); }

private:
    struct Slot {
        BackdropKey key{};
        BackdropEntry entry{};
    };

    using SlotList = std::list<Slot>;
    using RenderFn = void (*)(void*, HoloFb&);
    using RenderSegsFn = void (*)(void*, HoloFb&, std::vector<std::array<float, 4>>&);

    static constexpr std::size_t kMaxPendingKeys = 32u;

    bool getOrRenderRaw(const BackdropKey& key, HoloFb& fb, void* ctx, RenderFn fn);
    const std::vector<std::array<float, 4>>* getOrRenderWithSegsRaw(
        const BackdropKey& key, HoloFb& fb, void* ctx, RenderSegsFn fn);

    SlotList::iterator findHit(const BackdropKey& key, HoloFb& fb);
    bool noteMissAndCheckAdmit(const BackdropKey& key);
    std::vector<std::uint8_t> prepareBuffer(const BackdropKey& key, std::size_t bytes);
    void eraseExisting(const BackdropKey& key, std::vector<std::uint8_t>& recycle);
    std::vector<std::uint8_t> evictLru();
    const BackdropEntry* storeEntry(const BackdropKey& key, std::span<const std::uint8_t> src,
                                    std::vector<std::array<float, 4>>&& segs);

    std::size_t maxBytes_{kDefaultMaxBytes};
    bool twoHitAdmit_{true};
    std::size_t totalBytes_{0};
    SlotList lru_;
    std::unordered_map<BackdropKey, SlotList::iterator, BackdropKeyHash> index_;
    std::deque<BackdropKey> pending_;
    std::vector<std::array<float, 4>> scratchSegs_;
};

} // namespace nuski::holo
