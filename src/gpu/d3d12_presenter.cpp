// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#ifdef _WIN32
#define NOMINMAX
#include "nuski/gpu/gpu_presenter.h"
#include "submission.h"
#include "win32_pacing.h"
#include "../window/win32_frame_wait.h"
#include <nuski/window/window.h>
#include "frame_ring.h"
#include "d3d12_rects.h"
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#ifdef NUSKI_D3D12_PROBE
#include "d3d12_probe.h"
#endif
#include "ui_sdf_vs.dxbc.h"
#include "ui_sdf_ps.dxbc.h"
#include "ui_rect_vs.dxbc.h"
#include "ui_rect_ps.dxbc.h"
#include "ui_cell_vs.dxbc.h"
#include "ui_cell_ps.dxbc.h"
#include "ui_columns_vs.dxbc.h"
#include "ui_columns_ps.dxbc.h"

#include <cstring>
#include <stdexcept>
#include <string_view>

namespace nuski::gpu {

namespace {
using Microsoft::WRL::ComPtr;
using Resource = ComPtr<ID3D12Resource>;

template<class T>
void leakCom(ComPtr<T>& ptr) noexcept {
    if (ptr) (void)ptr.Detach();
}
constexpr auto rgba = DXGI_FORMAT_R8G8B8A8_UNORM;
constexpr auto bgra = DXGI_FORMAT_B8G8R8A8_UNORM;

void check(HRESULT hr) {
    if (FAILED(hr)) throw std::runtime_error("D3D12 error " + std::to_string(hr));
}

DXGI_GPU_PREFERENCE gpuPreference() {
    wchar_t value[32]{};
    const auto length = GetEnvironmentVariableW(L"NUSKI_D3D12_GPU", value, 32);
    if (length < 32 && std::wstring_view(value, length) == L"high-performance")
        return DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE;
    return DXGI_GPU_PREFERENCE_MINIMUM_POWER;
}

struct Hardware {
    ComPtr<IDXGIFactory4> factory;
    ComPtr<ID3D12Device> device;
    GpuInfo info;
    bool canPreblend{};

    Hardware() {
        check(CreateDXGIFactory1(IID_PPV_ARGS(&factory)));
#ifdef NUSKI_D3D12_PARITY_TEST
        if (detail::forceWarpForParity) {
            ComPtr<IDXGIAdapter1> warp;
            check(factory->EnumWarpAdapter(IID_PPV_ARGS(&warp)));
            if (!select(warp.Get(), true)) throw std::runtime_error("D3D12 WARP unavailable");
            return;
        }
#endif
        ComPtr<IDXGIFactory6> modern;
        factory.As(&modern);
        const auto preference = gpuPreference();
        for (UINT i = 0; ; ++i) {
            ComPtr<IDXGIAdapter1> adapter;
            HRESULT hr = modern ? modern->EnumAdapterByGpuPreference(i, preference,
                                                                    IID_PPV_ARGS(&adapter))
                                : factory->EnumAdapters1(i, &adapter);
            if (hr == DXGI_ERROR_NOT_FOUND) break;
            check(hr);
            if (select(adapter.Get())) return;
        }
        throw std::runtime_error("no D3D12 hardware");
    }

    bool select(IDXGIAdapter1* adapter, bool allowSoftware = false) {
        DXGI_ADAPTER_DESC1 desc{};
        check(adapter->GetDesc1(&desc));
        if (!allowSoftware && (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) return false;
        if (FAILED(D3D12CreateDevice(adapter, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device)))) return false;
        D3D12_FEATURE_DATA_ARCHITECTURE architecture{};
        check(device->CheckFeatureSupport(D3D12_FEATURE_ARCHITECTURE, &architecture, sizeof(architecture)));
        char name[512]{};
        WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, name, sizeof(name), nullptr, nullptr);
        info = {true, name, bool(architecture.UMA)};
        // Virtual displays can expose the Basic Render Driver without the software flag.
        const bool warp = (desc.VendorId == 0x1414 && desc.DeviceId == 0x008c) ||
                          info.deviceName == "Microsoft Basic Render Driver";
        canPreblend = !warp && !(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE);
        return true;
    }

    Resource allocate(D3D12_RESOURCE_DESC desc, D3D12_HEAP_TYPE heap, D3D12_RESOURCE_STATES state) {
        D3D12_HEAP_PROPERTIES properties{};
        properties.Type = heap;
        properties.CreationNodeMask = properties.VisibleNodeMask = 1;
        Resource resource;
        check(device->CreateCommittedResource(&properties, D3D12_HEAP_FLAG_NONE, &desc, state,
                                              nullptr, IID_PPV_ARGS(&resource)));
        return resource;
    }

