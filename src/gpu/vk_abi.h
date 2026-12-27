// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

// Linux Vulkan 1.1 C ABI subset. Dispatchable handles are pointers, all other
// handles occupy eight bytes. No Vulkan SDK headers or loader import library.
#include <cstddef>
#include <cstdint>
#include <dlfcn.h>
#include <stdexcept>

namespace nuski::gpu::vk {
using U = std::uint32_t;
using I = std::int32_t;
using H = std::uint64_t;
using D = void*;
using Ptr = const void*;
constexpr U ignored = ~0u, api11 = (1u << 22) | (1u << 12);
constexpr U integrated = 1, discrete = 2, cpu = 4;
constexpr U r8 = 9, rgba8 = 37, bgra8 = 44;
constexpr U undefined = 0, colorAttachment = 2, shaderRead = 5, transferSrc = 6,
            transferDst = 7, presentSrc = 1000001002;
constexpr U top = 1, fragment = 0x80, colorOutput = 0x400, transfer = 0x1000, host = 0x4000;
constexpr U readShader = 0x20, writeColor = 0x100, readTransfer = 0x800,
            writeTransfer = 0x1000, readHost = 0x2000;
constexpr U vertexStage = 1, fragmentStage = 16, stages = vertexStage | fragmentStage;
constexpr U storageBuffer = 7, combinedSampler = 1;
constexpr U dynamicViewport = 0, dynamicScissor = 1;
constexpr U fenceSignaled = 1;
constexpr I suboptimal = 1000001003, outOfDate = -1000001004;

struct Extent { U width, height; };
struct Extent3 { U width, height, depth; };
struct Rect { I x, y; Extent extent; };
struct Viewport { float x, y, width, height, minDepth, maxDepth; };
struct ApplicationInfo {
    U type = 0; Ptr next{}; const char* name = "Nuski"; U version{};
    const char* engine{}; U engineVersion{}, api = api11;
};
struct InstanceInfo {
    U type = 1; Ptr next{}; U flags{}; const ApplicationInfo* app{};
    U layers{}; Ptr layerNames{}; U extensions{}; const char* const* names{};
};
struct alignas(8) Properties {
    U api, driver, vendor, id, deviceType;
    char name[256];
    // UUID, VkPhysicalDeviceLimits and sparse properties are output only.
    std::byte remainder[1024];
};
struct Family { U flags, count, timestampBits; Extent3 granularity; };
struct MemoryType { U flags, heap; };
struct MemoryHeap { H size; U flags; };
struct MemoryProperties { U count; MemoryType types[32]; U heapCount; MemoryHeap heaps[16]; };
struct QueueInfo {
    U type = 2; Ptr next{}; U flags{}, family{}, count = 1; const float* priorities{};
};
struct DeviceInfo {
    U type = 3; Ptr next{}; U flags{}, count = 1; const QueueInfo* queues{};
    U layers{}; Ptr layerNames{}; U extensions{}; const char* const* names{}; Ptr features{};
};
struct WaylandInfo { U type = 1000006000; Ptr next{}; U flags{}; D display{}, surface{}; };
struct XcbInfo { U type = 1000005000; Ptr next{}; U flags{}; D connection{}; U window{}; };
struct Capabilities {
    U minImages, maxImages; Extent current, min, max;
    U maxLayers, transforms, currentTransform, composite, usage;
};
struct Format { U format, space; };
struct SwapchainInfo {
    U type = 1000001000; Ptr next{}; U flags{}; H surface{};
    U count{}, format{}, space{}; Extent extent{}; U layers = 1, usage = 16, sharing{}, families{};
    const U* indices{}; U transform{}, alpha{}, mode = 2, clipped = 1; H old{};
};
struct PresentInfo {
    U type = 1000001001; Ptr next{}; U waitCount = 1; const H* wait{};
    U count = 1; const H* chains{}; const U* indices{}; I* results{};
};

struct Requirements { H size, alignment; U typeBits; };
struct AllocateInfo { U type = 5; Ptr next{}; H size{}; U index{}; };
struct BufferInfo {
    U type = 12; Ptr next{}; U flags{}; H size{}; U usage{}, sharing{}, families{}; const U* indices{};
};
struct ImageInfo {
    U type = 14; Ptr next{}; U flags{}, imageType = 1, format{}; Extent3 extent{};
    U mips = 1, layers = 1, samples = 1, tiling{}, usage{}, sharing{}, families{};
    const U* indices{}; U layout{};
};
struct Range { U aspect = 1, baseMip{}, mips = 1, baseLayer{}, layers = 1; };
struct ViewInfo {
    U type = 15; Ptr next{}; U flags{}; H image{}; U viewType = 1, format{}, swizzle[4]{};
    Range range{};
};
struct SamplerInfo {
    U type = 31; Ptr next{}; U flags{}, mag{}, min{}, mip{}, u = 2, v = 2, w = 2;
    float bias{}; U anisotropy{}; float maxAnisotropy = 1; U compare{}, op{};
    float minLod{}, maxLod{}; U border{}, unnormalized{};
};
struct ImageBarrier {
    U type = 45; Ptr next{}; U src{}, dst{}, before{}, after{}, srcQueue = ignored, dstQueue = ignored;
    H image{}; Range range{};
};
struct MemoryBarrier { U type = 46; Ptr next{}; U src{}, dst{}; };
struct BufferImageCopy {
    H offset{}; U rowLength{}, imageHeight{}, aspect = 1, mip{}, baseLayer{}, layers = 1;
    I x{}, y{}, z{}; Extent3 extent{};
};
struct Binding { U binding, type, count, stages; const H* samplers; };
struct SetLayoutInfo { U type = 32; Ptr next{}; U flags{}, count{}; const Binding* bindings{}; };
struct PoolSize { U type, count; };
struct DescriptorPoolInfo {
    U type = 33; Ptr next{}; U flags{}, maxSets = 1, count{}; const PoolSize* sizes{};
};
struct SetInfo { U type = 34; Ptr next{}; H pool{}; U count = 1; const H* layouts{}; };
struct DescriptorImage { H sampler, view; U layout; };
struct DescriptorBuffer { H buffer, offset, range; };
struct Write {
    U type = 35; Ptr next{}; H set{}; U binding{}, element{}, count = 1, descriptorType{};
    const DescriptorImage* images{}; const DescriptorBuffer* buffers{}; const H* texels{};
};
struct PushRange { U stages, offset, size; };
struct LayoutInfo {
    U type = 30; Ptr next{}; U flags{}, count = 1; const H* layouts{};
    U rangeCount = 1; const PushRange* ranges{};
};
struct Attachment {
    U flags{}, format{}, samples = 1, load = 1, store{}, stencilLoad = 2, stencilStore = 1,
      initial{}, finalLayout{};
};
struct Reference { U index, layout; };
struct Subpass {
    U flags{}, bindPoint{}, inputs{}; Ptr inputAttachments{}; U count = 1; const Reference* colors{};
    Ptr resolve{}, depth{}; U preserveCount{}; const U* preserve{};
};
struct RenderPassInfo {
    U type = 38; Ptr next{}; U flags{}, count = 1; const Attachment* attachments{};
    U subpassCount = 1; const Subpass* subpasses{}; U dependencyCount{}; Ptr dependencies{};
};
struct FramebufferInfo {
    U type = 37; Ptr next{}; U flags{}; H pass{}; U count = 1; const H* views{};
    U width{}, height{}, layers = 1;
};
struct ShaderInfo {
    U type = 16; Ptr next{}; U flags{}; std::size_t bytes{}; const U* code{};
};
struct CacheInfo { U type = 17; Ptr next{}; U flags{}; std::size_t bytes{}; Ptr data{}; };
struct Stage {
    U type = 18; Ptr next{}; U flags{}, stage{}; H module{}; const char* entry = "main"; Ptr spec{};
};
struct VertexInput {
    U type = 19; Ptr next{}; U flags{}, bindingCount{}; Ptr bindings{}; U attributeCount{}; Ptr attributes{};
};
struct Assembly { U type = 20; Ptr next{}; U flags{}, topology = 3, restart{}; };
struct Viewports {
    U type = 22; Ptr next{}; U flags{}, count = 1; const Viewport* ports{};
    U scissorCount = 1; const Rect* scissors{};
};
struct Raster {
    U type = 23; Ptr next{}; U flags{}, clamp{}, discard{}, polygon{}, cull{}, front{}, bias{};
    float constant{}, maxBias{}, slope{}, lineWidth = 1;
};
struct Multisample {
    U type = 24; Ptr next{}; U flags{}, samples = 1, shading{}; float minimum{};
    const U* mask{}; U alphaCoverage{}, alphaOne{};
};
struct BlendAttachment {
    // ONE, ONE_MINUS_SRC_ALPHA, ADD for both color and alpha.
    U enable = 1, src = 1, dst = 7, op{}, srcAlpha = 1, dstAlpha = 7, alphaOp{}, mask = 15;
};
struct Blend {
    U type = 26; Ptr next{}; U flags{}, logicEnable{}, logicOp{}, count = 1;
    const BlendAttachment* attachments{}; float constants[4]{};
};
struct DynamicState {
    U type = 27; Ptr next{}; U flags{}, count{}; const U* states{};
};
// VkPipelineRenderingCreateInfoKHR, promoted unchanged in Vulkan 1.3.
struct PipelineRenderingInfo {
    U type = 1000044002; Ptr next{}; U viewMask{}, colorCount = 1;
    const U* colorFormats{}; U depthFormat{}, stencilFormat{};
};
static_assert(sizeof(D) != 8 || sizeof(PipelineRenderingInfo) == 40);
struct PipelineInfo {
    U type = 28; Ptr next{}; U flags{}, count = 2; const Stage* stages{};
    const VertexInput* input{}; const Assembly* assembly{}; Ptr tessellation{};
    const Viewports* viewport{}; const Raster* raster{}; const Multisample* samples{};
    Ptr depth{}; const Blend* blend{}; const DynamicState* dynamic{};
    H layout{}, pass{}; U subpass{}; H base{}; I index = -1;
};
struct SimpleInfo { U type; Ptr next{}; U flags{}; };
struct CommandPoolInfo { U type = 39; Ptr next{}; U flags = 2, family{}; };
struct CommandInfo { U type = 40; Ptr next{}; H pool{}; U level{}, count = 1; };
struct BeginInfo { U type = 42; Ptr next{}; U flags = 1; Ptr inheritance{}; };
struct PassBegin {
    U type = 43; Ptr next{}; H pass{}, framebuffer{}; Rect area{}; U count = 1; const float* clear{};
};
struct SubmitInfo {
    U type = 4; Ptr next{}; U waits{}; const H* wait{}; const U* stage{};
    U count = 1; const D* commands{}; U signals{}; const H* signal{};
};

// Guard the pointer padding and 64-bit handle alignment of the Linux LP64 ABI.
static_assert(sizeof(D) != 8 || sizeof(DynamicState) == 32);
static_assert(sizeof(D) != 8 || sizeof(PipelineInfo) == 144);
static_assert(sizeof(D) != 8 || sizeof(SwapchainInfo) == 104);
static_assert(sizeof(D) != 8 || sizeof(ImageBarrier) == 72);
static_assert(sizeof(D) != 8 || sizeof(Write) == 64);
static_assert(sizeof(D) != 8 || sizeof(SubmitInfo) == 72);

class Library {
    D handle = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL | RTLD_NODELETE);
public:
    Library() { if (!handle) throw std::runtime_error("Vulkan loader unavailable"); }
    Library(const Library&) = delete;
    ~Library() { dlclose(handle); }
    template<class Fn> Fn symbol(const char* name) const {
        auto fn = reinterpret_cast<Fn>(dlsym(handle, name));
        if (!fn) throw std::runtime_error(name);
        return fn;
    }
};

