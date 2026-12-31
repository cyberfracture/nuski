// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/gpu/external_vulkan_renderer.h>

#if !defined(_WIN32) && !defined(__APPLE__)
#include <nuski/gpu/gpu_presenter.h>
#include "vk_abi.h"
#include "../shaders/ui_sdf_vert.spv.h"
#include "../shaders/ui_sdf_frag.spv.h"

#include <algorithm>
#include <cstring>
#include <map>
#include <optional>
#include <utility>

namespace nuski::gpu {
namespace {
using namespace vk;

void check(I result) {
    if (result) throw std::runtime_error("External Vulkan resource creation failed");
}

// Keep device dispatch local. Instance-level queries cannot use vkGetDeviceProcAddr.
struct Device {
    D device;
    std::optional<Library> loader;
    MemoryProperties memory{};

    template<class Fn>
    Fn resolve(const ExternalVulkanConfig& config, const char* name) {
        if (!config.getDeviceProcAddr) return loader->symbol<Fn>(name);
        auto fn = config.getDeviceProcAddr(device, name);
        if (!fn) throw std::runtime_error(name);
        return reinterpret_cast<Fn>(fn);
    }

    void queryMemory(const ExternalVulkanConfig& config) {
        if (config.getPhysicalDeviceMemoryProperties)
            config.getPhysicalDeviceMemoryProperties(config.physicalDevice, &memory);
        else
            loader->symbol<decltype(Api::GetPhysicalDeviceMemoryProperties)>(
                "vkGetPhysicalDeviceMemoryProperties")(config.physicalDevice, &memory);
        if (!memory.count || memory.count > 32) throw std::runtime_error("Invalid memory types");
    }

#define NUSKI_DEVICE_FUNCTIONS(F) \
    F(AllocateMemory) F(FreeMemory) F(MapMemory) F(UnmapMemory) \
    F(CreateBuffer) F(DestroyBuffer) F(GetBufferMemoryRequirements) F(BindBufferMemory) \
    F(CreateImage) F(DestroyImage) F(GetImageMemoryRequirements) F(BindImageMemory) \
    F(CreateImageView) F(DestroyImageView) F(CreateSampler) F(DestroySampler) \
    F(CreateDescriptorSetLayout) F(DestroyDescriptorSetLayout) \
    F(CreateDescriptorPool) F(DestroyDescriptorPool) F(AllocateDescriptorSets) F(UpdateDescriptorSets) \
    F(CreatePipelineLayout) F(DestroyPipelineLayout) F(CreateShaderModule) F(DestroyShaderModule) \
    F(CreateGraphicsPipelines) F(DestroyPipeline) F(CmdPipelineBarrier) F(CmdCopyBufferToImage) \
    F(CmdBindDescriptorSets) F(CmdBindPipeline) F(CmdSetViewport) F(CmdSetScissor) \
    F(CmdPushConstants) F(CmdDraw)
#define NUSKI_DECLARE(name) decltype(Api::name) name{};
    NUSKI_DEVICE_FUNCTIONS(NUSKI_DECLARE)
#undef NUSKI_DECLARE

    explicit Device(const ExternalVulkanConfig& config) : device(config.device) {
        if (!config.getDeviceProcAddr || !config.getPhysicalDeviceMemoryProperties) loader.emplace();
#define NUSKI_RESOLVE(name) name = resolve<decltype(name)>(config, "vk" #name);
        NUSKI_DEVICE_FUNCTIONS(NUSKI_RESOLVE)
#undef NUSKI_RESOLVE
#undef NUSKI_DEVICE_FUNCTIONS
        queryMemory(config);
    }

    template<class Fn, class Info>
    H create(Fn fn, const Info& info) const {
        H handle{};
        check(fn(device, &info, nullptr, &handle));
        return handle;
    }