    Resource buffer(UINT64 size, bool read = false) {
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        desc.Width = std::max<UINT64>(size, 64);
        desc.Height = 1;
        desc.DepthOrArraySize = desc.MipLevels = 1;
        desc.SampleDesc.Count = 1;
        desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (read) return allocate(desc, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
        return allocate(desc, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
    }

    Resource texture(UINT w, UINT h, DXGI_FORMAT format, bool target, UINT layers = 1) {
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width = w;
        desc.Height = h;
        desc.DepthOrArraySize = static_cast<UINT16>(layers);
        desc.MipLevels = 1;
        desc.SampleDesc.Count = 1;
        desc.Format = format;
        if (target) desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        return allocate(desc, D3D12_HEAP_TYPE_DEFAULT, target ? D3D12_RESOURCE_STATE_COMMON
                                                             : D3D12_RESOURCE_STATE_COPY_DEST);
    }
};

void transition(ID3D12GraphicsCommandList* cmd, ID3D12Resource* resource,
                D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition = {resource, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, before, after};
    cmd->ResourceBarrier(1, &barrier);
}

D3D12_TEXTURE_COPY_LOCATION footprint(ID3D12Resource* buffer, DXGI_FORMAT format, UINT w, UINT h) {
    D3D12_TEXTURE_COPY_LOCATION loc{};
    loc.pResource = buffer;
    loc.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    UINT bytes = format == DXGI_FORMAT_R8_UNORM ? w : 4 * w;
    loc.PlacedFootprint.Footprint = {format, w, h, 1, (bytes + 255) & ~255u};
    return loc;
}

D3D12_TEXTURE_COPY_LOCATION imageLocation(ID3D12Resource* texture) {
    D3D12_TEXTURE_COPY_LOCATION location{};
    location.pResource = texture;
    location.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    return location;
}

// A spare flip buffer lets the compositor hold the front buffer without
// stalling the two reusable command slots.
constexpr UINT kBufferSlots = 2;
constexpr UINT kSwapBuffers = kBufferSlots + 1;
constexpr UINT kMaxTextureDim = 16384;

struct D3dFrame : detail::FrameResources {
    std::span<const gfx::DrawPrim> prims;
    D3dFrame(const gfx::DrawList& list, gfx::SkylineAtlas& m, gfx::SkylineAtlas& s)
        : FrameResources(list, m, s), prims(list.prims()) {}
};

struct UploadBuffer {
    Resource resource;
    UINT64 capacity{};
    void* mapped{};

    void reserve(Hardware& hw, UINT64 bytes) {
        if (resource && bytes <= capacity) return;
        // Committed buffers already occupy whole allocation units. Use the
        // slack so adding a primitive does not force a new allocation.
        constexpr UINT64 unit = D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT;
        capacity = (std::max<UINT64>(1, bytes) + unit - 1) & ~(unit - 1);
        resource = hw.buffer(capacity);
        D3D12_RANGE empty{};
        check(resource->Map(0, &empty, &mapped));
    }

    template<class T> ID3D12Resource* store(Hardware& hw, std::span<const T> items) {
        const auto bytes = items.size_bytes();
        reserve(hw, bytes);
        if (bytes) std::memcpy(mapped, items.data(), size_t(bytes));
        return resource.Get();
    }
};

// Small glyph and sprite edits share one mapped buffer per command slot.
// Never replace it while recording. Oversize copies use the ordinary
// per-submission resources, so a full atlas rebuild cannot grow this cache.
struct AtlasStaging {
    static constexpr UINT64 limit = D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT;
    UploadBuffer storage;
    UINT64 used{};

    BYTE* allocate(Hardware& hw, D3D12_TEXTURE_COPY_LOCATION& src) {
        const auto& fp = src.PlacedFootprint.Footprint;
        const auto bytes = UINT64(fp.RowPitch) * fp.Height;
        constexpr UINT64 alignment = D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT;
        const auto offset = (used + alignment - 1) & ~(alignment - 1);
        if (bytes > limit - offset) return nullptr;
        storage.reserve(hw, limit);
        used = offset + bytes;
        src.pResource = storage.resource.Get();
        src.PlacedFootprint.Offset = offset;
        return static_cast<BYTE*>(storage.mapped) + offset;
    }
};

struct Texture {
    Resource image;
    detail::AtlasUploadTracker tracker;
    UINT side{}, layers{};

    bool ensure(Hardware& hw, const detail::AtlasLayout& layout, DXGI_FORMAT format,
                std::vector<Resource>& retired) {
        if (image && side == layout.size && layers == layout.pages) return false;
        if (image) retired.push_back(std::move(image));
        side = layout.size;
        layers = layout.pages;
        image = hw.texture(side, side, format, false, layers);
        return true;
    }

    void bind(ID3D12Device* device, DXGI_FORMAT format, D3D12_CPU_DESCRIPTOR_HANDLE view) const {
        // The shader also expects an array view for an empty or single-page atlas.
        D3D12_SHADER_RESOURCE_VIEW_DESC desc{};
        desc.Format = format;
        desc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
        desc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        desc.Texture2DArray.MipLevels = 1;
        desc.Texture2DArray.ArraySize = layers;
        device->CreateShaderResourceView(image.Get(), &desc, view);
    }
};

struct D3D12Presenter final : detail::GpuBackend, Hardware {
    ComPtr<ID3D12CommandQueue> queue;
    FrameRing<kBufferSlots> ring;
    ComPtr<ID3D12CommandAllocator> allocators[kBufferSlots];
    HANDLE fenceEvent{};
    ComPtr<ID3D12GraphicsCommandList> cmd;
    ComPtr<ID3D12Fence> fence;
    ComPtr<ID3D12RootSignature> root;
    ComPtr<ID3D12PipelineState> pipeline, rectPipeline, cellPipeline, columnPipeline;
    detail::D3dDrawPlan plan;
    detail::D3dCells cells;
    detail::D3dColumns columns;
    ComPtr<ID3D12DescriptorHeap> rtv, srv;
    ComPtr<IDXGISwapChain3> chain;
    Resource targets[kSwapBuffers], readback;
    Texture masks, sprites;
    UploadBuffer primBuffers[kBufferSlots];
    UploadBuffer clipBuffers[kBufferSlots];
    AtlasStaging staging[kBufferSlots];
    std::vector<Resource> uploads[kBufferSlots], retired[kBufferSlots];
    UINT rtvStride{}, srvStride{};
    std::vector<std::uint8_t> pixels;
    UINT width{}, height{};
    UINT64 serial{};
    HWND hwnd{};
    using Wait = window::detail::WinFrameWait;
    static constexpr DWORD kWatchdogMs = 100;
    Wait latency, slotReady, retry;
    HANDLE frameReady{}, slotEvent{};
    UINT64 armedFence{};
    bool permitHeld{};
    UINT chainFlags{};
    bool failed{}, paused{}, occluded{};
#ifdef NUSKI_D3D12_PROBE
    detail::D3dProbe probe;
#endif

    ~D3D12Presenter() override {
        latency.cancel();
        slotReady.cancel();
        retry.cancel();
        if (frameReady) CloseHandle(frameReady);
        if (!fenceEvent) return;
        if (!drainForDestroy()) {
            leakGpuObjects();
            return;
        }
#ifdef NUSKI_D3D12_PROBE
        probe.report(info.deviceName.c_str());
#endif
        if (slotEvent) CloseHandle(slotEvent);
        CloseHandle(fenceEvent);
    }

    bool deviceRemoved() const noexcept {
        if (!device) return false;
        return FAILED(device->GetDeviceRemovedReason()) ||
               (fence && fence->GetCompletedValue() == UINT64_MAX);
    }

    bool waitForDestroy(UINT64 value) noexcept {
        if (!value) return true;
        if (fence->GetCompletedValue() < value) {
            if (FAILED(fence->SetEventOnCompletion(value, fenceEvent))) return deviceRemoved();
            if (WaitForSingleObject(fenceEvent, INFINITE) != WAIT_OBJECT_0) return deviceRemoved();
        }
        return fence->GetCompletedValue() >= value || deviceRemoved();
    }

    void drainCpuResourcesForDestroy() noexcept {
        ring.drainAll();
        for (auto& resources : uploads) resources.clear();
        for (auto& resources : retired) resources.clear();
    }

    bool drainForDestroy() noexcept {
        if (!queue || !fence) return true;
        const UINT64 target = serial + 1;
        const HRESULT signaled = queue->Signal(fence.Get(), target);
        bool complete = false;
        if (SUCCEEDED(signaled)) {
            serial = target;
            complete = waitForDestroy(target);
        } else {
            complete = deviceRemoved();
        }
        if (!complete) return false;
        drainCpuResourcesForDestroy();
        return true;
    }

    static void leakResources(std::vector<Resource>& resources) noexcept {
        for (auto& resource : resources) leakCom(resource);
        resources.clear();
    }

    void leakGpuObjects() noexcept {
#ifdef NUSKI_D3D12_PROBE
        leakCom(probe.heap);
        leakCom(probe.ticks);
#endif
        for (auto& resources : uploads) leakResources(resources);
        for (auto& resources : retired) leakResources(resources);
        for (auto& buffer : primBuffers) leakCom(buffer.resource);
        for (auto& buffer : clipBuffers) leakCom(buffer.resource);
        for (auto& arena : staging) leakCom(arena.storage.resource);
        for (auto& target : targets) leakCom(target);
        for (auto& allocator : allocators) leakCom(allocator);
        leakCom(masks.image);
        leakCom(sprites.image);
        leakCom(readback);
        leakCom(chain);
        leakCom(cmd);
        leakCom(fence);
        leakCom(queue);
        leakCom(root);
        leakCom(pipeline);
        leakCom(rectPipeline);
        leakCom(cellPipeline);
        leakCom(columnPipeline);
        leakCom(rtv);
        leakCom(srv);
        leakCom(device);
        leakCom(factory);
    }

    void waitForFence(UINT64 value) {
        if (!value) return;
        if (fence->GetCompletedValue() < value) {
            check(fence->SetEventOnCompletion(value, fenceEvent));
            if (WaitForSingleObject(fenceEvent, INFINITE) != WAIT_OBJECT_0)
                throw std::runtime_error("D3D12 fence wait failed");
        }
        if (fence->GetCompletedValue() == UINT64_MAX) throw std::runtime_error("device removed");
    }

    void drainAll() {
        // Every successful submission is signaled after Present. Failed
        // submissions use drainForDestroy(), which signals a fresh value.
        waitForFence(serial);
        ring.drainAll();
        for (auto& resources : uploads) resources.clear();
        for (auto& resources : retired) resources.clear();
    }

    std::string_view backendName() const noexcept override { return "D3D12"; }
    bool isGpu() const noexcept override { return true; }

    void signature() {
        D3D12_DESCRIPTOR_RANGE range{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 2, 2, 0, 0};
        D3D12_ROOT_PARAMETER params[4]{};
        params[0].ParameterType = params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
        params[0].Descriptor = {0, 0};
        params[1].Descriptor = {1, 0};
        params[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[2].DescriptorTable = {1, &range};
        params[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        params[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        params[3].Constants = {0, 0, 5};
        D3D12_STATIC_SAMPLER_DESC samplers[2]{};
        for (UINT i = 0; i < 2; ++i) {
            auto& s = samplers[i];
            s.Filter = i ? D3D12_FILTER_MIN_MAG_MIP_POINT : D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT;
            s.AddressU = s.AddressV = s.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            s.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
            s.MaxAnisotropy = 1;
            s.ShaderRegister = i;
            s.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        }
        D3D12_ROOT_SIGNATURE_DESC desc{4, params, 2, samplers, D3D12_ROOT_SIGNATURE_FLAG_NONE};
        ComPtr<ID3DBlob> blob;
        check(D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, nullptr));
        check(device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
                                          IID_PPV_ARGS(&root)));
    }

    void createPipeline() {
        signature();
        D3D12_GRAPHICS_PIPELINE_STATE_DESC desc{};
        desc.pRootSignature = root.Get();
        desc.VS = {nuski_sdf_vs, sizeof(nuski_sdf_vs)};
        desc.PS = {nuski_sdf_ps, sizeof(nuski_sdf_ps)};
        desc.SampleMask = UINT_MAX;
        desc.SampleDesc.Count = 1;
        desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        desc.NumRenderTargets = 1;
        desc.RTVFormats[0] = hwnd ? bgra : rgba;
        desc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        desc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        desc.RasterizerState.DepthClipEnable = TRUE;
        desc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS;
        auto& blend = desc.BlendState.RenderTarget[0];
        blend.BlendEnable = TRUE;
        blend.SrcBlend = blend.SrcBlendAlpha = D3D12_BLEND_ONE;
        blend.DestBlend = blend.DestBlendAlpha = D3D12_BLEND_INV_SRC_ALPHA;
        blend.BlendOp = blend.BlendOpAlpha = D3D12_BLEND_OP_ADD;
        blend.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        check(device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&pipeline)));
        desc.VS = {nuski_rect_vs, sizeof(nuski_rect_vs)};
        desc.PS = {nuski_rect_ps, sizeof(nuski_rect_ps)};
        // Continue with the general shader if the optional pipeline is unavailable.
        if (FAILED(device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&rectPipeline))))
            rectPipeline.Reset();
        // WARP's UNORM blend can differ by one byte from the precomposited
        // cells and columns. Keep its fixed-function blend for fractional edges.
        if (!canPreblend) return;
        blend.BlendEnable = FALSE;
        desc.VS = {nuski_cell_vs, sizeof(nuski_cell_vs)};
        desc.PS = {nuski_cell_ps, sizeof(nuski_cell_ps)};
        if (FAILED(device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&cellPipeline))))
            cellPipeline.Reset();
        desc.VS = {nuski_columns_vs, sizeof(nuski_columns_vs)};
        desc.PS = {nuski_columns_ps, sizeof(nuski_columns_ps)};
        if (FAILED(device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&columnPipeline))))
            columnPipeline.Reset();
    }

    void initialize(HWND window) {
        hwnd = window;
        D3D12_COMMAND_QUEUE_DESC q{};
        check(device->CreateCommandQueue(&q, IID_PPV_ARGS(&queue)));
        for (auto& allocator : allocators)
            check(device->CreateCommandAllocator(q.Type, IID_PPV_ARGS(&allocator)));
        check(device->CreateCommandList(0, q.Type, allocators[0].Get(), nullptr, IID_PPV_ARGS(&cmd)));
        check(cmd->Close());
        check(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)));
        fenceEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!fenceEvent) throw std::runtime_error("D3D12 fence event creation failed");
        if (hwnd) {
            slotEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
            if (!slotEvent) throw std::runtime_error("D3D12 slot event creation failed");
        }
        D3D12_DESCRIPTOR_HEAP_DESC heap{};
        heap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        heap.NumDescriptors = kBufferSlots;
        rtvStride = device->GetDescriptorHandleIncrementSize(heap.Type);
        check(device->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&rtv)));
        heap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
        heap.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        heap.NumDescriptors = 2 * kBufferSlots;
        srvStride = device->GetDescriptorHandleIncrementSize(heap.Type);
        check(device->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&srv)));
        createPipeline();
