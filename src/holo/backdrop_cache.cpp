// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "nuski/holo/backdrop_cache.h"

#include <algorithm>
#include <cstring>
#include <utility>

namespace nuski::holo {
namespace {

void keepReusableBuffer(std::vector<std::uint8_t>& best,
                        std::vector<std::uint8_t>&& candidate,
                        std::size_t needed) noexcept {
    if (candidate.capacity() < needed) return;
    if (best.capacity() < needed || candidate.capacity() < best.capacity()) {
        best = std::move(candidate);
    }
}

void ensureFbSize(const BackdropKey& key, HoloFb& fb) {
    if (key.width == 0u || key.height == 0u) return;
    if (fb.width() != key.width || fb.height() != key.height) {
        fb.resizeNoClear(key.width, key.height);
    }
}

void copyBytesIntoBuffer(std::vector<std::uint8_t>& buffer,
                         std::span<const std::uint8_t> src) {
    const std::size_t bytes = src.size();
    buffer.clear();
    if (buffer.capacity() > bytes * 2u) {
        buffer.shrink_to_fit();
        if (buffer.capacity() > bytes * 2u) {
            std::vector<std::uint8_t> fresh;
            fresh.reserve(bytes);
            buffer.swap(fresh);
        }
    }
    if (buffer.capacity() < bytes) {
        buffer.reserve(bytes);
    }
    buffer.resize(bytes);
    std::memcpy(buffer.data(), src.data(), bytes);
}

} // namespace

BackdropCache::BackdropCache(std::size_t maxBytes, bool twoHitAdmit) noexcept
    : maxBytes_(maxBytes), twoHitAdmit_(twoHitAdmit) {}

void BackdropCache::clear() noexcept {
    index_.clear();
    lru_.clear();
    pending_.clear();
    scratchSegs_.clear();
    totalBytes_ = 0u;
}

BackdropCache::SlotList::iterator BackdropCache::findHit(const BackdropKey& key, HoloFb& fb) {
    const auto it = index_.find(key);
    if (it == index_.end()) return lru_.end();
    const auto slotIt = it->second;
    const auto dst = fb.pixelsMut();
    if (slotIt->entry.rgba.size() != dst.size() || dst.empty()) {
        return lru_.end();
    }
    std::memcpy(dst.data(), slotIt->entry.rgba.data(), dst.size());
    lru_.splice(lru_.begin(), lru_, slotIt);
    return slotIt;
}

bool BackdropCache::noteMissAndCheckAdmit(const BackdropKey& key) {
    if (!twoHitAdmit_) return true;
    const auto it = std::find(pending_.begin(), pending_.end(), key);
    if (it != pending_.end()) {
        pending_.erase(it);
        return true;
    }
    if (pending_.size() >= kMaxPendingKeys) {
        pending_.pop_front();
    }
    pending_.push_back(key);
    return false;
}

void BackdropCache::eraseExisting(const BackdropKey& key, std::vector<std::uint8_t>& recycle) {
    const auto it = index_.find(key);
    if (it == index_.end()) return;
    const auto slotIt = it->second;
    totalBytes_ -= slotIt->entry.rgba.size();
    recycle = std::move(slotIt->entry.rgba);
    lru_.erase(slotIt);
    index_.erase(it);
}

std::vector<std::uint8_t> BackdropCache::evictLru() {
    if (lru_.empty()) return {};
    const auto backIt = std::prev(lru_.end());
    totalBytes_ -= backIt->entry.rgba.size();
    std::vector<std::uint8_t> reclaimed = std::move(backIt->entry.rgba);
    index_.erase(backIt->key);
    lru_.erase(backIt);
    return reclaimed;
}

std::vector<std::uint8_t> BackdropCache::prepareBuffer(const BackdropKey& key,
                                                       std::size_t bytes) {
    std::vector<std::uint8_t> buffer;
    eraseExisting(key, buffer);
    while (!lru_.empty() && totalBytes_ + bytes > maxBytes_) {
        keepReusableBuffer(buffer, evictLru(), bytes);
    }
    return buffer;
}

const BackdropEntry* BackdropCache::storeEntry(const BackdropKey& key,
                                               std::span<const std::uint8_t> src,
                                               std::vector<std::array<float, 4>>&& segs) {
    const std::size_t bytes = src.size();
    if (bytes == 0u || bytes > maxBytes_) return nullptr;
    std::vector<std::uint8_t> buffer = prepareBuffer(key, bytes);
    if (totalBytes_ + bytes > maxBytes_) return nullptr;
    copyBytesIntoBuffer(buffer, src);
    lru_.push_front(Slot{key, BackdropEntry{std::move(buffer), std::move(segs)}});
    index_[key] = lru_.begin();
    totalBytes_ += bytes;
    return &lru_.front().entry;
}

bool BackdropCache::getOrRenderRaw(const BackdropKey& key, HoloFb& fb, void* ctx, RenderFn fn) {
    ensureFbSize(key, fb);
    if (findHit(key, fb) != lru_.end()) {
        return true;
    }
    const bool admit = noteMissAndCheckAdmit(key);
    if (fn != nullptr) {
        fn(ctx, fb);
    }
    if (admit) {
        storeEntry(key, fb.pixels(), {});
    }
    return false;
}

const std::vector<std::array<float, 4>>* BackdropCache::getOrRenderWithSegsRaw(
    const BackdropKey& key, HoloFb& fb, void* ctx, RenderSegsFn fn) {
    ensureFbSize(key, fb);
    if (const auto hit = findHit(key, fb); hit != lru_.end()) {
        return &hit->entry.auxSegs;
    }
    const bool admit = noteMissAndCheckAdmit(key);
    scratchSegs_.clear();
    if (fn != nullptr) {
        fn(ctx, fb, scratchSegs_);
    }
    if (admit) {
        std::vector<std::array<float, 4>> segsCopy = scratchSegs_;
        if (const BackdropEntry* entry = storeEntry(key, fb.pixels(), std::move(segsCopy));
            entry != nullptr) {
            return &entry->auxSegs;
        }
    }
    return &scratchSegs_;
}

} // namespace nuski::holo