    H allocate(Requirements req, U flags) const {
        for (U i = 0; i < memory.count; ++i) {
            if (!(req.typeBits & (1u << i))) continue;
            if ((memory.types[i].flags & flags) != flags) continue;
            AllocateInfo info;
            info.size = req.size;
            info.index = i;
            return create(AllocateMemory, info);
        }
        throw std::runtime_error("No compatible memory type");
    }
};

struct Buffer {
    Device& dev;
    H handle{}, memory{}, capacity{};
    std::uint8_t* bytes{};

    explicit Buffer(Device& d) : dev(d) {}
    Buffer(const Buffer&) = delete;
    ~Buffer() { reset(); }
    void reset() {
        if (bytes) dev.UnmapMemory(dev.device, memory);
        if (handle) dev.DestroyBuffer(dev.device, handle, nullptr);
        if (memory) dev.FreeMemory(dev.device, memory, nullptr);
        handle = memory = capacity = 0;
        bytes = nullptr;
    }
    void reserve(H size, U usage) {
        if (capacity >= size) return;
        reset();
        BufferInfo desc;
        desc.size = size;
        desc.usage = usage;
        handle = dev.create(dev.CreateBuffer, desc);
        Requirements req{};
        dev.GetBufferMemoryRequirements(dev.device, handle, &req);
        memory = dev.allocate(req, 2 | 4); // HOST_VISIBLE | HOST_COHERENT
        check(dev.BindBufferMemory(dev.device, handle, memory, 0));
        D data{};
        check(dev.MapMemory(dev.device, memory, 0, size, 0, &data));
        bytes = static_cast<std::uint8_t*>(data);
        capacity = size;
    }
    template<class T> void store(const std::vector<T>& items) {
        const auto size = items.size() * sizeof(T);
        reserve(std::max<H>(64, size), 0x20); // STORAGE_BUFFER
        if (size) std::memcpy(bytes, items.data(), size);
    }
};

struct Texture {
    Device& dev;
    H image{}, memory{}, view{};
    Extent extent{};
    U layers{};
    detail::AtlasUploadTracker tracker;
    bool fresh{true};

    explicit Texture(Device& d) : dev(d) {}
    Texture(const Texture&) = delete;
    ~Texture() {
        if (view) dev.DestroyImageView(dev.device, view, nullptr);
        if (image) dev.DestroyImage(dev.device, image, nullptr);
        if (memory) dev.FreeMemory(dev.device, memory, nullptr);
    }
    void init(const detail::AtlasLayout& atlas, U format) {
        extent = {atlas.size, atlas.size};
        ImageInfo info;
        info.layers = layers = atlas.pages;
        info.extent = {extent.width, extent.height, 1};
        info.format = format;
        info.usage = 2 | 4; // TRANSFER_DST | SAMPLED
        image = dev.create(dev.CreateImage, info);
        Requirements req{};
        dev.GetImageMemoryRequirements(dev.device, image, &req);
        memory = dev.allocate(req, 1);
        check(dev.BindImageMemory(dev.device, image, memory, 0));
        ViewInfo desc;
        desc.image = image;
        desc.format = format;
        desc.viewType = 5; // VK_IMAGE_VIEW_TYPE_2D_ARRAY
        desc.range.layers = layers;
        view = dev.create(dev.CreateImageView, desc);
    }
    void transition(D cmd, U before, U after, U src, U dst, U from, U to) const {
        ImageBarrier barrier;
        barrier.image = image;
        barrier.range.layers = layers;
        barrier.before = before;
        barrier.after = after;
        barrier.src = src;
        barrier.dst = dst;
        dev.CmdPipelineBarrier(cmd, from, to, 0, 0, nullptr, 0, nullptr, 1, &barrier);
    }
};

// A slot retains the exact views referenced by its descriptors, even when a
// later frame grows an atlas and replaces the current image.
struct Upload {
    Buffer staging;
    std::shared_ptr<Texture> texture;
    std::vector<BufferImageCopy> copies;
    explicit Upload(Device& d) : staging(d) {}

