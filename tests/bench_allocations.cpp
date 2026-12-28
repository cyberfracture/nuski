// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
// Linked only into bench_nuski and test_bench_allocations. Tracks ordinary and
// over-aligned C++ allocations without inline headers so foreign frees are safe.
#include "bench_allocations.h"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <new>

#if defined(__linux__)
#include <malloc.h>
#include <stdlib.h>
#elif defined(__APPLE__)
#include <malloc/malloc.h>
#include <stdlib.h>
#elif defined(_WIN32)
#include <malloc.h>
#elif defined(__unix__)
#include <stdlib.h>
#endif

namespace {

thread_local std::uint64_t tCount{};
thread_local std::uint64_t tBytes{};
thread_local bool inHook{false};

std::atomic<std::uint64_t> gProcessCount{0};
std::atomic<std::uint64_t> gProcessBytes{0};
std::atomic<std::int64_t> gLiveBytes{0};
std::atomic<std::uint64_t> gPeakLiveBytes{0};

struct HookGuard {
    bool active{false};
    HookGuard() noexcept {
        if (!inHook) {
            inHook = true;
            active = true;
        }
    }
    ~HookGuard() noexcept {
        if (active) inHook = false;
    }
    HookGuard(const HookGuard&) = delete;
    HookGuard& operator=(const HookGuard&) = delete;
};

std::size_t clampAlignment(std::align_val_t al) noexcept {
    const std::size_t align = std::max(static_cast<std::size_t>(al), sizeof(void*));
    if ((align & (align - 1)) == 0) return align;
    constexpr std::size_t kMaxPow2 = std::size_t{1} << (sizeof(std::size_t) * 8 - 1);
    if (align > kMaxPow2) return 0;
    std::size_t pow2 = sizeof(void*);
    while (pow2 < align) pow2 <<= 1;
    return pow2;
}

std::size_t usableUnaligned(void* p, std::size_t fallback) noexcept {
    if (!p) return 0;
#if defined(__linux__)
    (void)fallback;
    return malloc_usable_size(p);
#elif defined(__APPLE__)
    (void)fallback;
    return malloc_size(p);
#elif defined(_WIN32)
    (void)fallback;
    return _msize(p);
#else
    return fallback;
#endif
}

std::size_t usableAligned(void* p, std::size_t align, std::size_t fallback) noexcept {
    if (!p) return 0;
#if defined(__linux__)
    (void)align;
    (void)fallback;
    return malloc_usable_size(p);
#elif defined(__APPLE__)
    (void)align;
    (void)fallback;
    return malloc_size(p);
#elif defined(_WIN32)
    (void)fallback;
    return _aligned_msize(p, align, 0);
#else
    (void)align;
    (void)fallback;
    return 0;
#endif
}

void* rawAlignedAlloc(std::size_t size, std::size_t align) noexcept {
    if (align == 0) return nullptr;
#if defined(_WIN32)
    return _aligned_malloc(size, align);
#elif defined(__linux__) || defined(__APPLE__) || defined(__unix__)
    void* p = nullptr;
    if (posix_memalign(&p, align, size) != 0) return nullptr;
    return p;
#else
    (void)size;
    return nullptr;
#endif
}

void rawAlignedFree(void* p) noexcept {
    if (!p) return;
#if defined(_WIN32)
    _aligned_free(p);
#else
    std::free(p);
#endif
}

void updatePeak(std::int64_t live) noexcept {
    if (live <= 0) return;
    const auto current = static_cast<std::uint64_t>(live);
    std::uint64_t peak = gPeakLiveBytes.load(std::memory_order_relaxed);
    while (current > peak &&
           !gPeakLiveBytes.compare_exchange_weak(peak, current,
                                                 std::memory_order_relaxed,
                                                 std::memory_order_relaxed)) {}
}

void recordAlloc(std::size_t bytes) noexcept {
    ++tCount;
    tBytes += bytes;
    gProcessCount.fetch_add(1, std::memory_order_relaxed);
    gProcessBytes.fetch_add(bytes, std::memory_order_relaxed);
    const auto delta = static_cast<std::int64_t>(bytes);
    const auto live = gLiveBytes.fetch_add(delta, std::memory_order_relaxed) + delta;
    updatePeak(live);
}

void recordFree(std::size_t bytes) noexcept {
    if (bytes == 0) return;
    gLiveBytes.fetch_sub(static_cast<std::int64_t>(bytes), std::memory_order_relaxed);
}

void* allocateUnaligned(std::size_t size) {
    const std::size_t allocSize = size ? size : 1;
    for (;;) {
        if (void* p = std::malloc(allocSize)) {
            recordAlloc(usableUnaligned(p, allocSize));
            return p;
        }
        if (inHook) throw std::bad_alloc();
        auto handler = std::get_new_handler();
        if (!handler) throw std::bad_alloc();
        HookGuard guard;
        handler();
    }
}

void* allocateAligned(std::size_t size, std::align_val_t al) {
    const std::size_t align = clampAlignment(al);
    if (align == 0) throw std::bad_alloc();
    const std::size_t allocSize = size ? size : 1;
    for (;;) {
        if (void* p = rawAlignedAlloc(allocSize, align)) {
            recordAlloc(usableAligned(p, align, allocSize));
            return p;
        }
        if (inHook) throw std::bad_alloc();
        auto handler = std::get_new_handler();
        if (!handler) throw std::bad_alloc();
        HookGuard guard;
        handler();
    }
}

void freeUnaligned(void* p, std::size_t size) noexcept {
    if (!p) return;
    recordFree(usableUnaligned(p, size));
    std::free(p);
}

void freeAligned(void* p, std::size_t size, std::align_val_t al) noexcept {
    if (!p) return;
    const std::size_t align = clampAlignment(al);
    recordFree(usableAligned(p, align, size));
    rawAlignedFree(p);
}

} // namespace

