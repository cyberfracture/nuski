// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "bench_allocations.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <new>
#include <thread>
#include <vector>

namespace {

void check(bool ok, const char* msg, int line) {
    if (ok) return;
    std::cerr << "test_bench_allocations.cpp:" << line << " failed: " << msg << '\n';
    std::exit(1);
}

#define CHECK(expr) check((expr), #expr, __LINE__)

void* volatile gSink = nullptr;

template <class T>
T* keepAlive(T* p) noexcept {
    gSink = p;
    return p;
}

struct alignas(64) Aligned64 {
    std::byte data[64]{};
};

struct alignas(4096) Aligned4096 {
    std::byte data[4096]{};
};

struct CrossBlock {
    std::array<std::byte, 1024> data{};
};

std::uint64_t expectedPeak(std::int64_t baseLive, std::uint64_t added) noexcept {
    const auto clamped = static_cast<std::uint64_t>(std::max<std::int64_t>(0, baseLive));
    return clamped + added;
}

void testScalarAndArray() {
    benchResetPeakLiveBytes();
    const auto before = benchAllocationStats();
    auto* scalar = keepAlive(new std::byte[128]{});
    auto* single = keepAlive(new CrossBlock{});
    const auto mid = benchAllocationStats();
    CHECK(mid.threadCount >= before.threadCount + 2);
    CHECK(mid.processCount >= before.processCount + 2);
    CHECK(mid.liveBytes >= before.liveBytes + static_cast<std::int64_t>(128 + sizeof(CrossBlock)));
    CHECK(mid.peakLiveBytes >= expectedPeak(before.liveBytes, 128 + sizeof(CrossBlock)));
    delete[] scalar;
    delete single;
    const auto after = benchAllocationStats();
    CHECK(after.liveBytes == before.liveBytes);
    CHECK(benchAllocationCount() == after.threadCount);
}

void testNothrow() {
    benchResetPeakLiveBytes();
    const auto before = benchAllocationStats();
    auto* one = keepAlive(new (std::nothrow) std::uint64_t(7));
    auto* arr = keepAlive(new (std::nothrow) std::uint64_t[32]{});
    CHECK(one != nullptr && arr != nullptr);
    const auto mid = benchAllocationStats();
    CHECK(mid.processCount >= before.processCount + 2);
    CHECK(mid.liveBytes >= before.liveBytes + static_cast<std::int64_t>(33 * sizeof(std::uint64_t)));
    ::operator delete(one, std::nothrow);
    ::operator delete[](arr, std::nothrow);
    const auto after = benchAllocationStats();
    CHECK(after.liveBytes == before.liveBytes);
}

void verifyAlignment(const void* p, std::size_t align) {
    CHECK(p != nullptr);
    CHECK((reinterpret_cast<std::uintptr_t>(p) % align) == 0);
}

void testAligned() {
    benchResetPeakLiveBytes();
    const auto before = benchAllocationStats();
    auto* a64 = keepAlive(new Aligned64{});
    auto* a64Arr = keepAlive(new Aligned64[3]{});
    auto* a64Nt = keepAlive(new (std::nothrow) Aligned64{});
    auto* a64ArrNt = keepAlive(new (std::nothrow) Aligned64[2]{});
    auto* a4096 = keepAlive(new Aligned4096{});
    auto* a4096Nt = keepAlive(new (std::nothrow) Aligned4096{});
    verifyAlignment(a64, 64);
    verifyAlignment(a64Arr, 64);
    verifyAlignment(a64Nt, 64);
    verifyAlignment(a64ArrNt, 64);
    verifyAlignment(a4096, 4096);
    verifyAlignment(a4096Nt, 4096);
    const std::uint64_t minBytes = sizeof(Aligned64) * 7 + sizeof(Aligned4096) * 2;
    const auto mid = benchAllocationStats();
    CHECK(mid.processCount >= before.processCount + 6);
    CHECK(mid.liveBytes >= before.liveBytes + static_cast<std::int64_t>(minBytes));
    CHECK(mid.peakLiveBytes >= expectedPeak(before.liveBytes, minBytes));
    delete a64;
    delete[] a64Arr;
    ::operator delete(a64Nt, std::align_val_t{alignof(Aligned64)}, std::nothrow);
    ::operator delete[](a64ArrNt, std::align_val_t{alignof(Aligned64)}, std::nothrow);
    delete a4096;
    ::operator delete(a4096Nt, std::align_val_t{alignof(Aligned4096)}, std::nothrow);
    const auto after = benchAllocationStats();
    CHECK(after.liveBytes == before.liveBytes);
}

void testVectorGrowth() {
    benchResetPeakLiveBytes();
    const auto before = benchAllocationStats();
    std::uint64_t peak = 0;
    std::int64_t midLive = 0;
    {
        std::vector<std::uint64_t> values;
        for (std::uint64_t i = 0; i < 4096; ++i) values.push_back(i);
        const auto mid = benchAllocationStats();
        midLive = mid.liveBytes;
        peak = mid.peakLiveBytes;
        CHECK(mid.processCount > before.processCount);
    }
    const std::uint64_t minBytes = 4096 * sizeof(std::uint64_t);
    CHECK(midLive >= before.liveBytes + static_cast<std::int64_t>(minBytes));
    CHECK(peak >= expectedPeak(before.liveBytes, minBytes));
    const auto after = benchAllocationStats();
    CHECK(after.liveBytes == before.liveBytes);
}

void testResetPeak() {
    benchResetPeakLiveBytes();
    const auto before = benchAllocationStats();
    auto* block = keepAlive(new Aligned4096[4]{});
    const auto high = benchAllocationStats();
    CHECK(high.peakLiveBytes >= expectedPeak(before.liveBytes, sizeof(Aligned4096) * 4));
    delete[] block;
    benchResetPeakLiveBytes();
    const auto reset = benchAllocationStats();
    CHECK(reset.liveBytes == before.liveBytes);
    CHECK(reset.peakLiveBytes == static_cast<std::uint64_t>(std::max<std::int64_t>(0, reset.liveBytes)));
}

constexpr std::size_t kWorkers = 4;
constexpr std::size_t kUnalignedPerThread = 32;
constexpr std::size_t kAligned64PerThread = 8;
constexpr std::size_t kAligned4096PerThread = 2;

struct CrossBatch {
    std::array<CrossBlock*, kUnalignedPerThread> unaligned{};
    std::array<Aligned64*, kAligned64PerThread> aligned64{};
    std::array<Aligned4096*, kAligned4096PerThread> aligned4096{};
};

void allocateBatch(CrossBatch& batch) {
    for (auto*& slot : batch.unaligned) slot = new CrossBlock{};
    for (auto*& slot : batch.aligned64) slot = new Aligned64{};
    for (auto*& slot : batch.aligned4096) slot = new Aligned4096{};
}

void freeBatch(CrossBatch& batch) {
    for (auto*& slot : batch.unaligned) {
        delete slot;
        slot = nullptr;
    }
    for (auto*& slot : batch.aligned64) {
        verifyAlignment(slot, 64);
        delete slot;
        slot = nullptr;
    }
    for (auto*& slot : batch.aligned4096) {
        verifyAlignment(slot, 4096);
        delete slot;
        slot = nullptr;
    }
}

void waitUntil(const std::atomic<int>& counter, int target) {
    while (counter.load(std::memory_order_acquire) < target) std::this_thread::yield();
}

void waitFlag(const std::atomic<bool>& flag) {
    while (!flag.load(std::memory_order_acquire)) std::this_thread::yield();
}

void testCrossThreadFrees() {
    std::array<CrossBatch, kWorkers> batches{};
    std::atomic<int> started{0};
    std::atomic<int> allocated{0};
    std::atomic<bool> go{false};
    std::atomic<bool> finish{false};
    std::array<std::thread, kWorkers> workers;

    for (std::size_t i = 0; i < kWorkers; ++i) {
        workers[i] = std::thread([&, i] {
            started.fetch_add(1, std::memory_order_release);
            waitFlag(go);
            allocateBatch(batches[i]);
            allocated.fetch_add(1, std::memory_order_release);
            waitFlag(finish);
        });
    }

    waitUntil(started, static_cast<int>(kWorkers));
    benchResetPeakLiveBytes();
    const auto baseline = benchAllocationStats();
    go.store(true, std::memory_order_release);
    waitUntil(allocated, static_cast<int>(kWorkers));

    const std::uint64_t perThread =
        kUnalignedPerThread * sizeof(CrossBlock) +
        kAligned64PerThread * sizeof(Aligned64) +
        kAligned4096PerThread * sizeof(Aligned4096);
    const std::uint64_t totalBytes = perThread * kWorkers;
    const auto mid = benchAllocationStats();
    CHECK(mid.threadCount == baseline.threadCount);
    CHECK(mid.processCount >= baseline.processCount + kWorkers * (kUnalignedPerThread + kAligned64PerThread + kAligned4096PerThread));
    CHECK(mid.processBytes >= baseline.processBytes + totalBytes);
    CHECK(mid.liveBytes >= baseline.liveBytes + static_cast<std::int64_t>(totalBytes));
    CHECK(mid.peakLiveBytes >= expectedPeak(baseline.liveBytes, totalBytes));

    for (auto& batch : batches) freeBatch(batch);
    const auto after = benchAllocationStats();
    CHECK(after.liveBytes == baseline.liveBytes);
    CHECK(after.peakLiveBytes >= expectedPeak(baseline.liveBytes, totalBytes));

    finish.store(true, std::memory_order_release);
    for (auto& w : workers) w.join();
}

} // namespace

int main() {
    testScalarAndArray();
    testNothrow();
    testAligned();
    testVectorGrowth();
    testResetPeak();
    testCrossThreadFrees();
    return 0;
}