    void stage(const detail::AtlasLayout& atlas, U format, std::shared_ptr<Texture>& current) {
        if (!current || current->extent.width != atlas.size || current->layers != atlas.pages) {
            auto next = std::make_shared<Texture>(staging.dev);
            next->init(atlas, format);
            current = std::move(next);
        }
        texture = current;
        copies.clear();
        H bytes{};
        for (U page = 0; page < atlas.atlas.pageCount(); ++page) {
            auto rect = texture->tracker.dirtyForPage(atlas, page, texture->fresh);
            if (rect.empty()) continue;
            BufferImageCopy copy;
            copy.offset = bytes;
            copy.baseLayer = page;
            copy.x = rect.x;
            copy.y = rect.y;
            copy.extent = {rect.width, rect.height, 1};
            copies.push_back(copy);
            bytes += (H(rect.width) * rect.height * U(atlas.atlas.format()) + 3) & ~H(3);
        }
        staging.reserve(bytes, 1); // TRANSFER_SRC
        for (const auto& copy : copies) copyRows(atlas, copy);
    }

    void copyRows(const detail::AtlasLayout& atlas, const BufferImageCopy& copy) {
        const U page = copy.baseLayer;
        const gfx::AtlasRect rect{std::uint16_t(copy.x), std::uint16_t(copy.y),
                                  std::uint16_t(copy.extent.width), std::uint16_t(copy.extent.height)};
        auto* dst = staging.bytes + copy.offset;
        const auto* src = atlas.source(page, rect);
        const U width = rect.width * U(atlas.atlas.format());
        for (U row = 0; row < rect.height; ++row)
            std::memcpy(dst + row * width, src + row * atlas.stride(page), width);
    }

    void record(D cmd) {
        if (!texture->fresh && copies.empty()) return;
        if (texture->fresh)
            texture->transition(cmd, undefined, transferDst, 0, writeTransfer, top, transfer);
        else
            texture->transition(cmd, shaderRead, transferDst, readShader, writeTransfer, fragment, transfer);
        if (!copies.empty())
            staging.dev.CmdCopyBufferToImage(cmd, staging.handle, texture->image, transferDst,
                                             U(copies.size()), copies.data());
        texture->transition(cmd, transferDst, shaderRead, writeTransfer, readShader, transfer, fragment);
        texture->fresh = false;
    }
};

struct Slot {
    Buffer prims, clips;
    Upload masks, sprites;
    H set{};
    D command{};
    U count{};
    detail::Push push{};

    explicit Slot(Device& d) : prims(d), clips(d), masks(d), sprites(d) {}
    void bind(Device& dev, H sampler) const {
        const DescriptorBuffer buffers[]{{prims.handle, 0, prims.capacity}, {clips.handle, 0, clips.capacity}};
        const DescriptorImage images[]{{sampler, masks.texture->view, shaderRead},
                                       {sampler, sprites.texture->view, shaderRead}};
        Write writes[4];
        for (U i = 0; i < 4; ++i) {
            writes[i].set = set;
            writes[i].binding = i;
            writes[i].descriptorType = i < 2 ? storageBuffer : combinedSampler;
            if (i < 2) writes[i].buffers = &buffers[i];
            else writes[i].images = &images[i - 2];
        }
        dev.UpdateDescriptorSets(dev.device, 4, writes, 0, nullptr);
    }
};
} // namespace

struct ExternalVulkanRenderer::Impl : Device {
    using Device::Device;
    H setLayout{}, pool{}, layout{}, sampler{}, modules[2]{};
    std::map<U, H> pipelines;
    std::shared_ptr<Texture> masks, sprites;
    std::vector<std::unique_ptr<Slot>> slots;

