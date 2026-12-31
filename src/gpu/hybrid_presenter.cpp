// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "nuski/gpu/gpu_presenter.h"
#include "submission.h"
#ifdef _WIN32
#include "win32_pacing.h"
#endif
#include "nuski/gfx/software_backend.h"
#include "nuski/window/window.h"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <optional>
#include <stdexcept>
#include <utility>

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

namespace {
thread_local bool gpuFrameWasSubmitted{};
} // namespace

void beginGpuFrameSubmissionTracking() noexcept {
    gpuFrameWasSubmitted = false;
}

void markGpuFrameSubmitted() noexcept {
    gpuFrameWasSubmitted = true;
}

bool gpuFrameSubmitted() noexcept {
    return gpuFrameWasSubmitted;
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

gfx::AtlasRect AtlasUploadTracker::dirtyForPage(const AtlasLayout& layout, unsigned page,
                                                bool fresh) const {
    const auto id = layout.atlas.identity();
    const auto epoch = layout.atlas.pageEpoch(page);
    if (fresh || atlasIdentity != id || page >= epochs.size() || epochs[page] != epoch ||
        page >= sizes.size() || sizes[page] != layout.atlas.pageSize(page) || page >= serials.size())
        return layout.dirty(page, true);
    return layout.atlas.dirtyRectSince(page, serials[page]);
}

void AtlasUploadTracker::markUploaded(const AtlasLayout& layout) {
    const auto id = layout.atlas.identity();
    const unsigned count = layout.atlas.pageCount();
    atlasIdentity = id;
    epochs.resize(count);
    serials.resize(count);
    clearEpochs.resize(count);
    sizes.resize(count);
    for (unsigned i = 0; i < count; ++i) {
        epochs[i] = layout.atlas.pageEpoch(i);
        serials[i] = layout.atlas.pageMutationSerial(i);
        sizes[i] = layout.atlas.pageSize(i);
    }
}

static void pinImagePage(const gfx::DrawPrim& p, AtlasLayout& layout, std::uint64_t token) {
    if (p.atlas_page >= layout.atlas.pageCount())
        throw FrameUnsupportedError("invalid atlas page");
    if (!layout.atlas.pinPageForRead(p.atlas_page, token))
        throw FrameUnsupportedError("atlas read pin failed");
}

static void pinUsedPages(FrameResources& frame, std::span<const gfx::DrawPrim> prims) {
    for (const auto& p : prims) {
        if (p.kind == unsigned(gfx::PrimKind::GlyphMask)) pinImagePage(p, frame.masks, frame.token);
        if (p.kind == unsigned(gfx::PrimKind::SpriteRgba)) pinImagePage(p, frame.sprites, frame.token);
    }
}

static void packClips(FrameResources& frame, const gfx::DrawList& list) {
    frame.clips.reserve(list.clips().size());
    std::vector<unsigned> depths(list.clips().size());
    for (std::size_t i = 0; i < list.clips().size(); ++i) {
        auto parent = list.clipParents()[i];
        if (i) depths[i] = depths[parent] + 1;
        // All three fragment shaders bound their parent traversal to 16.
        if (depths[i] > 16) throw FrameUnsupportedError("clip depth requires software");
        frame.clips.push_back({list.clips()[i], parent, {}});
    }
}

Frame::Frame(const gfx::DrawList& list, gfx::SkylineAtlas& m, gfx::SkylineAtlas& s)
    : FrameResources(list, m, s), prims(list.prims().begin(), list.prims().end()) {}

FrameResources::FrameResources(const gfx::DrawList& list, gfx::SkylineAtlas& m, gfx::SkylineAtlas& s)
    : masks(m), sprites(s) {
    if (m.format() != gfx::AtlasFormat::R8 || s.format() != gfx::AtlasFormat::RGBA8)
        throw FrameUnsupportedError("invalid atlas format");
    packClips(*this, list);
    static std::atomic<std::uint64_t> next{1ull << 63};
    token = next++;
    try {
        pinUsedPages(*this, list.prims());
    } catch (...) {
        m.releaseFrameFence(token);
        s.releaseFrameFence(token);
        token = 0;
        throw;
    }
}

FrameResources::~FrameResources() {
    if (!token) return;
    masks.atlas.releaseFrameFence(token);
    sprites.atlas.releaseFrameFence(token);
}

void FrameResources::uploaded() {
    for (auto* a : {&masks.atlas, &sprites.atlas}) {
        for (unsigned i = 0; i < a->pageCount(); ++i) {
            if (a->dirtyRect(i).empty()) continue;
            a->clearDirty(i);
        }
    }
}

Push FrameResources::push(unsigned width, unsigned height) const {
    return {float(width), float(height), masks.scale(), sprites.scale()};
}
} // namespace detail

namespace {
class Hybrid final : public HybridPresenter {
    NativeSurfaceHandle handle;
    RendererPolicy policy;
    Window* sink;
    gfx::SoftwareBackend software;
    std::unique_ptr<detail::GpuBackend> gpu;
    mutable std::optional<std::uint64_t> digest;
    bool lastUsedGpu{};
    bool softwareStale{};
    bool paused{};

    bool commitSoftwareFrame() {
        if (!sink) return true;
        if (handle.kind == window::SurfaceKind::Cocoa ||
            handle.kind == window::SurfaceKind::Xcb ||
            handle.kind == window::SurfaceKind::Win32) {
            return sink->commitSoftwarePixels(software.pixels(), handle.widthPx, handle.heightPx);
        }
        return sink->commitSoftwarePixels(software.pixels(), handle.widthPx, handle.heightPx,
                                          software.damagedRects());
    }