#ifdef NUSKI_D3D12_PROBE
        probe.init(*this);
#endif
    }

    void swapchain() {
        if (chain) {
            for (auto& target : targets) target.Reset();
            check(chain->ResizeBuffers(kSwapBuffers, width, height, bgra, chainFlags));
        } else {
            DXGI_SWAP_CHAIN_DESC1 desc{};
            desc.Width = width;
            desc.Height = height;
            desc.Format = bgra;
            desc.SampleDesc.Count = 1;
            desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
            desc.BufferCount = kSwapBuffers;
            desc.Scaling = DXGI_SCALING_NONE;
            desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
            ComPtr<IDXGISwapChain1> initial;
            desc.Flags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
            if (FAILED(factory->CreateSwapChainForHwnd(queue.Get(), hwnd, &desc, nullptr, nullptr, &initial))) {
                desc.Flags = 0;
                check(factory->CreateSwapChainForHwnd(queue.Get(), hwnd, &desc, nullptr, nullptr, &initial));
            }
            chainFlags = desc.Flags;
            (void)factory->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);
            check(initial.As(&chain));
            if (chainFlags) {
                // If the driver rejects two, its default latency of one is safe.
                if (FAILED(chain->SetMaximumFrameLatency(kBufferSlots)))
                    check(chain->SetMaximumFrameLatency(1));
                frameReady = chain->GetFrameLatencyWaitableObject();
            }
        }
        for (UINT i = 0; i < kSwapBuffers; ++i) check(chain->GetBuffer(i, IID_PPV_ARGS(&targets[i])));
    }

    bool recreateTarget(UINT w, UINT h) {
        try {
            drainAll();
            if (hwnd) swapchain();
            else {
                targets[0] = texture(w, h, rgba, true);
                readback = buffer(UINT64((4 * w + 255) & ~255u) * h, true);
            }
            return true;
        } catch (const std::exception&) {
            failed = true;
            return false;
        }
    }

    static bool validDimensions(UINT w, UINT h) {
        return detail::validSize(w, h) && w <= kMaxTextureDim && h <= kMaxTextureDim;
    }

    bool sameTarget(UINT w, UINT h) const {
        return !paused && targets[0] && width == w && height == h;
    }

    bool resize(UINT w, UINT h, float) override {
        if (failed) return false;
        if (w == 0 || h == 0) {
            paused = true;
            occluded = false;
            width = 0;
            height = 0;
            pixels.clear();
            return true;
        }
        if (!validDimensions(w, h)) return false;
        if (sameTarget(w, h)) return true;
        paused = false;
        occluded = false;
        width = w;
        height = h;
        pixels.clear();
        return recreateTarget(w, h);
    }

    void upload(D3D12_TEXTURE_COPY_LOCATION& copy, const BYTE* src, UINT bytes, UINT stride) {
        const auto& fp = copy.PlacedFootprint.Footprint;
        const UINT rows = fp.Height, pitch = fp.RowPitch;
        void* data = staging[ring.index()].allocate(*this, copy);
        const bool transient = !data;
        if (transient) {
            auto& pending = uploads[ring.index()];
            pending.push_back(buffer(UINT64(pitch) * rows));
            copy.pResource = pending.back().Get();
            D3D12_RANGE empty{};
            check(copy.pResource->Map(0, &empty, &data));
        }
        for (UINT i = 0; i < rows; ++i)
            std::memcpy(static_cast<BYTE*>(data) + i * pitch, src + i * stride, bytes);
        if (transient) copy.pResource->Unmap(0, nullptr);
    }

    void uploadTexture(Texture& tex, const detail::AtlasLayout& layout, DXGI_FORMAT format, UINT slot) {
        bool fresh = tex.ensure(*this, layout, format, retired[ring.index()]);
        auto dest = imageLocation(tex.image.Get());
        bool copying = fresh;
        for (UINT i = 0; i < layout.atlas.pageCount(); ++i) {
            auto r = tex.tracker.dirtyForPage(layout, i, fresh);
            if (r.empty()) continue;
            if (!copying) transition(cmd.Get(), tex.image.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                                     D3D12_RESOURCE_STATE_COPY_DEST);
            copying = true;
            auto src = footprint(nullptr, format, r.width, r.height);
            upload(src, layout.source(i, r), r.width * UINT(layout.atlas.format()), layout.stride(i));
            dest.SubresourceIndex = i; // One mip per layer.
            cmd->CopyTextureRegion(&dest, r.x, r.y, 0, &src, nullptr);
        }
        if (copying) transition(cmd.Get(), tex.image.Get(), D3D12_RESOURCE_STATE_COPY_DEST,
                                 D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        auto view = srv->GetCPUDescriptorHandleForHeapStart();
        view.ptr += (ring.index() * 2 + slot) * srvStride;
        tex.bind(device.Get(), format, view);
    }

    void drawBatches(D3D12_GPU_VIRTUAL_ADDRESS base) {
        for (const auto& batch : plan.draws()) {
            cmd->SetPipelineState(batch.rects ? rectPipeline.Get() : pipeline.Get());
            // Rebase the SRV, since shader instance IDs are relative to each draw.
            cmd->SetGraphicsRootShaderResourceView(0, base + batch.first * sizeof(gfx::DrawPrim));
#ifdef NUSKI_D3D12_PROBE
            if (batch.rects) probe.path(1);
#endif
            if (batch.rects) cmd->DrawInstanced(6 * UINT(batch.count), 1, 0, 0);
            else cmd->DrawInstanced(6, UINT(batch.count), 0, 0);
        }
    }

    bool drawColumns(const D3dFrame& frame) {
        if (!columnPipeline) return false;
        auto layer = columns.build(plan, frame.prims, width, height);
        if (layer.empty()) return false;
#ifdef NUSKI_D3D12_PROBE
        probe.path(3);
#endif
        auto* data = primBuffers[ring.index()].store(*this, layer);
        cmd->SetPipelineState(columnPipeline.Get());
        cmd->SetGraphicsRootShaderResourceView(0, data->GetGPUVirtualAddress());
        cmd->SetGraphicsRoot32BitConstant(3, plan.clear.pack(), 4);
        cmd->DrawInstanced(3, 1, 0, 0);
        return true;
    }

    void draw(ID3D12Resource* target, const D3dFrame& frame, gfx::Rgba8 clear) {
        transition(cmd.Get(), target, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_RENDER_TARGET);
        const auto slotIndex = ring.index();
        auto view = rtv->GetCPUDescriptorHandleForHeapStart();
        view.ptr += slotIndex * rtvStride;
        device->CreateRenderTargetView(target, nullptr, view);
        D3D12_VIEWPORT vp{0, 0, float(width), float(height), 0, 1};
        D3D12_RECT scissor{0, 0, LONG(width), LONG(height)};
        cmd->RSSetViewports(1, &vp);
        cmd->RSSetScissorRects(1, &scissor);
        cmd->OMSetRenderTargets(1, &view, FALSE, nullptr);
        plan.build(frame.prims, frame.clips, width, height, clear, bool(rectPipeline));
        cmd->SetGraphicsRootSignature(root.Get());
        auto push = frame.push(width, height);
        cmd->SetGraphicsRoot32BitConstants(3, 4, &push, 0);
        cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        if (drawColumns(frame)) return;
        if (cellPipeline) {
            auto layer = cells.build(plan, frame.prims, width, height);
            if (!layer.empty()) {
#ifdef NUSKI_D3D12_PROBE
                probe.path(2);
#endif
                auto* data = primBuffers[slotIndex].store(*this, layer);
                cmd->SetPipelineState(cellPipeline.Get());
                cmd->SetGraphicsRootShaderResourceView(0, data->GetGPUVirtualAddress());
                cmd->DrawInstanced(6 * UINT(layer.size()), 1, 0, 0);
                return;
            }
        }
        auto c = plan.clear.premultiply();
        float values[]{c.r / 255.f, c.g / 255.f, c.b / 255.f, c.a / 255.f};
        cmd->ClearRenderTargetView(view, values, 0, nullptr);
        if (plan.draws().empty()) return;
        ID3D12DescriptorHeap* heap = srv.Get();
        cmd->SetDescriptorHeaps(1, &heap);
        cmd->SetGraphicsRootShaderResourceView(
            1, clipBuffers[slotIndex].store(*this, std::span(frame.clips))->GetGPUVirtualAddress());
        auto table = srv->GetGPUDescriptorHandleForHeapStart();
        table.ptr += slotIndex * 2 * srvStride;
        cmd->SetGraphicsRootDescriptorTable(2, table);
        drawBatches(primBuffers[slotIndex].store(*this, frame.prims)->GetGPUVirtualAddress());
    }

    void finish(ID3D12Resource* target, FrameRing<kBufferSlots>::Submission& submission) {
        auto state = D3D12_RESOURCE_STATE_RENDER_TARGET;
        if (!chain) {
            transition(cmd.Get(), target, state, D3D12_RESOURCE_STATE_COPY_SOURCE);
            state = D3D12_RESOURCE_STATE_COPY_SOURCE;
            auto dest = footprint(readback.Get(), rgba, width, height);
            auto src = imageLocation(target);
            cmd->CopyTextureRegion(&dest, 0, 0, 0, &src, nullptr);
        }
        transition(cmd.Get(), target, state, D3D12_RESOURCE_STATE_COMMON);
        check(cmd->Close());
        ID3D12CommandList* commands[]{cmd.Get()};
        queue->ExecuteCommandLists(1, commands);
        // Let the window compositor take the latest frame. Waiting for a vblank
        // here stalled the following queue fence for ~250 ms on a hybrid laptop.
        // Keep tearing disabled and bound outstanding work with the frame ring.
#ifdef NUSKI_D3D12_PROBE
        const auto beforePresent = detail::D3dProbe::Clock::now();
#endif
        const HRESULT presented = chain ? chain->Present(0, 0) : S_OK;
#ifdef NUSKI_D3D12_PROBE
        probe.presented(beforePresent);
#endif
        check(queue->Signal(fence.Get(), ++serial));
        submission.commit(serial);
        if (presented == S_OK) {
            permitHeld = false;
            detail::markGpuFrameSubmitted();
        }
        if (presented == DXGI_STATUS_OCCLUDED) {
            occluded = true;
        } else {
            occluded = false;
            check(presented);
        }
        if (!hwnd) {
            waitForFence(serial);
            readPixels();
        }
    }

    void readPixels() {
        pixels.resize(size_t(width) * height * 4);
        void* data{};
        check(readback->Map(0, nullptr, &data));
        UINT pitch = (width * 4 + 255) & ~255u;
        for (UINT i = 0; i < height; ++i)
            std::memcpy(pixels.data() + i * width * 4, static_cast<BYTE*>(data) + i * pitch, width * 4);
        D3D12_RANGE empty{};
        readback->Unmap(0, &empty);
    }

    bool isOccluded() {
        if (!occluded || !chain) return false;
        const HRESULT status = chain->Present(0, DXGI_PRESENT_TEST);
        if (status == DXGI_STATUS_OCCLUDED) return true;
        check(status);
        occluded = false;
        return false;
    }

    // DXGI's latency object is consumable. Hold the permit across a deferred
    // fence, a skipped paint or an unsupported frame until a real submission.
    bool acquirePermit(Window* window) {
        if (!frameReady || permitHeld) return false;
        if (window && latency.pending()) return true;
        latency.cancel();
        const auto result = latency.take();
        if (result == Wait::Result::Signaled) {
            permitHeld = true;
            return false;
        }
        if (result == Wait::Result::Failed)
            throw std::runtime_error("DXGI latency wait failed");
        if (result == Wait::Result::Timeout && deviceRemoved())
            throw std::runtime_error("device removed");
        return waitForPermit(window);
    }

    bool waitForPermit(Window* window) {
        const DWORD status = WaitForSingleObject(frameReady, window ? 0 : kWatchdogMs);
        if (status == WAIT_OBJECT_0) {
            permitHeld = true;
            return false;
        }
        if (window) {
            if (status == WAIT_TIMEOUT && latency.arm(*window, frameReady, kWatchdogMs)) return true;
            throw std::runtime_error("Cannot wait for DXGI latency");
        }
        // Standalone present() has no event loop. Keep its bounded fallback.
        if (deviceRemoved()) throw std::runtime_error("device removed");
        CloseHandle(std::exchange(frameReady, nullptr));
        return false;
    }

    bool deferFence(Window& window, UINT64 target) {
        if (slotReady.pending()) return true;
        const auto result = slotReady.take();
        const auto completed = fence->GetCompletedValue();
        if (completed == UINT64_MAX || result == Wait::Result::Failed)
            throw std::runtime_error("D3D12 slot wait failed");
        if (completed >= target) return false;
        // This event is separate from synchronous drains. A wake for an
        // earlier target after a canceled paint must never free a newer slot.
        if (armedFence != target) {
            check(fence->SetEventOnCompletion(target, slotEvent));
            armedFence = target;
        }
        if (!slotReady.arm(window, slotEvent, kWatchdogMs))
            throw std::runtime_error("Cannot wait for D3D12 slot");
        return true;
    }

    bool deferSubmission(Window& window) {
#ifdef NUSKI_D3D12_PROBE
        probe.beginWait();
#endif
        if (acquirePermit(&window)) return true;
#ifdef NUSKI_D3D12_PROBE
        probe.ready(permitHeld);
#endif
        return deferFence(window, ring.fence(ring.index()));
    }

    bool deferFrame(Window& window) {
        if (failed || !hwnd) return false;
        if (retry.pending()) return true;
        retry.take();
        try {
            const UINT w = window.physicalWidth(), h = window.physicalHeight();
            if (!sameTarget(w, h)) {
                if (deferFence(window, serial)) return true;
                if (!resize(w, h, window.scale())) return false;
            }
            if (isOccluded()) return retry.arm(window, nullptr, 16);
            return deferSubmission(window);
        } catch (const std::exception&) {
            failed = true;
            return false; // Hybrid retires the failed backend on resize.
        }
    }

    PresentResult renderFrame(D3dFrame& frame, gfx::Rgba8 clear) {
        const auto slotIndex = ring.index();
        acquirePermit(nullptr);
        slotReady.cancel();
        waitForFence(ring.fence(slotIndex));
        auto submission = ring.acquire();
        staging[slotIndex].used = 0;
        uploads[slotIndex].clear();
        retired[slotIndex].clear();
        auto& allocator = allocators[slotIndex];
        check(allocator->Reset());
        check(cmd->Reset(allocator.Get(), pipeline.Get()));
        uploadTexture(masks, frame.masks, DXGI_FORMAT_R8_UNORM, 0);
        uploadTexture(sprites, frame.sprites, rgba, 1);
        auto* target = targets[chain ? chain->GetCurrentBackBufferIndex() : 0].Get();
#ifdef NUSKI_D3D12_PROBE
        probe.beginDraw(cmd.Get());
#endif
        draw(target, frame, clear);
#ifdef NUSKI_D3D12_PROBE
        probe.endDraw(cmd.Get());
#endif
        finish(target, submission);
        frame.uploaded();
        masks.tracker.markUploaded(frame.masks);
        sprites.tracker.markUploaded(frame.sprites);
        return {true, true, eagerDigest ? readbackDigest() : 0};
    }

    PresentResult present(const gfx::DrawList& list, gfx::SkylineAtlas& m, gfx::SkylineAtlas& s,
                          gfx::Rgba8 clear) override {
        detail::beginGpuFrameSubmissionTracking();
        if (failed) return {false, false, 0, PresentStatus::Failed};
        if (paused || width == 0 || height == 0) return {true, true, 0, PresentStatus::Ok};
        if (!targets[0]) return {false, false, 0, PresentStatus::Failed};
        try {
            if (isOccluded()) return {true, true, 0, PresentStatus::Ok};
            D3dFrame frame(list, m, s);
            return renderFrame(frame, clear);
        } catch (const detail::FrameUnsupportedError&) {
            return {false, false, 0, PresentStatus::FrameUnsupported};
        } catch (const std::exception&) {
            failed = true;
            return {false, false, 0, PresentStatus::Failed};
        }
    }

    std::uint64_t readbackDigest() const override {
        return failed || pixels.empty() ? 0 : detail::digest(pixels);
    }

    bool readbackRgba(std::vector<std::uint8_t>& out, UINT& w, UINT& h) const override {
        if (failed || pixels.empty()) return false;
        out = pixels;
        w = width;
        h = height;
        return true;
    }
};
} // namespace

