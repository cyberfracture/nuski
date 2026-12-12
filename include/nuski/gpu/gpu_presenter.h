#pragma once

#include "nuski/window/presenter.h"

#include <string>

namespace nuski::window { class Window; }

namespace nuski::gpu {

using window::NativeSurfaceHandle;
using window::Presenter;
using window::PresentResult;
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
};

// The optional software commit sink must outlive the presenter.
std::unique_ptr<HybridPresenter> createPresenter(const NativeSurfaceHandle& handle,
                                                 RendererPolicy policy, Window* swSink = nullptr);

namespace detail {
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
    bool linear{true}, filterChosen{};

    explicit AtlasLayout(gfx::SkylineAtlas&);
    unsigned height() const { return size * pages; }
    float scale() const { return float(gfx::SkylineAtlas::maxSize) / size; }
    gfx::AtlasRect dirty(unsigned page, bool fresh) const;
    const std::uint8_t* source(unsigned page, gfx::AtlasRect rect) const;
    unsigned stride(unsigned page) const;
};

struct Frame {
    AtlasLayout masks, sprites;
    std::vector<gfx::DrawPrim> prims;
    std::vector<ClipGpu> clips;
    std::uint64_t token;

    Frame(const gfx::DrawList&, gfx::SkylineAtlas&, gfx::SkylineAtlas&);
    Frame(const Frame&) = delete;
    ~Frame();
    Push push(unsigned width, unsigned height) const;
    void uploaded();
};

std::uint64_t digest(std::span<const std::uint8_t> pixels);
bool validSize(unsigned width, unsigned height);
} // namespace detail
} // namespace nuski::gpu
