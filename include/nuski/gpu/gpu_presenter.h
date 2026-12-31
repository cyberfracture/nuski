// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include "nuski/window/presenter.h"

#include <stdexcept>
#include <string>

namespace nuski { class ThreadPool; }
namespace nuski::window { class Window; }

namespace nuski::gpu {

using window::NativeSurfaceHandle;
using window::Presenter;
using window::PresentResult;
using window::PresentStatus;
using window::RendererPolicy;
using window::Window;

struct GpuInfo {
    bool available{};
    std::string deviceName;
    bool integrated{};
};

// Probing explicitly initializes the platform loader. HybridAuto does not probe on construction.
GpuInfo queryGpuInfo();
std::unique_ptr<Presenter> createGpuPresenter(const NativeSurfaceHandle& handle,
                                              bool offscreenReadback = false);

class HybridPresenter : public Presenter {
public:
    virtual bool upgradeToGpu() = 0;
    // Hybrid present() leaves PresentResult::frameDigest zero. Hash the last
    // readable frame on demand (software BGRA or offscreen GPU RGBA).
    virtual std::uint64_t frameDigest() const = 0;
    // The caller owns the pool and must keep it alive while attached.
    virtual void setSoftwareThreadPool(ThreadPool*) noexcept {}
};

// The optional software commit sink must outlive the presenter.
std::unique_ptr<HybridPresenter> createPresenter(const NativeSurfaceHandle& handle,
                                                 RendererPolicy policy, Window* swSink = nullptr);

namespace detail {
#ifdef NUSKI_VULKAN_PARITY_TEST
// Exercise Vulkan offscreen on hosts that expose only a CPU ICD.
void allowCpuIcdForParity();
// Initial data accepted by the most recent Vulkan cache creation on this thread.
std::size_t pipelineCacheBytesForParity();
#endif

struct GpuBackend : Presenter {
    bool eagerDigest = true;
    virtual std::uint64_t readbackDigest() const = 0;
};

std::unique_ptr<GpuBackend> makeGpuBackend(const NativeSurfaceHandle&, bool offscreen);

struct FrameUnsupportedError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// std430 array stride in ui_sdf.frag. The parent follows the two float4s.
struct alignas(16) ClipGpu {
    gfx::ClipRect rect;
    std::uint32_t parent, padding[3];
};
static_assert(sizeof(ClipGpu) == 48 && offsetof(ClipGpu, parent) == 32);

struct Push {
    float width, height, maskScale, spriteScale;
};
static_assert(sizeof(Push) == 16);

struct AtlasLayout {
    gfx::SkylineAtlas& atlas;
    unsigned size{1}, pages{1};

    explicit AtlasLayout(gfx::SkylineAtlas&);
    unsigned height() const { return size * pages; }
    float scale() const { return float(gfx::SkylineAtlas::maxSize) / size; }
    gfx::AtlasRect dirty(unsigned page, bool fresh) const;
    const std::uint8_t* source(unsigned page, gfx::AtlasRect rect) const;
    unsigned stride(unsigned page) const;
};

struct AtlasUploadTracker {
    std::uint64_t atlasIdentity{};
    std::vector<std::uint64_t> epochs;
    std::vector<std::uint64_t> serials;
    std::vector<std::uint64_t> clearEpochs;
    std::vector<unsigned> sizes;

    gfx::AtlasRect dirtyForPage(const AtlasLayout& layout, unsigned page, bool fresh) const;
    void markUploaded(const AtlasLayout& layout);
};

// Resource validation and atlas pins are shared between presenters. Only a
// backend retaining the primitive stream needs to materialize an owned copy.
struct FrameResources {
    AtlasLayout masks, sprites;
    std::vector<ClipGpu> clips;
    std::uint64_t token{};

    FrameResources(const gfx::DrawList&, gfx::SkylineAtlas&, gfx::SkylineAtlas&);
    FrameResources(const FrameResources&) = delete;
    ~FrameResources();
    Push push(unsigned width, unsigned height) const;
    void uploaded();
};

struct Frame : FrameResources {
    std::vector<gfx::DrawPrim> prims;
    Frame(const gfx::DrawList&, gfx::SkylineAtlas&, gfx::SkylineAtlas&);
};

std::uint64_t digest(std::span<const std::uint8_t> pixels);
bool validSize(unsigned width, unsigned height);
} // namespace detail
} // namespace nuski::gpu
