// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/gpu/external_vulkan_renderer.h>
#include <nuski/gfx/atlas.h>
#include <nuski/gfx/draw_list.h>

#include <cstdio>
#include <map>
#include <cstdlib>
#include <string_view>
#include <type_traits>
#include <vector>

#if !defined(_WIN32) && !defined(__APPLE__)
#include "../src/gpu/vk_abi.h"
#endif

namespace {
using namespace nuski;

void check(bool ok, int line) {
    if (ok) return;
    std::fprintf(stderr, "External renderer check failed on line %d\n", line);
    std::abort();
}
#define CHECK(expr) check((expr), __LINE__)

void invalidInputs() {
    static_assert(!std::is_copy_constructible_v<gpu::ExternalVulkanRenderer>);
    gpu::ExternalVulkanRenderer renderer;
    gfx::SkylineAtlas masks(gfx::AtlasFormat::R8), sprites(gfx::AtlasFormat::RGBA8);
    CHECK(!renderer.valid());
    CHECK(!renderer.initialize({}));
    CHECK(!renderer.prepareFrame(nullptr, 0, {}, masks, sprites));
    CHECK(!renderer.recordDraw(nullptr, 0, 37, 640, 480));
}

#if !defined(_WIN32) && !defined(__APPLE__)
using namespace gpu::vk;
using Proc = gpu::ExternalVulkanConfig::Proc;

struct Trace {
    H next{};
    U live{}, draws{}, pipelines{}, copies{}, barriers{};
    U lastWidth{}, lastLayer{}, format{}, instances{};
    bool rendering{};
    std::map<H, U> imageLayers;
    std::map<H, std::vector<std::uint8_t>> bytes;
} trace;

template<class Info>
I create(D, const Info* info, Ptr, H* out) {
    *out = ++trace.next;
    if constexpr (std::is_same_v<Info, ImageInfo>) {
        CHECK(info->extent.width == info->extent.height && info->layers > 0);
        trace.imageLayers[*out] = info->layers;
    }
    if constexpr (std::is_same_v<Info, ViewInfo>) {
        CHECK(info->viewType == 5 && info->range.baseLayer == 0);
        CHECK(info->range.layers == trace.imageLayers.at(info->image));
    }
    ++trace.live;
    return 0;
}
void destroy(D, H handle, Ptr) {
    CHECK(handle && trace.live);
    trace.bytes.erase(handle);
    trace.imageLayers.erase(handle);
    --trace.live;
}
void requirements(D, H, Requirements* out) { *out = {1, 1, 1}; }
I bind(D, H, H, H) { return 0; }
I mapMemory(D, H memory, H, H size, U, D* out) {
    auto& bytes = trace.bytes[memory];
    bytes.resize(size);
    *out = bytes.data();
    return 0;
}
I allocateSets(D, const SetInfo* info, H* out) {
    for (U i = 0; i < info->count; ++i) out[i] = ++trace.next;
    return 0;
}
I pipeline(D device, H, U, const PipelineInfo* info, Ptr, H* out) {
    const auto* rendering = static_cast<const PipelineRenderingInfo*>(info->next);
    CHECK(rendering && rendering->type == 1000044002 && !info->pass);
    CHECK(rendering->colorCount == 1);
    const auto& blend = *info->blend->attachments;
    CHECK(blend.enable && blend.src == 1 && blend.dst == 7);
    CHECK(blend.srcAlpha == 1 && blend.dstAlpha == 7);
    trace.format = *rendering->colorFormats;
    ++trace.pipelines;
    return create(device, info, nullptr, out);
}
void barrier(D, U, U, U, U, const MemoryBarrier*, U, Ptr, U count, const ImageBarrier* images) {
    CHECK(!trace.rendering);
    for (U i = 0; i < count; ++i)
        CHECK(images[i].range.layers == trace.imageLayers.at(images[i].image));
    ++trace.barriers;
}
void copy(D, H, H image, U layout, U count, const BufferImageCopy* copies) {
    CHECK(!trace.rendering && layout == transferDst && count > 0);
    for (U i = 0; i < count; ++i) {
        CHECK(copies[i].layers == 1 && copies[i].baseLayer < trace.imageLayers.at(image));
        trace.lastLayer = copies[i].baseLayer;
        trace.lastWidth = copies[i].extent.width;
        ++trace.copies;
    }
}
void draw(D, U vertices, U instances, U first, U base) {
    CHECK(trace.rendering && vertices == 6);
    CHECK(first == 0 && base == 0);
    trace.instances = instances;
    ++trace.draws;
}

Proc dispatch(D, const char* name) {
    struct Entry { std::string_view name; Proc fn; };
#define FN(n, f) {"vk" #n, reinterpret_cast<Proc>(static_cast<decltype(Api::n)>(f))}
#define OBJECT(n, info) FN(Create##n, create<info>), FN(Destroy##n, destroy)
    static const Entry table[]{
        OBJECT(Buffer, BufferInfo), OBJECT(Image, ImageInfo), OBJECT(ImageView, ViewInfo),
        OBJECT(Sampler, SamplerInfo), OBJECT(DescriptorSetLayout, SetLayoutInfo),
        OBJECT(DescriptorPool, DescriptorPoolInfo), OBJECT(PipelineLayout, LayoutInfo),
        OBJECT(ShaderModule, ShaderInfo), FN(AllocateMemory, create<AllocateInfo>),
        FN(FreeMemory, destroy), FN(MapMemory, mapMemory), FN(UnmapMemory, [](D, H) {}),
        FN(GetBufferMemoryRequirements, requirements), FN(GetImageMemoryRequirements, requirements),
        FN(BindBufferMemory, bind), FN(BindImageMemory, bind), FN(AllocateDescriptorSets, allocateSets),
        FN(UpdateDescriptorSets, [](D, U, const Write*, U, Ptr) {}),
        FN(CreateGraphicsPipelines, pipeline), FN(DestroyPipeline, destroy),
        FN(CmdPipelineBarrier, barrier), FN(CmdCopyBufferToImage, copy),
        FN(CmdBindPipeline, [](D, U, H) {}), FN(CmdSetViewport, [](D, U, U, const Viewport*) {}),
        FN(CmdSetScissor, [](D, U, U, const Rect*) {}),
        FN(CmdBindDescriptorSets, [](D, U, H, U, U, const H*, U, const U*) {}),
        FN(CmdPushConstants, [](D, H, U, U, U, Ptr) {}), FN(CmdDraw, draw),
    };
#undef OBJECT
#undef FN
    for (auto entry : table) if (entry.name == name) return entry.fn;
    return nullptr;
}

void record(gpu::ExternalVulkanRenderer& renderer, U slot, U format, U instances = 1) {
    const auto before = trace.draws;
    trace.rendering = true;
    CHECK(!renderer.recordDraw(&trace, slot, format, 0, 480));
    CHECK(!renderer.recordDraw(&renderer, slot, format, 640, 480));
    CHECK(renderer.recordDraw(&trace, slot, format, 640, 480));
    CHECK(!renderer.recordDraw(&trace, slot, format, 640, 480));
    CHECK(trace.draws == before + 1 && trace.instances == instances);
    trace.rendering = false;
}

void unsupportedFrame(gpu::ExternalVulkanRenderer& renderer, gfx::SkylineAtlas& masks,
                      gfx::SkylineAtlas& sprites) {
    CHECK(sprites.allocate(2, 2).has_value());
    gfx::DrawList empty;
    CHECK(renderer.prepareFrame(&trace, 0, empty, masks, sprites));
    record(renderer, 0, rgba8, 0);
    const auto copies = trace.copies;
    const auto barriers = trace.barriers;

    gfx::DrawList invalid;
    gfx::DrawPrim glyph{0, 0, 10, 10};
    glyph.kind = static_cast<std::uint8_t>(gfx::PrimKind::GlyphMask);
    glyph.atlas_page = 1; // Only page zero exists.
    invalid.append(glyph);
    CHECK(!renderer.prepareFrame(&trace, 0, invalid, masks, sprites));
    CHECK(!renderer.recordDraw(&trace, 0, rgba8, 640, 480));
    CHECK(trace.barriers == barriers);

    // Both images must still be resident, even when switching slots.
    gfx::DrawList valid;
    glyph.atlas_page = 0;
    valid.append(glyph);
    CHECK(renderer.prepareFrame(&trace, 1, valid, masks, sprites));
    CHECK(trace.copies == copies);
    record(renderer, 1, rgba8);
}

void layeredAtlas(gpu::ExternalVulkanRenderer& renderer) {
    gfx::SkylineAtlas masks(gfx::AtlasFormat::R8), sprites(gfx::AtlasFormat::RGBA8);
    CHECK(masks.allocate(1100, 1100).has_value());
    auto second = masks.allocate(1100, 1100).value();
    CHECK(second.page == 1);
    gfx::DrawList list;
    gfx::DrawPrim glyph{0, 0, 10, 10};
    glyph.kind = static_cast<std::uint8_t>(gfx::PrimKind::GlyphMask);
    glyph.atlas_page = second.page;
    list.append(glyph);
    const auto copies = trace.copies;
    CHECK(renderer.prepareFrame(&trace, 1, list, masks, sprites));
    CHECK(trace.copies == copies + 2 && trace.lastLayer == 1);
    record(renderer, 1, rgba8);
    CHECK(masks.write(second, std::vector<std::uint8_t>(1100 * 1100, 42)));
    CHECK(renderer.prepareFrame(&trace, 0, list, masks, sprites));
    CHECK(trace.copies == copies + 3 && trace.lastLayer == 1);
    record(renderer, 0, rgba8);
}

void borrowedDevice() {
    gpu::ExternalVulkanRenderer renderer;
    gpu::ExternalVulkanConfig config;
    config.device = config.physicalDevice = &trace;
    config.getPhysicalDeviceMemoryProperties = [](void*, void* output) {
        auto& memory = *static_cast<MemoryProperties*>(output);
        memory.count = 1;
        memory.types[0].flags = 7;
    };
    config.getDeviceProcAddr = [](D, const char*) -> Proc { return nullptr; };
    CHECK(!renderer.initialize(config));
    config.getDeviceProcAddr = dispatch;
    config.frameSlots = 0;
    CHECK(!renderer.initialize(config));
    CHECK(!renderer.valid() && trace.live == 0);
    config.frameSlots = 2;
    CHECK(renderer.initialize(config));
    gfx::DrawList list;
    list.append({0, 0, 10, 10});
    gfx::SkylineAtlas masks(gfx::AtlasFormat::R8), sprites(gfx::AtlasFormat::RGBA8);
    auto region = masks.allocate(2, 1);
    CHECK(region.has_value());
    CHECK(!renderer.prepareFrame(&trace, 2, list, masks, sprites));
    CHECK(!renderer.recordDraw(&trace, 0, rgba8, 640, 480));
    CHECK(renderer.prepareFrame(&trace, 0, list, masks, sprites));
    CHECK(trace.copies == 1 && trace.barriers >= 3);
    record(renderer, 0, rgba8);
    CHECK(trace.format == rgba8);
    const std::uint8_t pixels[]{42, 16};
    CHECK(masks.write(*region, pixels));
    const auto dirty = masks.dirtyRect(region->page);
    CHECK(renderer.prepareFrame(&trace, 1, list, masks, sprites));
    CHECK(trace.copies == 2 && trace.lastWidth == dirty.width);
    record(renderer, 1, rgba8);
    CHECK(trace.pipelines == 1);
    CHECK(renderer.prepareFrame(&trace, 0, list, masks, sprites));
    CHECK(trace.copies == 2);
    record(renderer, 0, bgra8);
    CHECK(trace.pipelines == 2 && trace.draws == 3 && trace.format == bgra8);
    unsupportedFrame(renderer, masks, sprites);
    layeredAtlas(renderer);
}
#endif
} // namespace

int main() {
    invalidInputs();
#if !defined(_WIN32) && !defined(__APPLE__)
    borrowedDevice();
    CHECK(trace.live == 0 && trace.imageLayers.empty());
#endif
}
