// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <cstdint>
#include <memory>

namespace nuski::gfx {
class DrawList;
class SkylineAtlas;
}

namespace nuski::gpu {

struct ExternalVulkanConfig {
    using Proc = void (*)();
    using GetDeviceProcAddr = Proc (*)(void*, const char*);
    using GetPhysicalDeviceMemoryProperties = void (*)(void*, void*);
    void* physicalDevice = nullptr;
    void* device = nullptr;
    GetDeviceProcAddr getDeviceProcAddr = nullptr;
    std::uint32_t frameSlots = 2;
    // Optional instance dispatch for hosts with a private loader.
    GetPhysicalDeviceMemoryProperties getPhysicalDeviceMemoryProperties = nullptr;
};

// Borrowed Vulkan 1.3 or VK_KHR_dynamic_rendering device, one graphics queue.
// Submit successful preparations in order, including their atlas transfers.
// Wait for the slot's fence before reuse and all outstanding work before
// destruction or reinitialization. Reinitialize if a recording is abandoned.
// The renderer never submits, waits for, or destroys the host's device.
class ExternalVulkanRenderer {
public:
    ExternalVulkanRenderer();
    ~ExternalVulkanRenderer();
    ExternalVulkanRenderer(const ExternalVulkanRenderer&) = delete;
    ExternalVulkanRenderer& operator=(const ExternalVulkanRenderer&) = delete;

    bool initialize(const ExternalVulkanConfig& config);
    bool valid() const noexcept;
    // Outside dynamic rendering, on the same command buffer as recordDraw.
    bool prepareFrame(void* vkCmd, std::uint32_t frameSlot, const gfx::DrawList& list,
                      gfx::SkylineAtlas& masks, gfx::SkylineAtlas& sprites);
    // Inside dynamic rendering with one single-sample color attachment, no depth/stencil.
    bool recordDraw(void* vkCmd, std::uint32_t frameSlot, std::uint32_t vkColorFormat,
                    std::uint32_t widthPx, std::uint32_t heightPx);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace nuski::gpu
