#include "nuski/gpu/gpu_presenter.h"
#include "vk_abi.h"
#include "../shaders/ui_sdf_vert.spv.h"
#include "../shaders/ui_sdf_frag.spv.h"

#include <cstring>
#include <utility>

namespace nuski::gpu {
namespace {
using namespace vk;
using window::SurfaceKind;

void check(I result) {
    if (result != 0) throw std::runtime_error("Vulkan error " + std::to_string(result));
}

struct Context {
    Api api;
    Wsi wsi;
    D instance{}, physical{}, device{}, queue{};
    H surface{};
    U family{};
    MemoryProperties memory{};
    GpuInfo info;

    ~Context() {
        if (device) api.DestroyDevice(device, nullptr);
        if (surface) wsi.DestroySurfaceKHR(instance, surface, nullptr);
        if (instance) api.DestroyInstance(instance, nullptr);
    }

    void open(const NativeSurfaceHandle& h) {
        const bool wayland = h.kind == SurfaceKind::Wayland;
        const char* extensions[]{"VK_KHR_surface", wayland ? "VK_KHR_wayland_surface" : "VK_KHR_xcb_surface"};
        ApplicationInfo app;
        InstanceInfo create;
        create.app = &app;
        if (h.kind != SurfaceKind::Headless) {
            wsi.load(api.loader, wayland);
            create.extensions = 2;
            create.names = extensions;
        }
        check(api.CreateInstance(&create, nullptr, &instance));
        if (wayland) {
            WaylandInfo desc;
            desc.display = h.display;
            desc.surface = h.surface;
            check(wsi.CreateWaylandSurfaceKHR(instance, &desc, nullptr, &surface));
        } else if (h.kind == SurfaceKind::Xcb) {
            XcbInfo desc;
            desc.connection = h.display;
            desc.window = h.windowId;
            check(wsi.CreateXcbSurfaceKHR(instance, &desc, nullptr, &surface));
        }
        selectDevice();
    }

    U graphicsFamily(D candidate) const {
        U count{};
        api.GetPhysicalDeviceQueueFamilyProperties(candidate, &count, nullptr);
        std::vector<Family> families(count);
        api.GetPhysicalDeviceQueueFamilyProperties(candidate, &count, families.data());
        for (U i = 0; i < count; ++i) {
            if (!(families[i].flags & 1)) continue;
            if (!surface) return i;
            U supported{};
            check(wsi.GetPhysicalDeviceSurfaceSupportKHR(candidate, i, surface, &supported));
            if (supported) return i;
        }
        return ignored;
    }

    static int rank(const Properties& props) {
        if (props.api < api11 || props.deviceType == cpu) return 0;
        if (props.deviceType == integrated) return 3;
        return props.deviceType == discrete ? 2 : 1;
    }

    void selectDevice() {
        U count{};
        check(api.EnumeratePhysicalDevices(instance, &count, nullptr));
        std::vector<D> candidates(count);
        check(api.EnumeratePhysicalDevices(instance, &count, candidates.data()));
        int best = 0;
        for (D candidate : candidates) {
            Properties props{};
            api.GetPhysicalDeviceProperties(candidate, &props);
            if (rank(props) <= best) continue;
            U index = graphicsFamily(candidate);
            if (index == ignored) continue;
            best = rank(props);
            physical = candidate;
            family = index;
            info = {true, props.name, props.deviceType == integrated};
        }
    }

    void createDevice() {
        float priority = 1;
        QueueInfo q;
        q.family = family;
        q.priorities = &priority;
        const char* extension = "VK_KHR_swapchain";
        DeviceInfo desc;
        desc.queues = &q;
        desc.extensions = surface ? 1 : 0;
        desc.names = &extension;
        check(api.CreateDevice(physical, &desc, nullptr, &device));
        api.GetPhysicalDeviceMemoryProperties(physical, &memory);
        api.GetDeviceQueue(device, family, 0, &queue);
    }

    H allocate(Requirements req, U flags, U preferred = 0) const {
        if (preferred) {
            if (auto h = tryAllocate(req, flags | preferred)) return h;
        }
        if (auto h = tryAllocate(req, flags)) return h;
        throw std::runtime_error("no suitable memory type");
    }

