// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/window/software_presenter.h>
#include <nuski/window/window.h>

#include <algorithm>
#include <cmath>
#include <mutex>
#include <optional>
#include <thread>
#include <unordered_map>
#include <utility>

namespace nuski::window {
namespace {

struct Surface {
    NativeSurfaceHandle handle;
    WeakRef<Window> owner;

    bool matches(const NativeSurfaceHandle& other) const noexcept {
        return handle.kind == other.kind && handle.display == other.display &&
               handle.surface == other.surface && handle.windowId == other.windowId;
    }
};

// Handles remain pure native PODs. Resolve once on the owning event thread so a
// stale presenter can never send a frame to a reused native handle.
thread_local std::vector<Surface> surfaces;

std::size_t defaultWorkerCount() noexcept {
    const unsigned hw = std::thread::hardware_concurrency();
    if (hw <= 1u) return 0;
    return static_cast<std::size_t>(std::min(hw, 8u) - 1u);
}

std::uint64_t mixToken(std::uint64_t h, std::uint64_t v) noexcept {
    h ^= v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
    h *= 0xbf58476d1ce4e5b9ull;
    h ^= h >> 31;
    return h;
}

std::uint64_t makeFrameToken(std::uint64_t generation, unsigned width, unsigned height,
                             gfx::Rgba8 clear, std::size_t primCount) noexcept {
    std::uint64_t h = 14695981039346656037ull;
    h = mixToken(h, generation);
    h = mixToken(h, (std::uint64_t(width) << 32) | height);
    h = mixToken(h, clear.pack());
    h = mixToken(h, static_cast<std::uint64_t>(primCount));
    return h == 0 ? 1ull : h;
}

class PauseRegistry {
public:
    void setPaused(const SoftwarePresenter* self, std::uint64_t lastDigest) {
        std::lock_guard<std::mutex> lock(mutex_);
        paused_[self] = lastDigest;
    }

    void clear(const SoftwarePresenter* self) {
        std::lock_guard<std::mutex> lock(mutex_);
        paused_.erase(self);
    }

