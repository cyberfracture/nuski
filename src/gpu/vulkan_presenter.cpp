// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "nuski/gpu/gpu_presenter.h"
#include "submission.h"
#include "nuski/core/fs.h"
#include "nuski/gfx/sdf_common.h"
#include "vk_abi.h"
#include "../shaders/ui_sdf_vert.spv.h"
#include "../shaders/ui_sdf_frag.spv.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <limits>
#include <optional>
#include <utility>

namespace nuski::gpu {

#ifdef NUSKI_VULKAN_PARITY_TEST
static thread_local bool allowCpuIcd{};
static thread_local std::size_t reloadedCacheBytes{};
void detail::allowCpuIcdForParity() { allowCpuIcd = true; }
std::size_t detail::pipelineCacheBytesForParity() { return reloadedCacheBytes; }
#endif

namespace {
using namespace vk;
using window::SurfaceKind;

constexpr I vkNotReady = 1;
constexpr I vkTimeout = 2;
constexpr I vkIncomplete = 5;
constexpr H kAcquireTimeoutNs = 100'000'000ULL;

void check(I result) {
    if (result != 0) throw std::runtime_error("Vulkan error " + std::to_string(result));
}

template <class T, class Fn>
std::vector<T> enumerateVk(Fn&& fn) {
    std::vector<T> out;
    for (int attempt = 0; attempt < 8; ++attempt) {
        U count{};
        check(fn(&count, nullptr));
        out.resize(count);
        if (count == 0) return out;
        const I rc = fn(&count, out.data());
        if (rc == 0) {
            out.resize(count);
            return out;
        }
        if (rc != vkIncomplete) check(rc);
    }
    throw std::runtime_error("Vulkan enumeration incomplete");
}

U chooseCompositeAlpha(U supported) {
    for (U bit : {1u, 2u, 8u, 4u}) {
        if (supported & bit) return bit;
    }
    return 1u;
}

std::optional<Format> pickUnormFormat(std::span<const Format> formats, bool requireSrgb) {
    for (auto f : formats) {
        if (requireSrgb && f.space != 0) continue;
        if (f.format == 0) return Format{bgra8, f.space};
        if (f.format == bgra8 || f.format == rgba8) return f;
    }
    return std::nullopt;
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

    int rank(const Properties& props) const {
        if (props.api < api11) return 0;
#ifdef NUSKI_VULKAN_PARITY_TEST
        if (props.deviceType == cpu && !surface && allowCpuIcd) return 1;
#endif
        if (props.deviceType == cpu) return 0;
        if (props.deviceType == integrated) return 3;
        return props.deviceType == discrete ? 2 : 1;
    }

    void selectDevice() {
        auto candidates = enumerateVk<D>([&](U* n, D* out) {
            return api.EnumeratePhysicalDevices(instance, n, out);
        });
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

// The driver blob starts with VkPipelineCacheHeaderVersionOne. Keep our
// shader key and checksum outside the bytes passed to Vulkan.
struct PipelineStore {
    static constexpr std::size_t limit = 16 * 1024 * 1024;
    struct Header {
        U size, version, vendor, device;
        std::byte uuid[16];
    };
    static_assert(sizeof(Header) == 32);
    struct Prefix {
        H vertex, fragment, checksum;
    };

    Header expected{};
    std::filesystem::path path;

    static H shaderDigest(std::span<const U> words) {
        return detail::digest({reinterpret_cast<const std::uint8_t*>(words.data()), words.size_bytes()});
    }

    static Prefix key(std::string_view data) {
        return {shaderDigest(shaders::kUiSdfVertSpv), shaderDigest(shaders::kUiSdfFragSpv),
                detail::digest({reinterpret_cast<const std::uint8_t*>(data.data()), data.size()})};
    }

    bool valid(std::string_view data) const {
        return data.size() >= sizeof(Header) && data.size() <= limit &&
               std::memcmp(data.data(), &expected, sizeof(expected)) == 0;
    }

    std::string load(Context& c) try {
        Properties props{};
        c.api.GetPhysicalDeviceProperties(c.physical, &props);
        expected = {sizeof(Header), 1, props.vendor, props.id, {}};
        // pipelineCacheUUID immediately follows deviceName in VkPhysicalDeviceProperties.
        std::memcpy(expected.uuid, props.remainder, sizeof(expected.uuid));
        auto root = core::StandardPaths::cacheDir();
        if (!root.is_absolute()) return {};
        path = root / "nuski" / ("vulkan-" + std::to_string(props.vendor) + "-" +
                                 std::to_string(props.id) + ".bin");
        if (!std::filesystem::is_regular_file(path)) return {};
        std::ifstream file(path, std::ios::binary | std::ios::ate);
        const std::streamoff size = file.tellg();
        if (size < std::streamoff(sizeof(Prefix) + sizeof(Header)) ||
            size > std::streamoff(sizeof(Prefix) + limit)) return {};
        Prefix prefix{};
        std::string data(std::size_t(size) - sizeof(prefix), '\0');
        file.seekg(0);
        file.read(reinterpret_cast<char*>(&prefix), sizeof(prefix));
        if (!file.read(data.data(), data.size()) || !valid(data)) return {};
        const auto wanted = key(data);
        if (std::memcmp(&wanted, &prefix, sizeof(prefix)) != 0) return {};
        return data;
    } catch (const std::exception&) {
        return {};
    }

    H create(Context& c) {
        auto bytes = load(c);
#ifdef NUSKI_VULKAN_PARITY_TEST
        reloadedCacheBytes = 0;
#endif
        CacheInfo desc;
        H result{};
        if (!bytes.empty()) {
            desc.bytes = bytes.size();
            desc.data = bytes.data();
            if (c.api.CreatePipelineCache(c.device, &desc, nullptr, &result) == 0) {
#ifdef NUSKI_VULKAN_PARITY_TEST
                reloadedCacheBytes = bytes.size();
#endif
                return result;
            }
        }
        CacheInfo empty;
        check(c.api.CreatePipelineCache(c.device, &empty, nullptr, &result));
        return result;
    }

    void save(Context& c, H cache) const noexcept try {
        if (path.empty()) return;
        using GetData = I (*)(D, H, std::size_t*, D);
        auto get = c.api.loader.symbol<GetData>("vkGetPipelineCacheData");
        std::size_t size{};
        if (get(c.device, cache, &size, nullptr) || size > limit || size < sizeof(Header)) return;
        std::string file(sizeof(Prefix) + size, '\0');
        char* data = file.data() + sizeof(Prefix);
        if (get(c.device, cache, &size, data) || !valid({data, size})) return;
        const auto prefix = key({data, size});
        std::memcpy(file.data(), &prefix, sizeof(prefix));
        file.resize(sizeof(prefix) + size);
        std::filesystem::create_directories(path.parent_path());
        core::AtomicFile::write(path, file);
    } catch (const std::exception&) {
        // Cache persistence is optional, including during device teardown.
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
    U layers{1};

    Image() = default;
    Image(const Image&) = delete;
    Image& operator=(const Image&) = delete;

    Image(Image&& other) noexcept {
        *this = std::move(other);
    }

    Image& operator=(Image&& other) noexcept {
        if (this == &other) return *this;
        image = std::exchange(other.image, H{});
        allocation = std::exchange(other.allocation, H{});
        view = std::exchange(other.view, H{});
        extent = std::exchange(other.extent, Extent{});
        layers = std::exchange(other.layers, 1u);
        return *this;
    }

    void destroy(Context& c) {
        c.api.DestroyImageView(c.device, view, nullptr);
        c.api.DestroyImage(c.device, image, nullptr);
        c.api.FreeMemory(c.device, allocation, nullptr);
        *this = {};
    }

    static H makeView(Context& c, H target, U format, U arrayLayers = 0) {
        ViewInfo desc;
        desc.image = target;
        desc.format = format;
        if (arrayLayers) {
            desc.viewType = 5; // VK_IMAGE_VIEW_TYPE_2D_ARRAY, even for one atlas page.
            desc.range.layers = arrayLayers;
        }
        H result{};
        check(c.api.CreateImageView(c.device, &desc, nullptr, &result));
        return result;
    }

    void create(Context& c, Extent size, U format, U usage, U arrayLayers = 0) {
        ImageInfo desc;
        desc.extent = {size.width, size.height, 1};
        desc.layers = layers = std::max(1u, arrayLayers);
        desc.format = format;
        desc.usage = usage;
        check(c.api.CreateImage(c.device, &desc, nullptr, &image));
        Requirements req{};
        c.api.GetImageMemoryRequirements(c.device, image, &req);
        allocation = c.allocate(req, 1); // DEVICE_LOCAL
        check(c.api.BindImageMemory(c.device, image, allocation, 0));
        view = makeView(c, image, format, arrayLayers);
        extent = size;
    }

    void transition(Context& c, D cmd, U before, U after, U src, U dst, U from, U to) const {
        ImageBarrier barrier;
        barrier.image = image;
        barrier.range.layers = layers;
        barrier.before = before;
        barrier.after = after;
        barrier.src = src;
        barrier.dst = dst;
        c.api.CmdPipelineBarrier(cmd, from, to, 0, 0, nullptr, 0, nullptr, 1, &barrier);
    }
};

constexpr U kFramesInFlight = 2;

struct FrameSlot {
    D cmd{};
    H fence{};
    H acquired{};
    H descriptorSet{};
    Buffer prims, clips;
    Buffer maskStaging, spriteStaging;
    std::vector<Image> retiredImages;
};

struct Texture {
    Image image;
    detail::AtlasUploadTracker tracker;

    void destroy(Context& c) { image.destroy(c); }

    static void copyRows(const detail::AtlasLayout& layout, U page, gfx::AtlasRect rect,
                         std::uint8_t* out) {
        const auto* src = layout.source(page, rect);
        U width = rect.width * U(layout.atlas.format());
        for (U row = 0; row < rect.height; ++row)
            std::memcpy(out + row * width, src + row * layout.stride(page), width);
    }

    std::vector<BufferImageCopy> stage(Context& c, Buffer& staging,
                                       const detail::AtlasLayout& layout, bool fresh) {
        std::vector<BufferImageCopy> copies;
        H bytes = 0;
        for (U i = 0; i < layout.atlas.pageCount(); ++i) {
            auto r = tracker.dirtyForPage(layout, i, fresh);
            if (r.empty()) continue;
            BufferImageCopy copy;
            copy.offset = bytes;
            copy.baseLayer = i;
            copy.x = r.x;
            copy.y = r.y;
            copy.extent = {r.width, r.height, 1};
            copies.push_back(copy);
            bytes += (H(r.width) * r.height * U(layout.atlas.format()) + 3) & ~H(3);
        }
        if (bytes) staging.reserve(c, bytes, 1);
        for (auto& copy : copies) {
            gfx::AtlasRect r{std::uint16_t(copy.x), std::uint16_t(copy.y),
                             std::uint16_t(copy.extent.width), std::uint16_t(copy.extent.height)};
            copyRows(layout, copy.baseLayer, r, staging.bytes + copy.offset);
        }
        return copies;
    }

    bool ensureImage(Context& c, std::vector<Image>& retired, const detail::AtlasLayout& layout,
                     U format) {
        if (image.extent.width == layout.size && image.layers == layout.pages) return false;
        if (image.image) retired.push_back(std::move(image));
        image.create(c, {layout.size, layout.size}, format, 2 | 4, layout.pages); // TRANSFER_DST | SAMPLED
        return true;
    }

    void upload(Context& c, D cmd, Buffer& staging, std::vector<Image>& retired,
                const detail::AtlasLayout& layout, U format) {
        const bool fresh = ensureImage(c, retired, layout, format);
        auto copies = stage(c, staging, layout, fresh);
        if (!fresh && copies.empty()) return;
        if (fresh) image.transition(c, cmd, undefined, transferDst, 0, writeTransfer, top, transfer);
        else image.transition(c, cmd, shaderRead, transferDst, readShader, writeTransfer, fragment, transfer);
        if (!copies.empty())
            c.api.CmdCopyBufferToImage(cmd, staging.buffer, image.image, transferDst,
                                       U(copies.size()), copies.data());
        image.transition(c, cmd, transferDst, shaderRead, writeTransfer, readShader, transfer, fragment);
    }
};

struct Damage {
    struct Box {
        I left, top, right, bottom;

        bool touches(Box b) const {
            return left <= b.right && b.left <= right && top <= b.bottom && b.top <= bottom;
        }

        Rect rect() const { return {left, top, {U(right - left), U(bottom - top)}}; }
    };

    bool valid{};
    gfx::Rgba8 clear{};
    std::vector<gfx::DrawPrim> prims;
    std::vector<detail::ClipGpu> clips;
    std::vector<Box> boxes;

    static bool changed(const detail::AtlasUploadTracker& tracker, const gfx::SkylineAtlas& a) {
        if (tracker.atlasIdentity != a.identity() || tracker.epochs.size() != a.pageCount()) return true;
        for (U i = 0; i < a.pageCount(); ++i) {
            if (tracker.epochs[i] != a.pageEpoch(i) || tracker.serials[i] != a.pageMutationSerial(i))
                return true;
        }
        return false;
    }

    static I bound(float v, U limit) {
        const double maxVal = double(std::min<U>(limit, U(std::numeric_limits<I>::max())));
        if (!std::isfinite(v)) return (!std::isnan(v) && v > 0.0f) ? I(maxVal) : 0;
        return I(std::clamp(double(v), 0.0, maxVal));
    }

    static void primDamageBounds(const gfx::DrawPrim& p, float& x0, float& y0,
                                 float& x1, float& y1) noexcept {
        if ((p.flags & gfx::Rotated) == 0 ||
            p.kind == static_cast<std::uint8_t>(gfx::PrimKind::Capsule)) {
            x0 = p.x0;
            y0 = p.y0;
            x1 = p.x1;
            y1 = p.y1;
            return;
        }
        const float c = gfx::sdf::unpackRotCos(p.reserved);
        const float s = gfx::sdf::unpackRotSin(p.reserved);
        const float rx = gfx::sdf::rotatedHalfExtentX((p.x1 - p.x0) * 0.5f, (p.y1 - p.y0) * 0.5f, c, s);
        const float ry = gfx::sdf::rotatedHalfExtentY((p.x1 - p.x0) * 0.5f, (p.y1 - p.y0) * 0.5f, c, s);
        const float cx = (p.x0 + p.x1) * 0.5f;
        const float cy = (p.y0 + p.y1) * 0.5f;
        x0 = cx - rx;
        y0 = cy - ry;
        x1 = cx + rx;
        y1 = cy + ry;
    }

    void add(const gfx::DrawPrim& p, Extent size) {
        // Include the one-pixel AA expansion from the vertex shader.
        if (!(p.x0 < p.x1 && p.y0 < p.y1)) return;
        float bx0{}, by0{}, bx1{}, by1{};
        primDamageBounds(p, bx0, by0, bx1, by1);
        Box b{bound(std::floor(bx0 - 1), size.width), bound(std::floor(by0 - 1), size.height),
              bound(std::ceil(bx1 + 1), size.width), bound(std::ceil(by1 + 1), size.height)};
        if (b.left >= b.right || b.top >= b.bottom) return;
        for (std::size_t i = 0; i < boxes.size();) {
            const auto other = boxes[i];
            if (!b.touches(other)) {
                ++i;
                continue;
            }
            b = {std::min(b.left, other.left), std::min(b.top, other.top),
                 std::max(b.right, other.right), std::max(b.bottom, other.bottom)};
            boxes[i] = boxes.back();
            boxes.pop_back();
            i = 0; // The union can now reach previously disjoint boxes.
        }
        boxes.push_back(b);
    }

    void full(Extent size) {
        const U maxI = U(std::numeric_limits<I>::max());
        boxes.assign(1, {0, 0, I(std::min(size.width, maxI)), I(std::min(size.height, maxI))});
    }

    void collect(const detail::Frame& frame, Extent size, gfx::Rgba8 background,
                 const Texture& masks, const Texture& sprites) {
        boxes.clear();
        if (!valid || clear != background || changed(masks.tracker, frame.masks.atlas) ||
            changed(sprites.tracker, frame.sprites.atlas)) return full(size);
        if (clips.size() != frame.clips.size() ||
            (!clips.empty() &&
             std::memcmp(clips.data(), frame.clips.data(), clips.size() * sizeof(detail::ClipGpu))))
            return full(size);
        compare(frame.prims, size);
    }

    void compare(std::span<const gfx::DrawPrim> next, Extent size) {
        for (std::size_t i = 0; i < std::max(prims.size(), next.size()); ++i) {
            if (i < prims.size() && i < next.size() &&
                !std::memcmp(&prims[i], &next[i], sizeof(gfx::DrawPrim))) continue;
            if (i < prims.size()) add(prims[i], size);
            if (i < next.size()) add(next[i], size);
            // Bound the number of whole-list replays for scattered edits.
            if (boxes.size() > 16) return full(size);
        }
    }

    void commit(detail::Frame& frame, gfx::Rgba8 background) {
        valid = true;
        clear = background;
        prims.swap(frame.prims);
        clips.swap(frame.clips);
    }
};

struct Target {
    H image{}, rendered{}, view{}, framebuffer{};
};

// Additional Vulkan 1.1 ABI for the backing image.
constexpr U readColor = 0x80;
constexpr U bottomOfPipe = 0x2000;
constexpr U usageTransferDst = 2, usageColorAttachment = 16;
constexpr U externalSubpass = ~0u;
struct SubpassDependency {
    U srcSubpass, dstSubpass, srcStageMask, dstStageMask;
    U srcAccessMask, dstAccessMask, dependencyFlags;
};
static_assert(sizeof(SubpassDependency) == 28);

struct ImageCopy {
    struct Region {
        U aspect = 1, mip{}, baseLayer{}, layers = 1;
        I x{}, y{}, z{};
    } src, dst;
    Extent3 extent{};
};
struct ClearAttachment {
    U aspect = 1, index{};
    float color[4]{};
};
struct ClearRect {
    Rect rect;
    U baseLayer{}, layers = 1;
};
static_assert(sizeof(ImageCopy) == 68 && sizeof(ClearAttachment) == 24 && sizeof(ClearRect) == 24);

struct VulkanPresenter final : detail::GpuBackend, Context {
    using CopyImage = void (*)(D, H, U, H, U, U, const ImageCopy*);
    using ClearAttachments = void (*)(D, U, const ClearAttachment*, U, const ClearRect*);
    CopyImage copyImage = api.loader.symbol<CopyImage>("vkCmdCopyImage");
    ClearAttachments clearAttachments = api.loader.symbol<ClearAttachments>("vkCmdClearAttachments");
    Damage damage;
    PipelineStore store;
    H pool{}, chain{}, pass{}, pipeline{}, cache{}, framebuffer{};
    H setLayout{}, descriptorPool{}, layout{}, sampler{}, modules[2]{};
    FrameSlot slots[kFramesInFlight];
    U frameIndex{};
    Buffer pixels;
    Texture masks, sprites;
    Image color;
    Extent extent{}, requested{}, suboptimalExtent{};
    U format = rgba8, passFormat{};
    std::vector<Target> targets;
    bool direct{}, recreate{}, readable{}, failed{}, paused{}, suboptimalRebuilt{};

    std::string_view backendName() const noexcept override { return "Vulkan"; }
    bool isGpu() const noexcept override { return true; }

    ~VulkanPresenter() override {
        if (!device) return;
        if (api.DeviceWaitIdle(device) == 0 && !failed && pipeline) store.save(*this, cache);
        flushSlots();
        destroyTargets(true);
        for (auto& slot : slots) {
            api.DestroyFence(device, slot.fence, nullptr);
            api.DestroySemaphore(device, slot.acquired, nullptr);
            slot.prims.destroy(*this);
            slot.clips.destroy(*this);
            slot.maskStaging.destroy(*this);
            slot.spriteStaging.destroy(*this);
        }
        api.DestroyCommandPool(device, pool, nullptr);
        api.DestroyDescriptorPool(device, descriptorPool, nullptr);
        api.DestroyPipeline(device, pipeline, nullptr);
        api.DestroyRenderPass(device, pass, nullptr);
        api.DestroyPipelineLayout(device, layout, nullptr);
        api.DestroyDescriptorSetLayout(device, setLayout, nullptr);
        api.DestroyPipelineCache(device, cache, nullptr);
        for (H module : modules) api.DestroyShaderModule(device, module, nullptr);
        api.DestroySampler(device, sampler, nullptr);
        masks.destroy(*this);
        sprites.destroy(*this);
    }

    void retireSlot(FrameSlot& slot) {
        for (auto& img : slot.retiredImages) img.destroy(*this);
        slot.retiredImages.clear();
    }

    void flushSlots() {
        for (auto& slot : slots) retireSlot(slot);
    }

    void destroyTargets(bool destroyChain) {
        damage.valid = false;
        api.DestroyFramebuffer(device, std::exchange(framebuffer, 0), nullptr);
        for (auto& t : targets) {
            api.DestroyFramebuffer(device, t.framebuffer, nullptr);
            api.DestroyImageView(device, t.view, nullptr);
            api.DestroySemaphore(device, t.rendered, nullptr);
        }
        targets.clear();
        if (destroyChain && chain) wsi.DestroySwapchainKHR(device, std::exchange(chain, 0), nullptr);
        color.destroy(*this);
        if (destroyChain) pixels.destroy(*this);
        readable = false;
    }

    void createBindings() {
        const Binding bindings[]{{0, storageBuffer, 1, stages, nullptr},
                                 {1, storageBuffer, 1, stages, nullptr},
                                 {2, combinedSampler, 1, fragmentStage, nullptr},
                                 {3, combinedSampler, 1, fragmentStage, nullptr}};
        SetLayoutInfo desc;
        desc.count = 4;
        desc.bindings = bindings;
        check(api.CreateDescriptorSetLayout(device, &desc, nullptr, &setLayout));
        const PoolSize sizes[]{{storageBuffer, 2 * kFramesInFlight},
                               {combinedSampler, 2 * kFramesInFlight}};
        DescriptorPoolInfo poolInfo;
        poolInfo.maxSets = kFramesInFlight;
        poolInfo.count = 2;
        poolInfo.sizes = sizes;
        check(api.CreateDescriptorPool(device, &poolInfo, nullptr, &descriptorPool));
        H setLayouts[kFramesInFlight]{setLayout, setLayout};
        H sets[kFramesInFlight]{};
        SetInfo alloc;
        alloc.pool = descriptorPool;
        alloc.count = kFramesInFlight;
        alloc.layouts = setLayouts;
        check(api.AllocateDescriptorSets(device, &alloc, sets));
        for (U i = 0; i < kFramesInFlight; ++i) slots[i].descriptorSet = sets[i];
        PushRange range{stages, 0, sizeof(detail::Push)};
        LayoutInfo pipelineLayout;
        pipelineLayout.layouts = &setLayout;
        pipelineLayout.ranges = &range;
        check(api.CreatePipelineLayout(device, &pipelineLayout, nullptr, &layout));
    }

    void updateBindings(const FrameSlot& slot) {
        DescriptorBuffer buffers[]{{slot.prims.buffer, 0, slot.prims.capacity},
                                   {slot.clips.buffer, 0, slot.clips.capacity}};
        DescriptorImage images[]{{sampler, masks.image.view, shaderRead},
                                 {sampler, sprites.image.view, shaderRead}};
        Write writes[4];
        for (U i = 0; i < 4; ++i) {
            writes[i].set = slot.descriptorSet;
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
        D cmds[kFramesInFlight]{};
        CommandInfo alloc;
        alloc.pool = pool;
        alloc.count = kFramesInFlight;
        check(api.AllocateCommandBuffers(device, &alloc, cmds));
        SimpleInfo sync{8, nullptr, fenceSignaled};
        for (U i = 0; i < kFramesInFlight; ++i) {
            slots[i].cmd = cmds[i];
            check(api.CreateFence(device, &sync, nullptr, &slots[i].fence));
            if (surface) slots[i].acquired = semaphore();
        }
        cache = store.create(*this);
        SamplerInfo linearSampler;
        linearSampler.mag = linearSampler.min = 1;
        check(api.CreateSampler(device, &linearSampler, nullptr, &sampler));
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
        attachment.load = 0; // LOAD the retained pixels outside the cleared scissors.
        attachment.initial = attachment.finalLayout = colorAttachment;
        Reference ref{0, colorAttachment};
        Subpass subpass;
        subpass.colors = &ref;
        constexpr SubpassDependency loadDependency{
            externalSubpass, 0, colorOutput, colorOutput,
            writeColor, readColor | writeColor, 0};
        RenderPassInfo desc;
        desc.attachments = &attachment;
        desc.subpasses = &subpass;
        desc.dependencyCount = 1;
        desc.dependencies = &loadDependency;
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
        desc.pass = pass;
        check(api.CreateGraphicsPipelines(device, cache, 1, &desc, nullptr, &pipeline));
    }

    void ensurePipeline() {
        if (pass && pipeline && passFormat == format) return;
        api.DestroyPipeline(device, std::exchange(pipeline, 0), nullptr);
        api.DestroyRenderPass(device, std::exchange(pass, 0), nullptr);
        renderPass();
        createPipeline();
        passFormat = format;
    }

    Format chooseFormat() {
        auto formats = enumerateVk<Format>([&](U* n, Format* out) {
            return wsi.GetPhysicalDeviceSurfaceFormatsKHR(physical, surface, n, out);
        });
        if (auto preferred = pickUnormFormat(formats, true)) return *preferred;
        if (auto fallback = pickUnormFormat(formats, false)) return *fallback;
        throw std::runtime_error("no UNORM presentation format");
    }

    bool resolveExtent(const Capabilities& caps) {
        extent = caps.current;
        if (extent.width == ignored || extent.height == ignored) {
            const U maxW = std::max(caps.min.width, caps.max.width);
            const U maxH = std::max(caps.min.height, caps.max.height);
            extent.width = std::clamp(requested.width, caps.min.width, maxW);
            extent.height = std::clamp(requested.height, caps.min.height, maxH);
        }
        if (extent.width == 0 || extent.height == 0) {
            paused = true;
            extent = {0, 0};
            return false;
        }
        if (!detail::validSize(extent.width, extent.height))
            throw std::runtime_error("invalid extent");
        return true;
    }

    bool swapchain() {
        Capabilities caps{};
        check(wsi.GetPhysicalDeviceSurfaceCapabilitiesKHR(physical, surface, &caps));
        if (!resolveExtent(caps)) return false;
        auto selected = chooseFormat();
        direct = !(caps.usage & usageTransferDst);
        SwapchainInfo desc;
        desc.usage = direct ? usageColorAttachment : usageTransferDst;
        desc.surface = surface;
        desc.format = format = selected.format;
        desc.space = selected.space;
        desc.extent = extent;
        desc.count = caps.minImages + 1;
        if (caps.maxImages) desc.count = std::min(desc.count, caps.maxImages);
        desc.transform = caps.currentTransform;
        desc.alpha = chooseCompositeAlpha(caps.composite);
        H oldChain = std::exchange(chain, 0);
        desc.old = oldChain;
        H newChain{};
        I rc = wsi.CreateSwapchainKHR(device, &desc, nullptr, &newChain);
        if (oldChain) wsi.DestroySwapchainKHR(device, oldChain, nullptr);
        check(rc);
        chain = newChain;
        auto images = enumerateVk<H>([&](U* n, H* out) {
            return wsi.GetSwapchainImagesKHR(device, chain, n, out);
        });
        targets.resize(images.size());
        for (std::size_t i = 0; i < images.size(); ++i) {
            targets[i].image = images[i];
            // Reacquiring this specific image orders reuse after presentation's wait.
            targets[i].rendered = semaphore();
        }
        return true;
    }

    H makeFramebuffer(H view) {
        FramebufferInfo desc;
        desc.pass = pass;
        desc.views = &view;
        desc.width = extent.width;
        desc.height = extent.height;
        H result{};
        check(api.CreateFramebuffer(device, &desc, nullptr, &result));
        return result;
    }

    void rebuild() {
        check(api.DeviceWaitIdle(device));
        flushSlots();
        destroyTargets(false);
        if (surface) {
            if (!swapchain()) {
                recreate = false;
                return;
            }
        } else {
            extent = requested;
            pixels.reserve(*this, H(extent.width) * extent.height * 4, 2);
        }
        ensurePipeline();
        if (direct) {
            for (auto& t : targets) {
                t.view = Image::makeView(*this, t.image, format);
                t.framebuffer = makeFramebuffer(t.view);
            }
        } else {
            color.create(*this, extent, format, usageColorAttachment | 1); // TRANSFER_SRC
            framebuffer = makeFramebuffer(color.view);
        }
        recreate = false;
    }

    bool hasTarget() const {
        return direct ? !targets.empty() : framebuffer != 0;
    }

    bool sameExtent(U w, U h) const {
        return !paused && !recreate && hasTarget() &&
               extent.width == w && extent.height == h;
    }

    bool resize(U w, U h, float) override {
        if (failed) return false;
        if (w == 0 || h == 0) {
            paused = true;
            requested = {0, 0};
            readable = false;
            return true;
        }
        if (!detail::validSize(w, h)) return false;
        if (sameExtent(w, h)) return true;
        paused = false;
        suboptimalRebuilt = false;
        requested = {w, h};
        try {
            rebuild();
            return true;
        } catch (const std::exception&) {
            damage.valid = false;
            failed = true;
            return false;
        }
    }

    void waitSlot(FrameSlot& slot) {
        check(api.WaitForFences(device, 1, &slot.fence, 1, ~H(0)));
        retireSlot(slot);
    }

    void noteSuboptimal() {
        if (suboptimalRebuilt && suboptimalExtent.width == requested.width &&
            suboptimalExtent.height == requested.height) {
            return;
        }
        recreate = true;
        suboptimalRebuilt = true;
        suboptimalExtent = requested;
    }

    I acquireImageWithRetry(FrameSlot& slot, U& index) {
        I result = wsi.AcquireNextImageKHR(device, chain, kAcquireTimeoutNs, slot.acquired, 0, &index);
        if (result != outOfDate) return result;
        suboptimalRebuilt = false;
        rebuild();
        if (paused || !hasTarget()) return vkTimeout;
        return wsi.AcquireNextImageKHR(device, chain, kAcquireTimeoutNs, slot.acquired, 0, &index);
    }

    std::optional<U> acquire(FrameSlot& slot, bool& gotSuboptimal) {
        if (recreate) rebuild();
        if (paused || !hasTarget()) return std::nullopt;
        U index{};
        const I result = acquireImageWithRetry(slot, index);
        if (result == vkTimeout || result == vkNotReady) return std::nullopt;
        if (result == outOfDate) {
            recreate = true;
            suboptimalRebuilt = false;
            throw detail::FrameUnsupportedError("swapchain out of date");
        }
        if (result == suboptimal) {
            gotSuboptimal = true;
            noteSuboptimal();
        } else {
            check(result);
        }
        return index;
    }

    void copyPixels(D cmd) {
        BufferImageCopy copy;
        copy.extent = {extent.width, extent.height, 1};
        api.CmdCopyImageToBuffer(cmd, color.image, transferSrc, pixels.buffer, 1, &copy);
        MemoryBarrier barrier;
        barrier.src = writeTransfer;
        barrier.dst = readHost;
        api.CmdPipelineBarrier(cmd, transfer, host, 0, 1, &barrier, 0, nullptr, 0, nullptr);
    }

    void copyToSurface(D cmd, U index) {
        Image target;
        target.image = targets[index].image;
        target.transition(*this, cmd, undefined, transferDst, 0, writeTransfer, transfer, transfer);
        ImageCopy copy;
        copy.extent = {extent.width, extent.height, 1};
        copyImage(cmd, color.image, transferSrc, target.image, transferDst, 1, &copy);
        target.transition(*this, cmd, transferDst, presentSrc, writeTransfer, 0, transfer, bottomOfPipe);
    }

    void drawRegions(FrameSlot& slot, const detail::Frame& frame, gfx::Rgba8 clear, H target) {
        PassBegin draw;
        draw.pass = pass;
        draw.framebuffer = target;
        draw.area.extent = extent;
        draw.count = 0;
        api.CmdBeginRenderPass(slot.cmd, &draw, 0);
        api.CmdBindPipeline(slot.cmd, 0, pipeline);
        Viewport port{0, 0, float(extent.width), float(extent.height), 0, 1};
        api.CmdSetViewport(slot.cmd, 0, 1, &port);
        api.CmdBindDescriptorSets(slot.cmd, 0, layout, 0, 1, &slot.descriptorSet, 0, nullptr);
        auto push = frame.push(extent.width, extent.height);
        api.CmdPushConstants(slot.cmd, layout, stages, 0, sizeof(push), &push);
        const auto c = clear.premultiply();
        ClearAttachment fill{1, 0, {c.r / 255.f, c.g / 255.f, c.b / 255.f, c.a / 255.f}};
        for (auto box : damage.boxes) {
            ClearRect region{box.rect()};
            api.CmdSetScissor(slot.cmd, 0, 1, &region.rect);
            clearAttachments(slot.cmd, 1, &fill, 1, &region);
            if (!frame.prims.empty()) api.CmdDraw(slot.cmd, 6, U(frame.prims.size()), 0, 0);
        }
        api.CmdEndRenderPass(slot.cmd);
    }

    void drawDirect(FrameSlot& slot, const detail::Frame& frame, gfx::Rgba8 clear, U index) {
        // An acquired swapchain image need not contain the preceding frame.
        damage.full(extent);
        Image target;
        target.image = targets[index].image;
        target.transition(*this, slot.cmd, undefined, colorAttachment, 0, readColor | writeColor,
                          colorOutput, colorOutput);
        drawRegions(slot, frame, clear, targets[index].framebuffer);
        target.transition(*this, slot.cmd, colorAttachment, presentSrc, writeColor, 0,
                          colorOutput, bottomOfPipe);
    }

    void replay(FrameSlot& slot, const detail::Frame& frame, gfx::Rgba8 clear) {
        damage.collect(frame, extent, clear, masks, sprites);
        // The previous frame left the shared backing image ready for transfer reads.
        if (damage.boxes.empty()) {
            color.transition(*this, slot.cmd, transferSrc, transferSrc, readTransfer, readTransfer,
                             transfer, transfer);
            return;
        }
        color.transition(*this, slot.cmd, damage.valid ? transferSrc : undefined, colorAttachment,
                         damage.valid ? readTransfer : 0, readColor | writeColor,
                         damage.valid ? transfer : top, colorOutput);
        drawRegions(slot, frame, clear, framebuffer);
        color.transition(*this, slot.cmd, colorAttachment, transferSrc, writeColor, readTransfer,
                         colorOutput, transfer);
    }

    void record(FrameSlot& slot, const detail::Frame& frame, U index, gfx::Rgba8 clear) {
        slot.prims.store(*this, frame.prims);
        slot.clips.store(*this, frame.clips);
        BeginInfo begin;
        check(api.BeginCommandBuffer(slot.cmd, &begin));
        masks.upload(*this, slot.cmd, slot.maskStaging, slot.retiredImages, frame.masks, r8);
        sprites.upload(*this, slot.cmd, slot.spriteStaging, slot.retiredImages, frame.sprites, rgba8);
        updateBindings(slot);
        if (direct) {
            drawDirect(slot, frame, clear, index);
        } else {
            replay(slot, frame, clear);
            if (surface) copyToSurface(slot.cmd, index);
            else copyPixels(slot.cmd);
        }
        check(api.EndCommandBuffer(slot.cmd));
    }

    void submit(FrameSlot& slot, U index, bool wait) {
        SubmitInfo info;
        info.commands = &slot.cmd;
        if (surface) {
            info.waits = info.signals = 1;
            info.wait = &slot.acquired;
            info.stage = direct ? &colorOutput : &transfer;
            info.signal = &targets[index].rendered;
        }
        check(api.ResetFences(device, 1, &slot.fence));
        check(api.QueueSubmit(queue, 1, &info, slot.fence));
        if (wait) check(api.WaitForFences(device, 1, &slot.fence, 1, ~H(0)));
    }

    bool display(U index, bool& gotSuboptimal) {
        PresentInfo desc;
        desc.wait = &targets[index].rendered;
        desc.chains = &chain;
        desc.indices = &index;
        I result = wsi.QueuePresentKHR(queue, &desc);
        if (result == outOfDate) {
            recreate = true;
            suboptimalRebuilt = false;
            return false;
        }
        if (result == suboptimal) {
            gotSuboptimal = true;
            noteSuboptimal();
            return true;
        }
        check(result);
        return true;
    }

    PresentResult presentOffscreen(detail::Frame& frame, gfx::Rgba8 clear) {
        FrameSlot& slot = slots[frameIndex];
        waitSlot(slot);
        record(slot, frame, 0, clear);
        submit(slot, 0, true);
        detail::markGpuFrameSubmitted();
        retireSlot(slot);
        frame.uploaded();
        masks.tracker.markUploaded(frame.masks);
        sprites.tracker.markUploaded(frame.sprites);
        frameIndex = (frameIndex + 1) % kFramesInFlight;
        damage.commit(frame, clear);
        readable = true;
        return {true, true, eagerDigest ? readbackDigest() : 0};
    }

    std::uint64_t readbackDigest() const override {
        if (!readable || failed) return 0;
        auto bytes = std::size_t(extent.width) * extent.height * 4;
        return detail::digest({pixels.bytes, bytes});
    }

    enum class SurfaceStep { Presented, Retry, Skip };

    SurfaceStep tryPresentSurface(FrameSlot& slot, detail::Frame& frame, gfx::Rgba8 clear) {
        bool gotSuboptimal = false;
        auto index = acquire(slot, gotSuboptimal);
        if (!index) return SurfaceStep::Skip;
        record(slot, frame, *index, clear);
        submit(slot, *index, false);
        frame.uploaded();
        masks.tracker.markUploaded(frame.masks);
        sprites.tracker.markUploaded(frame.sprites);
        if (!display(*index, gotSuboptimal)) return SurfaceStep::Retry;
        detail::markGpuFrameSubmitted();
        if (!gotSuboptimal) suboptimalRebuilt = false;
        if (!direct) damage.commit(frame, clear);
        frameIndex = (frameIndex + 1) % kFramesInFlight;
        return SurfaceStep::Presented;
    }

    PresentResult presentSurface(detail::Frame& frame, gfx::Rgba8 clear) {
        FrameSlot& slot = slots[frameIndex];
        waitSlot(slot);
        const auto first = tryPresentSurface(slot, frame, clear);
        if (first != SurfaceStep::Retry) return {true, true, 0, PresentStatus::Ok};
        const auto second = tryPresentSurface(slot, frame, clear);
        if (second != SurfaceStep::Retry) return {true, true, 0, PresentStatus::Ok};
        check(api.WaitForFences(device, 1, &slot.fence, 1, ~H(0)));
        retireSlot(slot);
        return {false, false, 0, PresentStatus::FrameUnsupported};
    }

    bool shouldSkipPresent() {
        if (!paused) return !hasTarget();
        if (!surface || requested.width == 0 || requested.height == 0) return true;
        Capabilities caps{};
        check(wsi.GetPhysicalDeviceSurfaceCapabilitiesKHR(physical, surface, &caps));
        if (caps.current.width == 0 || caps.current.height == 0) return true;
        paused = false;
        rebuild();
        return paused || !hasTarget();
    }

    PresentResult present(const gfx::DrawList& list, gfx::SkylineAtlas& m, gfx::SkylineAtlas& s,
                          gfx::Rgba8 clear) override {
        detail::beginGpuFrameSubmissionTracking();
        if (failed) return {false, false, 0, PresentStatus::Failed};
        try {
            if (shouldSkipPresent()) return {true, true, 0, PresentStatus::Ok};
            detail::Frame frame(list, m, s);
            return surface ? presentSurface(frame, clear) : presentOffscreen(frame, clear);
        } catch (const detail::FrameUnsupportedError&) {
            return {false, false, 0, PresentStatus::FrameUnsupported};
        } catch (const std::exception&) {
            damage.valid = false;
            failed = true;
            if (device) api.DeviceWaitIdle(device);
            return {false, false, 0, PresentStatus::Failed};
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

std::unique_ptr<detail::GpuBackend> detail::makeGpuBackend(const NativeSurfaceHandle& h,
                                                           bool offscreen) {
    if (!offscreen && !validSurface(h)) return {};
    try {
        auto presenter = std::make_unique<VulkanPresenter>();
        presenter->open(offscreen ? NativeSurfaceHandle{} : h);
        if (!presenter->info.available) return {};
        presenter->init();
        if (h.widthPx && h.heightPx) {
            if (!presenter->resize(h.widthPx, h.heightPx, h.scale)) return {};
        } else {
            presenter->paused = true;
        }
        return presenter;
    } catch (const std::exception&) {
        return {};
    }
}
} // namespace nuski::gpu