    H tryAllocate(Requirements req, U flags) const {
        for (U i = 0; i < memory.count; ++i) {
            if (!(req.typeBits & (1u << i))) continue;
            if ((memory.types[i].flags & flags) != flags) continue;
            AllocateInfo desc;
            desc.index = i;
            desc.size = req.size;
            H result{};
            check(api.AllocateMemory(device, &desc, nullptr, &result));
            return result;
        }
        return 0;
    }
};

struct Buffer {
    H buffer{}, allocation{}, capacity{};
    std::uint8_t* bytes{};

    void destroy(Context& c) {
        if (bytes) c.api.UnmapMemory(c.device, allocation);
        c.api.DestroyBuffer(c.device, buffer, nullptr);
        c.api.FreeMemory(c.device, allocation, nullptr);
        *this = {};
    }

    void reserve(Context& c, H size, U usage) {
        if (size <= capacity && buffer) return;
        destroy(c);
        BufferInfo desc;
        desc.size = std::max<H>(64, size);
        desc.usage = usage;
        check(c.api.CreateBuffer(c.device, &desc, nullptr, &buffer));
        Requirements req{};
        c.api.GetBufferMemoryRequirements(c.device, buffer, &req);
        const U prefer = (usage == 2) ? 8u : 0u; // HOST_CACHED for readback buffers
        allocation = c.allocate(req, 2 | 4, prefer); // HOST_VISIBLE | HOST_COHERENT
        check(c.api.BindBufferMemory(c.device, buffer, allocation, 0));
        D data{};
        check(c.api.MapMemory(c.device, allocation, 0, desc.size, 0, &data));
        bytes = static_cast<std::uint8_t*>(data);
        capacity = desc.size;
    }

    template<class T> void store(Context& c, const std::vector<T>& items) {
        H size = items.size() * sizeof(T);
        reserve(c, size, 0x20); // STORAGE_BUFFER
        if (size) std::memcpy(bytes, items.data(), size);
    }
};

struct Image {
    H image{}, allocation{}, view{};
    Extent extent{};

    void destroy(Context& c) {
        c.api.DestroyImageView(c.device, view, nullptr);
        c.api.DestroyImage(c.device, image, nullptr);
        c.api.FreeMemory(c.device, allocation, nullptr);
        *this = {};
    }

    static H makeView(Context& c, H target, U format) {
        ViewInfo desc;
        desc.image = target;
        desc.format = format;
        H result{};
        check(c.api.CreateImageView(c.device, &desc, nullptr, &result));
        return result;
    }

    void create(Context& c, Extent size, U format, U usage) {
        ImageInfo desc;
        desc.extent = {size.width, size.height, 1};
        desc.format = format;
        desc.usage = usage;
        check(c.api.CreateImage(c.device, &desc, nullptr, &image));
        Requirements req{};
        c.api.GetImageMemoryRequirements(c.device, image, &req);
        allocation = c.allocate(req, 1); // DEVICE_LOCAL
        check(c.api.BindImageMemory(c.device, image, allocation, 0));
        view = makeView(c, image, format);
        extent = size;
    }

    void transition(Context& c, D cmd, U before, U after, U src, U dst, U from, U to) const {
        ImageBarrier barrier;
        barrier.image = image;
        barrier.before = before;
        barrier.after = after;
        barrier.src = src;
        barrier.dst = dst;
        c.api.CmdPipelineBarrier(cmd, from, to, 0, 0, nullptr, 0, nullptr, 1, &barrier);
    }
};

struct Texture {
    Image image;
    Buffer staging;
    const gfx::SkylineAtlas* owner{};
    std::vector<H> epochs;

    void destroy(Context& c) {
        image.destroy(c);
        staging.destroy(c);
    }

    static void copyRows(const detail::AtlasLayout& layout, U page, gfx::AtlasRect rect,
                         std::uint8_t* out) {
        const auto* src = layout.source(page, rect);
        U width = rect.width * U(layout.atlas.format());
        for (U row = 0; row < rect.height; ++row)
            std::memcpy(out + row * width, src + row * layout.stride(page), width);
    }