struct Api {
    Library loader;
#define VK_FN(result, name, ...) result (*name)(__VA_ARGS__) = loader.symbol<decltype(name)>("vk" #name)
#define VK_OBJECT(name, info) VK_FN(I, Create##name, D, const info*, Ptr, H*); \
                              VK_FN(void, Destroy##name, D, H, Ptr)
    VK_FN(I, CreateInstance, const InstanceInfo*, Ptr, D*);
    VK_FN(void, DestroyInstance, D, Ptr);
    VK_FN(I, EnumeratePhysicalDevices, D, U*, D*);
    VK_FN(void, GetPhysicalDeviceProperties, D, Properties*);
    VK_FN(void, GetPhysicalDeviceMemoryProperties, D, MemoryProperties*);
    VK_FN(void, GetPhysicalDeviceQueueFamilyProperties, D, U*, Family*);
    VK_FN(I, CreateDevice, D, const DeviceInfo*, Ptr, D*);
    VK_FN(void, DestroyDevice, D, Ptr);
    VK_FN(void, GetDeviceQueue, D, U, U, D*);
    VK_FN(I, DeviceWaitIdle, D);
    VK_FN(I, AllocateMemory, D, const AllocateInfo*, Ptr, H*);
    VK_FN(void, FreeMemory, D, H, Ptr);
    VK_FN(I, MapMemory, D, H, H, H, U, D*);
    VK_FN(void, UnmapMemory, D, H);
    VK_OBJECT(Buffer, BufferInfo);
    VK_OBJECT(Image, ImageInfo);
    VK_OBJECT(ImageView, ViewInfo);
    VK_OBJECT(Sampler, SamplerInfo);
    VK_FN(void, GetBufferMemoryRequirements, D, H, Requirements*);
    VK_FN(void, GetImageMemoryRequirements, D, H, Requirements*);
    VK_FN(I, BindBufferMemory, D, H, H, H);
    VK_FN(I, BindImageMemory, D, H, H, H);
    VK_OBJECT(DescriptorSetLayout, SetLayoutInfo);
    VK_OBJECT(DescriptorPool, DescriptorPoolInfo);
    VK_FN(I, AllocateDescriptorSets, D, const SetInfo*, H*);
    VK_FN(void, UpdateDescriptorSets, D, U, const Write*, U, Ptr);
    VK_OBJECT(PipelineLayout, LayoutInfo);
    VK_OBJECT(RenderPass, RenderPassInfo);
    VK_OBJECT(Framebuffer, FramebufferInfo);
    VK_OBJECT(PipelineCache, CacheInfo);
    VK_OBJECT(ShaderModule, ShaderInfo);
    VK_FN(I, CreateGraphicsPipelines, D, H, U, const PipelineInfo*, Ptr, H*);
    VK_FN(void, DestroyPipeline, D, H, Ptr);
    VK_OBJECT(CommandPool, CommandPoolInfo);
    VK_OBJECT(Fence, SimpleInfo);
    VK_OBJECT(Semaphore, SimpleInfo);
    VK_FN(I, AllocateCommandBuffers, D, const CommandInfo*, D*);
    VK_FN(I, BeginCommandBuffer, D, const BeginInfo*);
    VK_FN(I, EndCommandBuffer, D);
    VK_FN(void, CmdPipelineBarrier, D, U, U, U, U, const MemoryBarrier*, U, Ptr, U, const ImageBarrier*);
    VK_FN(void, CmdCopyBufferToImage, D, H, H, U, U, const BufferImageCopy*);
    VK_FN(void, CmdCopyImageToBuffer, D, H, U, H, U, const BufferImageCopy*);
    VK_FN(void, CmdBeginRenderPass, D, const PassBegin*, U);
    VK_FN(void, CmdEndRenderPass, D);
    VK_FN(void, CmdBindPipeline, D, U, H);
    VK_FN(void, CmdSetViewport, D, U, U, const Viewport*);
    VK_FN(void, CmdSetScissor, D, U, U, const Rect*);
    VK_FN(void, CmdBindDescriptorSets, D, U, H, U, U, const H*, U, const U*);
    VK_FN(void, CmdPushConstants, D, H, U, U, U, Ptr);
    VK_FN(void, CmdDraw, D, U, U, U, U);
    VK_FN(I, QueueSubmit, D, U, const SubmitInfo*, H);
    VK_FN(I, WaitForFences, D, U, const H*, U, H);
    VK_FN(I, ResetFences, D, U, const H*);
#undef VK_OBJECT
#undef VK_FN
};

// Load extension entry points only for a native surface.
struct Wsi {
    I (*CreateWaylandSurfaceKHR)(D, const WaylandInfo*, Ptr, H*){};
    I (*CreateXcbSurfaceKHR)(D, const XcbInfo*, Ptr, H*){};
    void (*DestroySurfaceKHR)(D, H, Ptr){};
    I (*GetPhysicalDeviceSurfaceSupportKHR)(D, U, H, U*){};
    I (*GetPhysicalDeviceSurfaceCapabilitiesKHR)(D, H, Capabilities*){};
    I (*GetPhysicalDeviceSurfaceFormatsKHR)(D, H, U*, Format*){};
    I (*CreateSwapchainKHR)(D, const SwapchainInfo*, Ptr, H*){};
    void (*DestroySwapchainKHR)(D, H, Ptr){};
    I (*GetSwapchainImagesKHR)(D, H, U*, H*){};
    I (*AcquireNextImageKHR)(D, H, H, H, H, U*){};
    I (*QueuePresentKHR)(D, const PresentInfo*){};

    void load(const Library& loader, bool wayland) {
#define VK_LOAD(name) name = loader.symbol<decltype(name)>("vk" #name)
        if (wayland) VK_LOAD(CreateWaylandSurfaceKHR);
        else VK_LOAD(CreateXcbSurfaceKHR);
        VK_LOAD(DestroySurfaceKHR);
        VK_LOAD(GetPhysicalDeviceSurfaceSupportKHR);
        VK_LOAD(GetPhysicalDeviceSurfaceCapabilitiesKHR);
        VK_LOAD(GetPhysicalDeviceSurfaceFormatsKHR);
        VK_LOAD(CreateSwapchainKHR);
        VK_LOAD(DestroySwapchainKHR);
        VK_LOAD(GetSwapchainImagesKHR);
        VK_LOAD(AcquireNextImageKHR);
        VK_LOAD(QueuePresentKHR);
#undef VK_LOAD
    }
};
} // namespace nuski::gpu::vk
