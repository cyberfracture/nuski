// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <cstdint>

std::uint64_t benchAllocationCount() noexcept;

struct BenchAllocStats {
    std::uint64_t threadCount{};
    std::uint64_t threadBytes{};
    std::uint64_t processCount{};
    std::uint64_t processBytes{};
    std::int64_t liveBytes{};
    std::uint64_t peakLiveBytes{};
};

BenchAllocStats benchAllocationStats() noexcept;
void benchResetPeakLiveBytes() noexcept;