    std::vector<BufferImageCopy> stage(Context& c, const detail::AtlasLayout& layout, bool fresh) {
        std::vector<BufferImageCopy> copies;
        H bytes = 0;
        epochs.resize(layout.pages);
        for (U i = 0; i < layout.atlas.pageCount(); ++i) {
            H epoch = layout.atlas.pageEpoch(i);
            auto r = layout.dirty(i, fresh || owner != &layout.atlas || epochs[i] != epoch);
            epochs[i] = epoch;
            if (r.empty()) continue;
            BufferImageCopy copy;
            copy.offset = bytes;
            copy.x = r.x;
            copy.y = I(i * layout.size + r.y);
            copy.extent = {r.width, r.height, 1};
            copies.push_back(copy);
            bytes += (H(r.width) * r.height * U(layout.atlas.format()) + 3) & ~H(3);
        }
        owner = &layout.atlas;
        if (bytes) staging.reserve(c, bytes, 1);
        for (auto& copy : copies) {
            gfx::AtlasRect r{std::uint16_t(copy.x), std::uint16_t(copy.y % layout.size),
                             std::uint16_t(copy.extent.width), std::uint16_t(copy.extent.height)};
            copyRows(layout, copy.y / layout.size, r, staging.bytes + copy.offset);
        }
        return copies;
    }

    void upload(Context& c, D cmd, const detail::AtlasLayout& layout, U format) {
        bool fresh = image.extent.width != layout.size || image.extent.height != layout.height();
        if (fresh) {
            image.destroy(c);
            image.create(c, {layout.size, layout.height()}, format, 2 | 4); // TRANSFER_DST | SAMPLED
        }
        auto copies = stage(c, layout, fresh);
        if (!fresh && copies.empty()) return;
        image.transition(c, cmd, fresh ? undefined : shaderRead, transferDst,
                         fresh ? 0 : readShader, writeTransfer, fresh ? top : fragment, transfer);
        if (!copies.empty())
            c.api.CmdCopyBufferToImage(cmd, staging.buffer, image.image, transferDst,
                                      U(copies.size()), copies.data());
        image.transition(c, cmd, transferDst, shaderRead, writeTransfer, readShader, transfer, fragment);
    }
};

struct Target {
    H view{}, framebuffer{}, rendered{};
};

struct VulkanPresenter final : Presenter, Context {
    H pool{}, fence{}, acquired{}, chain{}, pass{}, pipeline{}, cache{};
    H setLayout{}, descriptorPool{}, set{}, layout{}, samplers[2]{}, modules[2]{};
    D cmd{};
    Buffer prims, clips, pixels;
    Texture masks, sprites;
    Image color;
    Extent extent{}, requested{};
    U format = rgba8;
    std::vector<Target> targets;
    bool recreate{}, readable{}, failed{};

    std::string_view backendName() const noexcept override { return "Vulkan"; }
    bool isGpu() const noexcept override { return true; }

    ~VulkanPresenter() override {
        if (!device) return;
        api.DeviceWaitIdle(device);
        destroyTargets();
        api.DestroyCommandPool(device, pool, nullptr);
        api.DestroyFence(device, fence, nullptr);
        api.DestroySemaphore(device, acquired, nullptr);
        api.DestroyDescriptorPool(device, descriptorPool, nullptr);
        api.DestroyPipelineLayout(device, layout, nullptr);
        api.DestroyDescriptorSetLayout(device, setLayout, nullptr);
        api.DestroyPipelineCache(device, cache, nullptr);
        for (H module : modules) api.DestroyShaderModule(device, module, nullptr);
        for (H sampler : samplers) api.DestroySampler(device, sampler, nullptr);
        masks.destroy(*this);
        sprites.destroy(*this);
        prims.destroy(*this);
        clips.destroy(*this);
    }

    void destroyTargets() {
        for (auto& t : targets) {
            api.DestroyFramebuffer(device, t.framebuffer, nullptr);
            api.DestroySemaphore(device, t.rendered, nullptr);
            if (surface) api.DestroyImageView(device, t.view, nullptr);
        }
        targets.clear();
        if (chain) wsi.DestroySwapchainKHR(device, std::exchange(chain, 0), nullptr);
        color.destroy(*this);
        pixels.destroy(*this);
        api.DestroyPipeline(device, std::exchange(pipeline, 0), nullptr);
        api.DestroyRenderPass(device, std::exchange(pass, 0), nullptr);
        readable = false;
    }

