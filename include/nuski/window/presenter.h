// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include "nuski/gfx/atlas.h"
#include "nuski/gfx/draw_list.h"
#include "nuski/gfx/types.h"
#include "nuski/window/surface_handle.h"

#include <cstdint>
#include <memory>
#include <string_view>
#include <vector>

namespace nuski::window {

enum class RendererPolicy : std::uint8_t {
    Software = 0,   // Always SoftwareBackend (headless CI / fallback)
    GpuFirst,       // Immediate Vulkan / Metal / D3D12
    HybridAuto,     // SW Frame-0 commit (~3 ms) + seamless upgrade to GPU on demand
};

enum class PresentStatus : std::uint8_t {
    Ok = 0,
    FrameUnsupported,
    Failed,
};

struct PresentResult {
    bool ok = false;
    bool usedGpu = false;
    std::uint64_t frameDigest = 0; // Populated by software/readback backends
    PresentStatus status = ok ? PresentStatus::Ok : PresentStatus::Failed;
    // Blocking time in nextDrawable for a submitted Metal window frame. Zero if unavailable.
    std::uint64_t drawableWaitNs{};
};

class Presenter {
public:
    virtual ~Presenter() = default;
    virtual std::string_view backendName() const noexcept = 0;
    virtual bool isGpu() const noexcept = 0;
    virtual bool resize(std::uint32_t widthPx, std::uint32_t heightPx, float scale) = 0;
    virtual PresentResult present(const nuski::gfx::DrawList& list,
                                  nuski::gfx::SkylineAtlas& masks,
                                  nuski::gfx::SkylineAtlas& sprites,
                                  nuski::gfx::Rgba8 clearColor) = 0;
    // Optional RGBA8 readback for golden pixel parity & screenshot tests.
    virtual bool readbackRgba(std::vector<std::uint8_t>& outRgba,
                              std::uint32_t& outWidth,
                              std::uint32_t& outHeight) const = 0;
};

// Creates a CPU software presenter targeting a Headless or Wayland/XCB SHM surface.
std::unique_ptr<Presenter> createSoftwarePresenter(const NativeSurfaceHandle& handle);

} // namespace nuski::window
