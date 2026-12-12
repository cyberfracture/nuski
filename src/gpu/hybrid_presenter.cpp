#include "nuski/gpu/gpu_presenter.h"
#include "nuski/gfx/software_backend.h"
#include "nuski/window/window.h"

#include <atomic>
#include <stdexcept>

namespace nuski::gpu {
namespace detail {

bool validSize(unsigned width, unsigned height) {
    return width && height && width <= 64 * 1024 * 1024 / height;
}

std::uint64_t digest(std::span<const std::uint8_t> pixels) {
    std::uint64_t hash = 14695981039346656037ull;
    for (auto byte : pixels) hash = (hash ^ byte) * 1099511628211ull;
    return hash;
}

AtlasLayout::AtlasLayout(gfx::SkylineAtlas& a) : atlas(a) {
    pages = std::max(1u, a.pageCount());
    for (unsigned i = 0; i < a.pageCount(); ++i) size = std::max(size, a.pageSize(i));
}

gfx::AtlasRect AtlasLayout::dirty(unsigned page, bool fresh) const {
    if (!fresh) return atlas.dirtyRect(page);
    const auto side = std::uint16_t(atlas.pageSize(page));
    return {0, 0, side, side};
}

unsigned AtlasLayout::stride(unsigned page) const {
    return atlas.pageSize(page) * unsigned(atlas.format());
}

const std::uint8_t* AtlasLayout::source(unsigned page, gfx::AtlasRect rect) const {
    return atlas.pagePixels(page).data() + stride(page) * rect.y + unsigned(atlas.format()) * rect.x;
}

static void packImage(gfx::DrawPrim& p, AtlasLayout& layout) {
    if (p.atlas_page >= layout.atlas.pageCount()) throw std::runtime_error("invalid atlas page");
#if !defined(__APPLE__) && !defined(_WIN32)
    // SPIR-V has one combined sampler per atlas. Pixel-aligned 1:1 images
    // sample texel centers with either filter, so only scaled/offset images constrain it.
    const float side = gfx::SkylineAtlas::maxSize;
    const bool aligned = p.x0 == std::floor(p.x0) && p.y0 == std::floor(p.y0);
    const bool native = p.x1 - p.x0 == (p.p2 - p.p0) * side && p.y1 - p.y0 == (p.p3 - p.p1) * side;
    if (!aligned || !native) {
        const bool linear = (p.flags & gfx::Bilinear) != 0;
        if (layout.filterChosen && layout.linear != linear)
            throw std::runtime_error("mixed atlas filtering requires software");
        layout.linear = linear;
        layout.filterChosen = true;
    }
#endif
    // The checked-in shaders use sampler2D. Stack pages in equal-height slots.
    const float offset = p.atlas_page / layout.scale();
    p.p1 = (p.p1 + offset) / layout.pages;
    p.p3 = (p.p3 + offset) / layout.pages;
}

static void packPrims(Frame& frame) {
    for (auto& p : frame.prims) {
        if (p.kind == unsigned(gfx::PrimKind::GlyphMask)) packImage(p, frame.masks);
        if (p.kind == unsigned(gfx::PrimKind::SpriteRgba)) packImage(p, frame.sprites);
    }
}

static void prepareAtlas(AtlasLayout& layout, std::uint64_t token) {
    for (unsigned i = 0; i < layout.atlas.pageCount(); ++i) layout.atlas.pinPage(i, token);
}

static void packClips(Frame& frame, const gfx::DrawList& list) {
    frame.clips.reserve(list.clips().size());
    std::vector<unsigned> depths(list.clips().size());
    for (std::size_t i = 0; i < list.clips().size(); ++i) {
        auto parent = list.clipParents()[i];
        if (i) depths[i] = depths[parent] + 1;
        // All three fragment shaders bound their parent traversal to 16.
        if (depths[i] > 16) throw std::runtime_error("clip depth requires software");
        frame.clips.push_back({list.clips()[i], parent, {}});
    }
}

Frame::Frame(const gfx::DrawList& list, gfx::SkylineAtlas& m, gfx::SkylineAtlas& s)
    : masks(m), sprites(s), prims(list.prims().begin(), list.prims().end()) {
    if (m.format() != gfx::AtlasFormat::R8 || s.format() != gfx::AtlasFormat::RGBA8)
        throw std::runtime_error("invalid atlas format");
    packClips(*this, list);
    packPrims(*this);
    static std::atomic<std::uint64_t> next{1ull << 63};
    token = next++;
    try {
        prepareAtlas(masks, token);
        prepareAtlas(sprites, token);
    } catch (...) {
        m.releaseFrameFence(token);
        s.releaseFrameFence(token);
        throw;
    }
}

Frame::~Frame() {
    masks.atlas.releaseFrameFence(token);
    sprites.atlas.releaseFrameFence(token);
}

void Frame::uploaded() {
    for (auto* a : {&masks.atlas, &sprites.atlas})
        for (unsigned i = 0; i < a->pageCount(); ++i) a->clearDirty(i);
}

Push Frame::push(unsigned width, unsigned height) const {
    return {float(width), float(height), masks.scale(), sprites.scale()};
}
} // namespace detail

namespace {
class Hybrid final : public HybridPresenter {
    NativeSurfaceHandle handle;
    RendererPolicy policy;
    Window* sink;
    gfx::SoftwareBackend software;
    std::unique_ptr<Presenter> gpu;

public:
    Hybrid(NativeSurfaceHandle h, RendererPolicy p, Window* w) : handle(h), policy(p), sink(w) {
        if (policy == RendererPolicy::GpuFirst) upgradeToGpu();
    }

    bool upgradeToGpu() override {
        if (policy == RendererPolicy::Software) return false;
        if (!gpu) gpu = createGpuPresenter(handle, handle.kind == window::SurfaceKind::Headless);
        return bool(gpu);
    }

    bool isGpu() const noexcept override { return bool(gpu); }
    std::string_view backendName() const noexcept override {
        return gpu ? gpu->backendName() : "Software";
    }

    bool resize(unsigned w, unsigned h, float scale) override {
        handle.widthPx = w;
        handle.heightPx = h;
        handle.scale = scale;
        if (gpu && !gpu->resize(w, h, scale)) gpu.reset();
        return gpu || software.resize(w, h);
    }

    PresentResult present(const gfx::DrawList& list, gfx::SkylineAtlas& masks,
                          gfx::SkylineAtlas& sprites, gfx::Rgba8 clear) override {
        if (gpu) {
            auto result = gpu->present(list, masks, sprites, clear);
            if (result.ok) return result;
            gpu.reset();
        }
        if (!software.resize(handle.widthPx, handle.heightPx)) return {};
        software.render(list, masks, sprites, clear);
        bool ok = !sink || sink->commitSoftwarePixels(software.pixels(), handle.widthPx, handle.heightPx);
        return {ok, false, software.frameDigest()};
    }

    bool readbackRgba(std::vector<std::uint8_t>& out, unsigned& w, unsigned& h) const override {
        if (gpu) return gpu->readbackRgba(out, w, h);
        if (software.pixels().empty()) return false;
        w = software.width();
        h = software.height();
        out.assign(software.pixels().begin(), software.pixels().end());
        for (size_t i = 0; i < out.size(); i += 4) std::swap(out[i], out[i + 2]);
        return true;
    }
};
} // namespace

std::unique_ptr<HybridPresenter> createPresenter(const NativeSurfaceHandle& handle,
                                                 RendererPolicy policy, Window* sink) {
    return std::make_unique<Hybrid>(handle, policy, sink);
}
} // namespace nuski::gpu