    std::optional<std::uint64_t> pausedDigest(const SoftwarePresenter* self) const {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto it = paused_.find(self);
        if (it == paused_.end()) return std::nullopt;
        return it->second;
    }

private:
    mutable std::mutex mutex_;
    std::unordered_map<const SoftwarePresenter*, std::uint64_t> paused_;
};

PauseRegistry& pauseRegistry() {
    static PauseRegistry registry;
    return registry;
}

bool surfaceLive(bool headless, const WeakRef<Window>& owner) noexcept {
    if (headless) return true;
    bool open = false;
    owner.invoke([&](const Window& window) { open = !window.isClosed(); });
    return open;
}

PresentResult makePresentResult(bool ok, std::uint64_t digest) noexcept {
    return {ok, false, digest, ok ? PresentStatus::Ok : PresentStatus::Failed};
}

} // namespace

SoftwarePresenter::SoftwarePresenter(const NativeSurfaceHandle& handle, ThreadPool* pool)
    : headless_(handle.kind == SurfaceKind::Headless) {
    for (const auto& surface : surfaces) {
        if (surface.matches(handle)) owner_ = surface.owner;
    }
    if (pool != nullptr) {
        autoWorkers_ = false;
        activePool_ = pool;
        backend_.setThreadPool(pool);
    }
    resize(handle.widthPx, handle.heightPx, handle.scale);
}

SoftwarePresenter::~SoftwarePresenter() {
    pauseRegistry().clear(this);
    backend_.setThreadPool(nullptr);
    activePool_ = nullptr;
    ownedPool_.reset();
}

bool SoftwarePresenter::matchesTarget(std::uint32_t w, std::uint32_t h,
                                      gfx::FramebufferFormat fmt) const noexcept {
    return w == backend_.width() && h == backend_.height() &&
           fmt == backend_.format() && !backend_.pixels().empty();
}

void SoftwarePresenter::setThreadPool(ThreadPool* pool) noexcept {
    autoWorkers_ = false;
    ownedPool_.reset();
    activePool_ = pool;
    backend_.setThreadPool(pool);
}

void SoftwarePresenter::enableWorkerPool(std::size_t workerCount) {
    const std::size_t count = workerCount > 0 ? workerCount : defaultWorkerCount();
    autoWorkers_ = false;
    if (count == 0) {
        ownedPool_.reset();
        activePool_ = nullptr;
        backend_.setThreadPool(nullptr);
        return;
    }
    ownedPool_ = std::make_unique<ThreadPool>(count);
    activePool_ = ownedPool_.get();
    backend_.setThreadPool(activePool_);
}

void SoftwarePresenter::ensureWorkerPool() {
    if (!autoWorkers_ || activePool_ != nullptr) return;
    const unsigned tilesX = (backend_.width() + 63u) / 64u;
    const unsigned tilesY = (backend_.height() + 63u) / 64u;
    if (std::size_t(tilesX) * tilesY < 16u) return;
    const std::size_t count = defaultWorkerCount();
    if (count == 0) {
        autoWorkers_ = false;
        return;
    }
    ownedPool_ = std::make_unique<ThreadPool>(count);
    activePool_ = ownedPool_.get();
    backend_.setThreadPool(activePool_);
}

bool SoftwarePresenter::resize(std::uint32_t w, std::uint32_t h, float scale) {
    if (!std::isfinite(scale) || scale <= 0) return false;
    const auto fmt = headless_ ? gfx::FramebufferFormat::RGBA8 : gfx::FramebufferFormat::BGRA8;
    if (w == 0u && h == 0u) {
        const auto existing = pauseRegistry().pausedDigest(this);
        const std::uint64_t lastDigest =
            existing ? *existing : (eagerFrameDigest_ ? frameDigest() : frameToken_);
        pauseRegistry().setPaused(this, lastDigest);
        (void)backend_.resize(0u, 0u, fmt);
        digestValid_.store(false, std::memory_order_release);
        hasPresented_ = false;
        frameToken_ = lastDigest;
        return true;
    }
    pauseRegistry().clear(this);
    if (matchesTarget(w, h, fmt)) return true;
    const bool ok = backend_.resize(w, h, fmt);
    digestValid_.store(false, std::memory_order_release);
    hasPresented_ = false;
    frameToken_ = 0;
    return ok;
}

PresentResult SoftwarePresenter::present(const gfx::DrawList& list, gfx::SkylineAtlas& masks,
                                         gfx::SkylineAtlas& sprites, gfx::Rgba8 clear) {
    if (!surfaceLive(headless_, owner_)) return {};
    if (const auto pausedDigest = pauseRegistry().pausedDigest(this)) {
        return makePresentResult(true, *pausedDigest);
    }
    if (backend_.pixels().empty()) return {};
    ensureWorkerPool();
    backend_.renderIncremental(list, masks, sprites, clear);
    const auto damage = backend_.damagedRects();
    if (hasPresented_ && damage.empty()) {
        return makePresentResult(true, eagerFrameDigest_ ? frameDigest() : frameToken_);
    }
    digestValid_.store(false, std::memory_order_release);
    ++frameGeneration_;
    frameToken_ = makeFrameToken(frameGeneration_, backend_.width(), backend_.height(),
                                 clear, list.prims().size());
    bool ok = headless_;
    owner_.invoke([&](Window& window) {
        ok = window.commitSoftwarePixels(backend_.pixels(), backend_.width(), backend_.height(),
                                         damage);
    });
    if (ok) hasPresented_ = true;
    return makePresentResult(ok, eagerFrameDigest_ ? frameDigest() : frameToken_);
}

std::uint64_t SoftwarePresenter::frameDigest() const {
    if (backend_.pixels().empty()) return 0;
    if (digestValid_.load(std::memory_order_acquire)) {
        return cachedDigest_.load(std::memory_order_relaxed);
    }
    const std::uint64_t digest = backend_.frameDigest();
    cachedDigest_.store(digest, std::memory_order_relaxed);
    digestValid_.store(true, std::memory_order_release);
    return digest;
}

bool SoftwarePresenter::readbackRgba(std::vector<std::uint8_t>& out,
                                     std::uint32_t& w,
                                     std::uint32_t& h) const {
    w = backend_.width();
    h = backend_.height();
    const auto bytes = backend_.pixels();
    out.assign(bytes.begin(), bytes.end());
    if (backend_.format() == gfx::FramebufferFormat::BGRA8) {
        for (std::size_t i = 0; i < out.size(); i += 4) std::swap(out[i], out[i + 2]);
    }
    return !out.empty();
}

namespace detail {
void registerSurface(NativeSurfaceHandle handle, WeakRef<Window> owner) {
    std::erase_if(surfaces, [](const Surface& s) { return !s.owner.alive(); });
    surfaces.push_back({handle, owner});
}
} // namespace detail

std::unique_ptr<Presenter> createSoftwarePresenter(const NativeSurfaceHandle& handle) {
    return std::make_unique<SoftwarePresenter>(handle);
}

} // namespace nuski::window