std::uint64_t benchAllocationCount() noexcept { return tCount; }

BenchAllocStats benchAllocationStats() noexcept {
    return {
        tCount,
        tBytes,
        gProcessCount.load(std::memory_order_relaxed),
        gProcessBytes.load(std::memory_order_relaxed),
        gLiveBytes.load(std::memory_order_relaxed),
        gPeakLiveBytes.load(std::memory_order_relaxed),
    };
}

void benchResetPeakLiveBytes() noexcept {
    const auto live = gLiveBytes.load(std::memory_order_relaxed);
    const auto baseline = static_cast<std::uint64_t>(std::max<std::int64_t>(0, live));
    gPeakLiveBytes.store(baseline, std::memory_order_relaxed);
}

void* operator new(std::size_t size) { return allocateUnaligned(size); }
void* operator new[](std::size_t size) { return allocateUnaligned(size); }

void* operator new(std::size_t size, const std::nothrow_t&) noexcept {
    try { return allocateUnaligned(size); }
    catch (...) { return nullptr; }
}

void* operator new[](std::size_t size, const std::nothrow_t&) noexcept {
    try { return allocateUnaligned(size); }
    catch (...) { return nullptr; }
}

void* operator new(std::size_t size, std::align_val_t al) { return allocateAligned(size, al); }
void* operator new[](std::size_t size, std::align_val_t al) { return allocateAligned(size, al); }

void* operator new(std::size_t size, std::align_val_t al, const std::nothrow_t&) noexcept {
    try { return allocateAligned(size, al); }
    catch (...) { return nullptr; }
}

void* operator new[](std::size_t size, std::align_val_t al, const std::nothrow_t&) noexcept {
    try { return allocateAligned(size, al); }
    catch (...) { return nullptr; }
}

void operator delete(void* p) noexcept { freeUnaligned(p, 0); }
void operator delete[](void* p) noexcept { freeUnaligned(p, 0); }
void operator delete(void* p, std::size_t size) noexcept { freeUnaligned(p, size ? size : 1); }
void operator delete[](void* p, std::size_t size) noexcept { freeUnaligned(p, size ? size : 1); }
void operator delete(void* p, const std::nothrow_t&) noexcept { freeUnaligned(p, 0); }
void operator delete[](void* p, const std::nothrow_t&) noexcept { freeUnaligned(p, 0); }

void operator delete(void* p, std::align_val_t al) noexcept { freeAligned(p, 0, al); }
void operator delete[](void* p, std::align_val_t al) noexcept { freeAligned(p, 0, al); }
void operator delete(void* p, std::size_t size, std::align_val_t al) noexcept {
    freeAligned(p, size ? size : 1, al);
}
void operator delete[](void* p, std::size_t size, std::align_val_t al) noexcept {
    freeAligned(p, size ? size : 1, al);
}
void operator delete(void* p, std::align_val_t al, const std::nothrow_t&) noexcept {
    freeAligned(p, 0, al);
}
void operator delete[](void* p, std::align_val_t al, const std::nothrow_t&) noexcept {
    freeAligned(p, 0, al);
}