    void createBindings() {
        const Binding bindings[]{{0, storageBuffer, 1, stages, nullptr},
                                 {1, storageBuffer, 1, fragmentStage, nullptr},
                                 {2, combinedSampler, 1, fragmentStage, nullptr},
                                 {3, combinedSampler, 1, fragmentStage, nullptr}};
        SetLayoutInfo desc;
        desc.count = 4;
        desc.bindings = bindings;
        check(api.CreateDescriptorSetLayout(device, &desc, nullptr, &setLayout));
        const PoolSize sizes[]{{storageBuffer, 2}, {combinedSampler, 2}};
        DescriptorPoolInfo poolInfo;
        poolInfo.count = 2;
        poolInfo.sizes = sizes;
        check(api.CreateDescriptorPool(device, &poolInfo, nullptr, &descriptorPool));
        SetInfo alloc;
        alloc.pool = descriptorPool;
        alloc.layouts = &setLayout;
        check(api.AllocateDescriptorSets(device, &alloc, &set));
        PushRange range{stages, 0, sizeof(detail::Push)};
        LayoutInfo pipelineLayout;
        pipelineLayout.layouts = &setLayout;
        pipelineLayout.ranges = &range;
        check(api.CreatePipelineLayout(device, &pipelineLayout, nullptr, &layout));
    }

    void updateBindings(const detail::Frame& frame) {
        DescriptorBuffer buffers[]{{prims.buffer, 0, prims.capacity}, {clips.buffer, 0, clips.capacity}};
        DescriptorImage images[]{{samplers[frame.masks.linear], masks.image.view, shaderRead},
                                 {samplers[frame.sprites.linear], sprites.image.view, shaderRead}};
        Write writes[4];
        for (U i = 0; i < 4; ++i) {
            writes[i].set = set;
            writes[i].binding = i;
            writes[i].descriptorType = i < 2 ? storageBuffer : combinedSampler;
            if (i < 2) writes[i].buffers = &buffers[i];
            else writes[i].images = &images[i - 2];
        }
        api.UpdateDescriptorSets(device, 4, writes, 0, nullptr);
    }

    H semaphore() {
        SimpleInfo desc{9};
        H handle{};
        check(api.CreateSemaphore(device, &desc, nullptr, &handle));
        return handle;
    }

    void init() {
        createDevice();
        createBindings();
        CommandPoolInfo desc;
        desc.family = family;
        check(api.CreateCommandPool(device, &desc, nullptr, &pool));
        CommandInfo alloc;
        alloc.pool = pool;
        check(api.AllocateCommandBuffers(device, &alloc, &cmd));
        SimpleInfo sync{8};
        check(api.CreateFence(device, &sync, nullptr, &fence));
        if (surface) acquired = semaphore();
        CacheInfo empty;
        check(api.CreatePipelineCache(device, &empty, nullptr, &cache));
        for (U i = 0; i < 2; ++i) {
            SamplerInfo sampler;
            sampler.mag = sampler.min = i;
            check(api.CreateSampler(device, &sampler, nullptr, &samplers[i]));
        }
        modules[0] = shader(shaders::kUiSdfVertSpv);
        modules[1] = shader(shaders::kUiSdfFragSpv);
    }

    H shader(std::span<const U> code) {
        ShaderInfo desc;
        desc.bytes = code.size_bytes();
        desc.code = code.data();
        H module{};
        check(api.CreateShaderModule(device, &desc, nullptr, &module));
        return module;
    }

    void renderPass() {
        Attachment attachment;
        attachment.format = format;
        attachment.finalLayout = surface ? presentSrc : colorAttachment;
        Reference ref{0, colorAttachment};
        Subpass subpass;
        subpass.colors = &ref;
        RenderPassInfo desc;
        desc.attachments = &attachment;
        desc.subpasses = &subpass;
        check(api.CreateRenderPass(device, &desc, nullptr, &pass));
    }

    void createPipeline() {
        Stage shaderStages[2];
        shaderStages[0].stage = vertexStage;
        shaderStages[0].module = modules[0];
        shaderStages[1].stage = fragmentStage;
        shaderStages[1].module = modules[1];
        VertexInput input;
        Assembly assembly;
        Viewport port{0, 0, float(extent.width), float(extent.height), 0, 1};
        Rect scissor{0, 0, extent};
        Viewports ports;
        ports.ports = &port;
        ports.scissors = &scissor;
        Raster raster;
        Multisample samples;
        BlendAttachment over;
        Blend blend;
        blend.attachments = &over;
        PipelineInfo desc;
        desc.stages = shaderStages;
        desc.input = &input;
        desc.assembly = &assembly;
        desc.viewport = &ports;
        desc.raster = &raster;
        desc.samples = &samples;
        desc.blend = &blend;
        desc.layout = layout;
        desc.pass = pass;
        check(api.CreateGraphicsPipelines(device, cache, 1, &desc, nullptr, &pipeline));
    }

