// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "nuski/gpu/gpu_presenter.h"
#include "nuski/gfx/software_backend.h"
#include "nuski/window/window.h"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <map>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <utility>

namespace nuski::gpu {
namespace detail {

constexpr std::size_t kMaxClearEpochEntries = 1024;

struct ClearEpochTable {
    std::mutex mutex;
    std::uint64_t globalEpoch = 1;
    std::uint64_t nextEpoch = 1;
    std::map<std::pair<std::uint64_t, unsigned>, std::uint64_t> epochs;
};

static ClearEpochTable& clearEpochTable() {
    static ClearEpochTable table;
    return table;
}

static std::uint64_t currentClearEpoch(std::uint64_t atlasIdentity, unsigned page) {
    auto& table = clearEpochTable();
    std::scoped_lock lock(table.mutex);
    const auto it = table.epochs.find({atlasIdentity, page});
    return it == table.epochs.end() ? table.globalEpoch : it->second;
}

static void bumpClearEpoch(std::uint64_t atlasIdentity, unsigned page) {
    auto& table = clearEpochTable();
    std::scoped_lock lock(table.mutex);
    const std::pair<std::uint64_t, unsigned> key{atlasIdentity, page};
    if (auto it = table.epochs.find(key); it != table.epochs.end()) {
        it->second = ++table.nextEpoch;
        return;
    }
    if (table.epochs.size() >= kMaxClearEpochEntries) {
        table.epochs.clear();
        table.globalEpoch = ++table.nextEpoch;
    }
    table.epochs.emplace(key, ++table.nextEpoch);
}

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
    if (fresh || atlasIdentity != id || page >= epochs.size() || epochs[page] != epoch)
        return layout.dirty(page, true);
    if (serials[page] == layout.atlas.pageMutationSerial(page)) return {};
    const auto rect = layout.dirty(page, false);
    if (clearEpochs[page] == currentClearEpoch(id, page) && !rect.empty()) return rect;
    return layout.dirty(page, true);
}

void AtlasUploadTracker::markUploaded(const AtlasLayout& layout) {
    const auto id = layout.atlas.identity();
    const unsigned count = layout.atlas.pageCount();
    atlasIdentity = id;
    epochs.resize(count);
    serials.resize(count);
    clearEpochs.resize(count);
    for (unsigned i = 0; i < count; ++i) {
        epochs[i] = layout.atlas.pageEpoch(i);
        serials[i] = layout.atlas.pageMutationSerial(i);
        clearEpochs[i] = currentClearEpoch(id, i);
    }
}

static void pinImagePage(const gfx::DrawPrim& p, AtlasLayout& layout, std::uint64_t token) {
    if (p.atlas_page >= layout.atlas.pageCount())
        throw FrameUnsupportedError("invalid atlas page");
    if (!layout.atlas.pinPageForRead(p.atlas_page, token))
        throw FrameUnsupportedError("atlas read pin failed");
}

static void pinUsedPages(Frame& frame) {
    for (const auto& p : frame.prims) {
        if (p.kind == unsigned(gfx::PrimKind::GlyphMask)) pinImagePage(p, frame.masks, frame.token);
        if (p.kind == unsigned(gfx::PrimKind::SpriteRgba)) pinImagePage(p, frame.sprites, frame.token);
    }
}

static void packClips(Frame& frame, const gfx::DrawList& list) {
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
    : masks(m), sprites(s), prims(list.prims().begin(), list.prims().end()) {
    if (m.format() != gfx::AtlasFormat::R8 || s.format() != gfx::AtlasFormat::RGBA8)
        throw FrameUnsupportedError("invalid atlas format");
    packClips(*this, list);
    static std::atomic<std::uint64_t> next{1ull << 63};
    token = next++;
    try {
        pinUsedPages(*this);
    } catch (...) {
        m.releaseFrameFence(token);
        s.releaseFrameFence(token);
        token = 0;
        throw;
    }
}

Frame::~Frame() {
    if (!token) return;
    masks.atlas.releaseFrameFence(token);
    sprites.atlas.releaseFrameFence(token);
}

void Frame::uploaded() {
    for (auto* a : {&masks.atlas, &sprites.atlas}) {
        for (unsigned i = 0; i < a->pageCount(); ++i) {
            if (a->dirtyRect(i).empty()) continue;
            a->clearDirty(i);
            bumpClearEpoch(a->identity(), i);
        }
    }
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
        detail::beginGpuFrameSubmissionTracking();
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

std::unique_ptr<Presenter> createGpuPresenter(const NativeSurfaceHandle& handle, bool offscreen) {
    return detail::makeGpuBackend(handle, offscreen);
}

std::unique_ptr<HybridPresenter> createPresenter(const NativeSurfaceHandle& handle,
                                                 RendererPolicy policy, Window* sink) {
    return std::make_unique<Hybrid>(handle, policy, sink);
}
} // namespace nuski::gpu