    ~Impl() {
        for (const auto& entry : pipelines)
            if (entry.second) DestroyPipeline(device, entry.second, nullptr);
        for (H module : modules)
            if (module) DestroyShaderModule(device, module, nullptr);
        if (pool) DestroyDescriptorPool(device, pool, nullptr);
        if (sampler) DestroySampler(device, sampler, nullptr);
        if (layout) DestroyPipelineLayout(device, layout, nullptr);
        if (setLayout) DestroyDescriptorSetLayout(device, setLayout, nullptr);
    }

    H shader(std::span<const U> code) {
        ShaderInfo info;
        info.bytes = code.size_bytes();
        info.code = code.data();
        return create(CreateShaderModule, info);
    }

    void init(U count) {
        const Binding bindings[]{{0, storageBuffer, 1, stages, nullptr},
                                 {1, storageBuffer, 1, stages, nullptr},
                                 {2, combinedSampler, 1, fragmentStage, nullptr},
                                 {3, combinedSampler, 1, fragmentStage, nullptr}};
        SetLayoutInfo desc;
        desc.count = 4;
        desc.bindings = bindings;
        setLayout = create(CreateDescriptorSetLayout, desc);
        const PoolSize sizes[]{{storageBuffer, 2 * count},
                               {combinedSampler, 2 * count}};
        DescriptorPoolInfo poolInfo;
        poolInfo.maxSets = count;
        poolInfo.count = 2;
        poolInfo.sizes = sizes;
        pool = create(CreateDescriptorPool, poolInfo);
        std::vector<H> setLayouts(count, setLayout);
        std::vector<H> sets(count);
        SetInfo alloc;
        alloc.pool = pool;
        alloc.count = count;
        alloc.layouts = setLayouts.data();
        check(AllocateDescriptorSets(device, &alloc, sets.data()));
        for (auto set : sets) {
            slots.push_back(std::make_unique<Slot>(*this));
            slots.back()->set = set;
        }
        PushRange range{stages, 0, sizeof(detail::Push)};
        LayoutInfo pipelineLayout;
        pipelineLayout.layouts = &setLayout;
        pipelineLayout.ranges = &range;
        layout = create(CreatePipelineLayout, pipelineLayout);
        SamplerInfo linear;
        linear.mag = linear.min = 1;
        sampler = create(CreateSampler, linear);
        modules[0] = shader(shaders::kUiSdfVertSpv);
        modules[1] = shader(shaders::kUiSdfFragSpv);
    }

    H pipeline(U format) {
        H& cached = pipelines[format];
        if (cached) return cached;
        Stage shaderStages[2];
        shaderStages[0].stage = vertexStage;
        shaderStages[0].module = modules[0];
        shaderStages[1].stage = fragmentStage;
        shaderStages[1].module = modules[1];
        VertexInput input;
        Assembly assembly;
        Viewports ports;
        Raster raster;
        Multisample samples;
        BlendAttachment over;
        Blend blend;
        blend.attachments = &over;
        const U dynStates[]{dynamicViewport, dynamicScissor};
        DynamicState dynamic;
        dynamic.count = 2;
        dynamic.states = dynStates;
        PipelineInfo desc;
        desc.stages = shaderStages;
        desc.input = &input;
        desc.assembly = &assembly;
        desc.viewport = &ports;
        desc.raster = &raster;
        desc.samples = &samples;
        desc.blend = &blend;
        desc.dynamic = &dynamic;
        desc.layout = layout;
        PipelineRenderingInfo rendering;
        rendering.colorFormats = &format;
        desc.next = &rendering;
        H result{};
        check(CreateGraphicsPipelines(device, 0, 1, &desc, nullptr, &result));
        cached = result;
        return result;
    }