bool detail::deferGpuFrame(GpuBackend& presenter, Window& window) {
    auto* d3d = dynamic_cast<D3D12Presenter*>(&presenter);
    return d3d && d3d->deferFrame(window);
}

std::uint64_t detail::gpuAdapterId(const GpuBackend& presenter) {
    const auto* d3d = dynamic_cast<const D3D12Presenter*>(&presenter);
    if (!d3d) return 0;
    const auto id = d3d->device->GetAdapterLuid();
    return (std::uint64_t(id.HighPart) << 32) | id.LowPart;
}

GpuInfo queryGpuInfo() {
    try {
        return Hardware().info;
    } catch (const std::exception&) {
        return {};
    }
}

std::unique_ptr<detail::GpuBackend> detail::makeGpuBackend(const NativeSurfaceHandle& h,
                                                           bool offscreen) {
    if (!offscreen && (h.kind != window::SurfaceKind::Win32 || !h.surface)) return {};
    try {
        auto gpu = std::make_unique<D3D12Presenter>();
        gpu->initialize(offscreen ? nullptr : static_cast<HWND>(h.surface));
        if (h.widthPx && h.heightPx) {
            if (!gpu->resize(h.widthPx, h.heightPx, h.scale)) return {};
        } else {
            gpu->paused = true;
        }
        return gpu;
    } catch (const std::exception&) {
        return {};
    }
}
} // namespace nuski::gpu
#endif