    Format chooseFormat() {
        U count{};
        check(wsi.GetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &count, nullptr));
        std::vector<Format> formats(count);
        check(wsi.GetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &count, formats.data()));
        for (auto f : formats) {
            if (f.format == 0) return {bgra8, f.space};
            if (f.format == bgra8 || f.format == rgba8) return f;
        }
        throw std::runtime_error("no UNORM presentation format");
    }

    void swapchain() {
        Capabilities caps{};
        check(wsi.GetPhysicalDeviceSurfaceCapabilitiesKHR(physical, surface, &caps));
        extent = caps.current;
        if (extent.width == ignored) {
            extent.width = std::clamp(requested.width, caps.min.width, caps.max.width);
            extent.height = std::clamp(requested.height, caps.min.height, caps.max.height);
        }
        if (!detail::validSize(extent.width, extent.height)) throw std::runtime_error("invalid extent");
        auto selected = chooseFormat();
        SwapchainInfo desc;
        desc.surface = surface;
        desc.format = format = selected.format;
        desc.space = selected.space;
        desc.extent = extent;
        desc.count = caps.minImages + 1;
        if (caps.maxImages) desc.count = std::min(desc.count, caps.maxImages);
        desc.transform = caps.currentTransform;
        desc.alpha = caps.composite & -caps.composite;
        check(wsi.CreateSwapchainKHR(device, &desc, nullptr, &chain));
        U count{};
        check(wsi.GetSwapchainImagesKHR(device, chain, &count, nullptr));
        std::vector<H> images(count);
        check(wsi.GetSwapchainImagesKHR(device, chain, &count, images.data()));
        targets.resize(count);
        for (U i = 0; i < count; ++i) {
            targets[i].view = Image::makeView(*this, images[i], format);
            // Reacquiring this specific image orders reuse after presentation's wait.
            targets[i].rendered = semaphore();
        }
    }

    void rebuild() {
        check(api.DeviceWaitIdle(device));
        destroyTargets();
        if (surface) swapchain();
        else {
            extent = requested;
            color.create(*this, extent, rgba8, 16 | 1); // COLOR_ATTACHMENT | TRANSFER_SRC
            pixels.reserve(*this, H(extent.width) * extent.height * 4, 2);
            targets.push_back({color.view});
        }
        renderPass();
        createPipeline();
        for (auto& t : targets) {
            FramebufferInfo desc;
            desc.pass = pass;
            desc.views = &t.view;
            desc.width = extent.width;
            desc.height = extent.height;
            check(api.CreateFramebuffer(device, &desc, nullptr, &t.framebuffer));
        }
        recreate = false;
    }

    bool resize(U w, U h, float) override {
        if (!detail::validSize(w, h) || failed) return false;
        if (!recreate && requested.width == w && requested.height == h) return true;
        requested = {w, h};
        try {
            rebuild();
            return true;
        } catch (const std::exception&) {
            failed = true;
            return false;
        }
    }

    U acquire() {
        if (!surface) return 0;
        if (recreate) rebuild();
        U index{};
        I result = wsi.AcquireNextImageKHR(device, chain, ~H(0), acquired, 0, &index);
        if (result == outOfDate) {
            rebuild();
            result = wsi.AcquireNextImageKHR(device, chain, ~H(0), acquired, 0, &index);
        }
        recreate = result == suboptimal;
        if (!recreate) check(result);
        return index;
    }

    void copyPixels() {
        color.transition(*this, cmd, colorAttachment, transferSrc, writeColor, readTransfer,
                         colorOutput, transfer);
        BufferImageCopy copy;
        copy.extent = {extent.width, extent.height, 1};
        api.CmdCopyImageToBuffer(cmd, color.image, transferSrc, pixels.buffer, 1, &copy);
        MemoryBarrier barrier;
        barrier.src = writeTransfer;
        barrier.dst = readHost;
        api.CmdPipelineBarrier(cmd, transfer, host, 0, 1, &barrier, 0, nullptr, 0, nullptr);
    }