    void prepare(D cmd, Slot& slot, detail::Frame& frame) {
        slot.prims.store(frame.prims);
        slot.clips.store(frame.clips);
        slot.masks.stage(frame.masks, r8, masks);
        slot.sprites.stage(frame.sprites, rgba8, sprites);
        slot.bind(*this, sampler);
        frame.uploaded();
        masks->tracker.markUploaded(frame.masks);
        sprites->tracker.markUploaded(frame.sprites);

        // Finish all fallible allocation and packing before emitting commands.
        constexpr U hostWrite = 0x4000, vertex = 0x8;
        MemoryBarrier barrier;
        barrier.src = hostWrite;
        barrier.dst = readShader | readTransfer;
        CmdPipelineBarrier(cmd, host, vertex | fragment | transfer, 0, 1, &barrier, 0, nullptr, 0, nullptr);
        slot.masks.record(cmd);
        slot.sprites.record(cmd);
        slot.count = U(frame.prims.size());
        slot.push = frame.push(0, 0);
        slot.command = cmd;
    }

    void draw(D cmd, Slot& slot, U format, U width, U height) {
        const Viewport viewport{0, 0, float(width), float(height), 0, 1};
        const Rect scissor{0, 0, {width, height}};
        slot.push.width = viewport.width;
        slot.push.height = viewport.height;
        CmdBindPipeline(cmd, 0, pipeline(format));
        CmdSetViewport(cmd, 0, 1, &viewport);
        CmdSetScissor(cmd, 0, 1, &scissor);
        CmdBindDescriptorSets(cmd, 0, layout, 0, 1, &slot.set, 0, nullptr);
        CmdPushConstants(cmd, layout, stages, 0, sizeof(slot.push), &slot.push);
        CmdDraw(cmd, 6, slot.count, 0, 0);
        slot.command = nullptr;
    }
};

bool ExternalVulkanRenderer::initialize(const ExternalVulkanConfig& config) {
    if (!config.device || !config.physicalDevice || !config.frameSlots || config.frameSlots > UINT32_MAX / 2)
        return false;
    try {
        auto next = std::make_unique<Impl>(config);
        next->init(config.frameSlots);
        impl_ = std::move(next);
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

bool ExternalVulkanRenderer::prepareFrame(void* cmd, U index, const gfx::DrawList& list,
                                          gfx::SkylineAtlas& masks, gfx::SkylineAtlas& sprites) {
    if (!impl_ || index >= impl_->slots.size()) return false;
    auto& slot = *impl_->slots[index];
    slot.command = nullptr;
    if (!cmd || list.prims().size() > UINT32_MAX) return false;
    // Reject unsupported input before changing either GPU upload tracker.
    std::optional<detail::Frame> frame;
    try {
        frame.emplace(list, masks, sprites);
    } catch (const std::exception&) {
        return false;
    }
    try {
        impl_->prepare(cmd, slot, *frame);
        return true;
    } catch (const std::exception&) {
        // Retry from fresh images even if only one upload tracker advanced.
        impl_->masks.reset();
        impl_->sprites.reset();
        return false;
    }
}

bool ExternalVulkanRenderer::recordDraw(void* cmd, U index, U format, U width, U height) {
    if (!impl_ || index >= impl_->slots.size() || !cmd || !format) return false;
    auto& slot = *impl_->slots[index];
    if (cmd != slot.command || !detail::validSize(width, height)) return false;
    try {
        impl_->draw(cmd, slot, format, width, height);
        return true;
    } catch (const std::exception&) {
        return false;
    }
}
#else
namespace nuski::gpu {
struct ExternalVulkanRenderer::Impl {};
bool ExternalVulkanRenderer::initialize(const ExternalVulkanConfig&) { return false; }
bool ExternalVulkanRenderer::prepareFrame(void*, std::uint32_t, const gfx::DrawList&,
                                          gfx::SkylineAtlas&, gfx::SkylineAtlas&) { return false; }
bool ExternalVulkanRenderer::recordDraw(void*, std::uint32_t, std::uint32_t,
                                       std::uint32_t, std::uint32_t) { return false; }
#endif

ExternalVulkanRenderer::ExternalVulkanRenderer() = default;
ExternalVulkanRenderer::~ExternalVulkanRenderer() = default;
bool ExternalVulkanRenderer::valid() const noexcept { return bool(impl_); }

} // namespace nuski::gpu
