// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

// Private to the opt-in diagnostic build. Resolve into disjoint readback
// ranges and read only after the final drain, never on a measured frame.
#include <windows.h>
#include <d3d12.h>
#include <wrl/client.h>
#include <array>
#include <chrono>
#include <cstdio>
#include <stdexcept>
#include <string_view>

namespace nuski::gpu::detail {
struct D3dProbe {
    using Clock = std::chrono::steady_clock;
    struct Sample {
        double waitUs{-1}, presentUs{};
        unsigned path{};
    };
    static constexpr UINT capacity = 512;
    Microsoft::WRL::ComPtr<ID3D12QueryHeap> heap;
    Microsoft::WRL::ComPtr<ID3D12Resource> ticks;
    UINT64 frequency{};
    UINT count{};
    std::array<Sample, capacity> samples{};
    Clock::time_point start{};
    bool waiting{};

    static double elapsed(Clock::time_point from) {
        return std::chrono::duration<double, std::micro>(Clock::now() - from).count();
    }

    template<class Presenter>
    void init(Presenter& p) {
        char name[16]{};
        const DWORD length = GetEnvironmentVariableA("NUSKI_D3D12_PATH", name, sizeof name);
        if (!length || !p.hwnd) return;
        if (length >= sizeof name) throw std::runtime_error("Invalid probe mode");
        const std::string_view mode(name);
        if (mode == "general") p.rectPipeline.Reset();
        if (mode != "default") p.cellPipeline.Reset();
        if (mode != "default") p.columnPipeline.Reset();
        D3D12_QUERY_HEAP_DESC desc{D3D12_QUERY_HEAP_TYPE_TIMESTAMP, capacity * 2, 0};
        if (FAILED(p.device->CreateQueryHeap(&desc, IID_PPV_ARGS(&heap))) ||
            FAILED(p.queue->GetTimestampFrequency(&frequency)) || !frequency)
            throw std::runtime_error("D3D12 timestamps unavailable");
        ticks = p.buffer(capacity * 2 * sizeof(UINT64), true);
    }

    bool active() const noexcept { return heap && count < capacity; }

    void beginWait() {
        if (!active() || waiting || samples[count].waitUs >= 0) return;
        waiting = true;
        start = Clock::now();
    }

    void ready(bool permitted) {
        if (!waiting) return;
        samples[count].waitUs = permitted ? elapsed(start) : -1;
        waiting = false;
    }

    void beginDraw(ID3D12GraphicsCommandList* cmd) {
        if (active()) cmd->EndQuery(heap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, count * 2);
    }

    void path(unsigned id) {
        if (active()) samples[count].path = id;
    }

    void endDraw(ID3D12GraphicsCommandList* cmd) {
        if (!active()) return;
        cmd->EndQuery(heap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, count * 2 + 1);
        cmd->ResolveQueryData(heap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, count * 2, 2,
                              ticks.Get(), UINT64(count) * 2 * sizeof(UINT64));
    }

    void presented(Clock::time_point before) {
        if (active()) samples[count++].presentUs = elapsed(before);
    }

    void report(const char* device) const noexcept {
        void* mapped{};
        if (!ticks || !count || FAILED(ticks->Map(0, nullptr, &mapped))) return;
        const auto* values = static_cast<const UINT64*>(mapped);
        std::printf("D3D12\t%s\t%u\n", device, count);
        for (UINT i = 0; i < count; ++i) {
            const auto& frame = samples[i];
            const double gpuUs = 1e6 * double(values[i * 2 + 1] - values[i * 2]) / double(frequency);
            std::printf("FRAME %u %u %.6f %.6f %.6f\n", i, frame.path, gpuUs, frame.waitUs, frame.presentUs);
        }
        D3D12_RANGE empty{};
        ticks->Unmap(0, &empty);
    }
};
} // namespace nuski::gpu::detail