    void record(const detail::Frame& frame, U index, gfx::Rgba8 clear) {
        prims.store(*this, frame.prims);
        clips.store(*this, frame.clips);
        BeginInfo begin;
        check(api.BeginCommandBuffer(cmd, &begin));
        masks.upload(*this, cmd, frame.masks, r8);
        sprites.upload(*this, cmd, frame.sprites, rgba8);
        updateBindings(frame);
        const auto c = clear.premultiply();
        float values[]{c.r / 255.f, c.g / 255.f, c.b / 255.f, c.a / 255.f};
        PassBegin draw;
        draw.pass = pass;
        draw.framebuffer = targets[index].framebuffer;
        draw.area.extent = extent;
        draw.clear = values;
        api.CmdBeginRenderPass(cmd, &draw, 0);
        api.CmdBindPipeline(cmd, 0, pipeline);
        api.CmdBindDescriptorSets(cmd, 0, layout, 0, 1, &set, 0, nullptr);
        auto push = frame.push(extent.width, extent.height);
        api.CmdPushConstants(cmd, layout, stages, 0, sizeof(push), &push);
        api.CmdDraw(cmd, 6, U(frame.prims.size()), 0, 0);
        api.CmdEndRenderPass(cmd);
        if (!surface) copyPixels();
        check(api.EndCommandBuffer(cmd));
    }

    void submit(U index) {
        SubmitInfo submit;
        submit.commands = &cmd;
        if (surface) {
            submit.waits = submit.signals = 1;
            submit.wait = &acquired;
            submit.stage = &colorOutput;
            submit.signal = &targets[index].rendered;
        }
        check(api.ResetFences(device, 1, &fence));
        check(api.QueueSubmit(queue, 1, &submit, fence));
        check(api.WaitForFences(device, 1, &fence, 1, ~H(0)));
    }

    bool display(U index) {
        PresentInfo desc;
        desc.wait = &targets[index].rendered;
        desc.chains = &chain;
        desc.indices = &index;
        I result = wsi.QueuePresentKHR(queue, &desc);
        if (result == suboptimal || result == outOfDate) recreate = true;
        else check(result);
        return result != outOfDate;
    }

    PresentResult present(const gfx::DrawList& list, gfx::SkylineAtlas& m, gfx::SkylineAtlas& s,
                          gfx::Rgba8 clear) override {
        if (failed || targets.empty()) return {};
        try {
            detail::Frame frame(list, m, s);
            U index = acquire();
            record(frame, index, clear);
            submit(index);
            frame.uploaded();
            if (surface) {
                if (!display(index)) {
                    index = acquire();
                    record(frame, index, clear);
                    submit(index);
                    if (!display(index)) return {};
                }
                return {true, true, 0};
            }
            readable = true;
            auto bytes = std::size_t(extent.width) * extent.height * 4;
            return {true, true, detail::digest({pixels.bytes, bytes})};
        } catch (const std::exception&) {
            failed = true;
            return {};
        }
    }

    bool readbackRgba(std::vector<std::uint8_t>& out, U& w, U& h) const override {
        if (!readable || failed) return false;
        w = extent.width;
        h = extent.height;
        out.assign(pixels.bytes, pixels.bytes + std::size_t(w) * h * 4);
        return true;
    }
};

bool validSurface(const NativeSurfaceHandle& h) {
    if (!h.display) return false;
    if (h.kind == SurfaceKind::Wayland) return h.surface;
    return h.kind == SurfaceKind::Xcb && h.windowId;
}
} // namespace

GpuInfo queryGpuInfo() {
    try {
        Context context;
        context.open({});
        return context.info;
    } catch (const std::exception&) {
        return {};
    }
}

std::unique_ptr<Presenter> createGpuPresenter(const NativeSurfaceHandle& h, bool offscreen) {
    if (!offscreen && !validSurface(h)) return {};
    try {
        auto presenter = std::make_unique<VulkanPresenter>();
        presenter->open(offscreen ? NativeSurfaceHandle{} : h);
        if (!presenter->info.available) return {};
        presenter->init();
        if (h.widthPx && h.heightPx && !presenter->resize(h.widthPx, h.heightPx, h.scale)) return {};
        return presenter;
    } catch (const std::exception&) {
        return {};
    }
}
} // namespace nuski::gpu