    PresentResult presentSoftware(const gfx::DrawList& list, gfx::SkylineAtlas& masks,
                                  gfx::SkylineAtlas& sprites, gfx::Rgba8 clear) {
        const bool fullRedraw = lastUsedGpu || softwareStale;
        lastUsedGpu = false;
        softwareStale = true;
        if (!software.resize(handle.widthPx, handle.heightPx))
            return {false, false, 0, PresentStatus::Failed};
        if (fullRedraw) {
            software.render(list, masks, sprites, clear);
        } else {
            software.renderIncremental(list, masks, sprites, clear);
        }
        const bool ok = commitSoftwareFrame();
        if (ok) softwareStale = false;
        return {ok, false, 0, ok ? PresentStatus::Ok : PresentStatus::Failed};
    }

public:
    Hybrid(NativeSurfaceHandle h, RendererPolicy p, Window* w)
        : handle(h), policy(p), sink(w), paused(h.widthPx == 0 || h.heightPx == 0) {
        if (policy == RendererPolicy::GpuFirst) upgradeToGpu();
    }

    void setSoftwareThreadPool(ThreadPool* pool) noexcept override {
        software.setThreadPool(pool);
    }

    bool upgradeToGpu() override {
        if (policy == RendererPolicy::Software) return false;
        if (!gpu) {
            gpu = detail::makeGpuBackend(handle, handle.kind == window::SurfaceKind::Headless);
            if (gpu) gpu->eagerDigest = false;
        }
        return bool(gpu);
    }

    std::uint64_t frameDigest() const override {
        if (!digest) {
            if (lastUsedGpu && gpu) digest = gpu->readbackDigest();
            else if (!software.pixels().empty()) digest = software.frameDigest();
        }
        return digest.value_or(0);
    }

#ifdef _WIN32
    bool deferFrame(Window& window) {
        return gpu && detail::deferGpuFrame(*gpu, window);
    }
    std::uint64_t adapterId() const {
        return gpu ? detail::gpuAdapterId(*gpu) : 0;
    }
#endif
    bool isGpu() const noexcept override { return bool(gpu); }
    std::string_view backendName() const noexcept override {
        return gpu ? gpu->backendName() : "Software";
    }

    static bool validHybridExtent(unsigned w, unsigned h, bool hasGpu) noexcept {
        return detail::validSize(w, h) && (!hasGpu || (w <= 16384u && h <= 16384u));
    }

    bool resize(unsigned w, unsigned h, float scale) override {
        if (w == 0 || h == 0) {
            digest.reset();
            handle.widthPx = w;
            handle.heightPx = h;
            handle.scale = scale;
            paused = true;
            if (gpu) (void)gpu->resize(0, 0, scale);
            return true;
        }
        if (!validHybridExtent(w, h, bool(gpu))) return false;
        digest.reset();
        handle.widthPx = w;
        handle.heightPx = h;
        handle.scale = scale;
        if (paused) softwareStale = true;
        paused = false;
        if (gpu && !gpu->resize(w, h, scale)) gpu.reset();
        if (!gpu) lastUsedGpu = false;
        return gpu || software.resize(w, h);
    }

    void noteGpuPresented() {
        if (!detail::gpuFrameSubmitted()) return;
        if (sink && !lastUsedGpu) sink->discardPendingSoftwarePixels();
        lastUsedGpu = true;
        softwareStale = true;
    }

    std::optional<PresentResult> tryPresentGpu(const gfx::DrawList& list, gfx::SkylineAtlas& masks,
                                               gfx::SkylineAtlas& sprites, gfx::Rgba8 clear) {
        if (!gpu) return std::nullopt;
        auto result = gpu->present(list, masks, sprites, clear);
        if (result.ok) {
            noteGpuPresented();
            return result;
        }
        if (result.status != PresentStatus::FrameUnsupported) gpu.reset();
        return std::nullopt;
    }

    PresentResult present(const gfx::DrawList& list, gfx::SkylineAtlas& masks,
                          gfx::SkylineAtlas& sprites, gfx::Rgba8 clear) override {
        detail::beginGpuFrameSubmissionTracking();
        digest.reset();
        if (paused || handle.widthPx == 0 || handle.heightPx == 0) {
            return {true, isGpu(), 0, PresentStatus::Ok};
        }
        if (auto result = tryPresentGpu(list, masks, sprites, clear)) return *result;
        return presentSoftware(list, masks, sprites, clear);
    }

    bool readbackRgba(std::vector<std::uint8_t>& out, unsigned& w, unsigned& h) const override {
        if (lastUsedGpu && gpu) return gpu->readbackRgba(out, w, h);
        if (software.pixels().empty()) return false;
        w = software.width();
        h = software.height();
        out.assign(software.pixels().begin(), software.pixels().end());
        for (size_t i = 0; i < out.size(); i += 4) std::swap(out[i], out[i + 2]);
        return true;
    }
};
} // namespace

#ifdef _WIN32
bool detail::deferWindowFrame(HybridPresenter& presenter, Window& window) {
    auto* hybrid = dynamic_cast<Hybrid*>(&presenter);
    return hybrid && hybrid->deferFrame(window);
}

std::uint64_t detail::windowAdapterId(const window::Presenter& presenter) {
    const auto* hybrid = dynamic_cast<const Hybrid*>(&presenter);
    return hybrid ? hybrid->adapterId() : 0;
}
#endif

std::unique_ptr<Presenter> createGpuPresenter(const NativeSurfaceHandle& handle, bool offscreen) {
    return detail::makeGpuBackend(handle, offscreen);
}

std::unique_ptr<HybridPresenter> createPresenter(const NativeSurfaceHandle& handle,
                                                 RendererPolicy policy, Window* sink) {
    return std::make_unique<Hybrid>(handle, policy, sink);
}
} // namespace nuski::gpu
