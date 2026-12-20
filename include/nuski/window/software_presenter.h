// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include "nuski/core/thread_pool.h"
#include "nuski/core/weak_ref.h"
#include "nuski/gfx/software_backend.h"
#include "nuski/window/presenter.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

namespace nuski::window {

class Window;

class SoftwarePresenter final : public Presenter {
public:
    explicit SoftwarePresenter(const NativeSurfaceHandle& handle, ThreadPool* pool = nullptr);
    ~SoftwarePresenter() override;

    std::string_view backendName() const noexcept override { return "software"; }
    bool isGpu() const noexcept override { return false; }

    bool resize(std::uint32_t widthPx, std::uint32_t heightPx, float scale) override;
    PresentResult present(const gfx::DrawList& list, gfx::SkylineAtlas& masks,
                          gfx::SkylineAtlas& sprites, gfx::Rgba8 clearColor) override;
    bool readbackRgba(std::vector<std::uint8_t>& outRgba,
                      std::uint32_t& outWidth,
                      std::uint32_t& outHeight) const override;

    // Lazy FNV-1a digest over framebuffer bytes, computed only when requested and cached
    // until the next frame mutation or resize. Thread-safe for concurrent const calls.
    std::uint64_t frameDigest() const;
    bool hasCachedFrameDigest() const noexcept {
        return digestValid_.load(std::memory_order_acquire);
    }
    void setEagerFrameDigest(bool enabled) noexcept { eagerFrameDigest_ = enabled; }
    bool eagerFrameDigest() const noexcept { return eagerFrameDigest_; }

    // Connect an external ThreadPool (or nullptr to force single-threaded rendering),
    // or spawn an owned worker pool for multi-band tile rendering.
    void setThreadPool(ThreadPool* pool) noexcept;
    void enableWorkerPool(std::size_t workerCount = 0);
    bool hasThreadPool() const noexcept { return activePool_ != nullptr; }

    const gfx::SoftwareBackend& backend() const noexcept { return backend_; }
    std::span<const gfx::RectF> damagedRects() const noexcept { return backend_.damagedRects(); }

private:
    bool matchesTarget(std::uint32_t w, std::uint32_t h, gfx::FramebufferFormat fmt) const noexcept;
    void ensureWorkerPool();

    bool headless_{false};
    bool autoWorkers_{true};
    bool eagerFrameDigest_{false};
    bool hasPresented_{false};
    WeakRef<Window> owner_;
    std::unique_ptr<ThreadPool> ownedPool_;
    ThreadPool* activePool_{nullptr};
    gfx::SoftwareBackend backend_;
    std::uint64_t frameGeneration_{0};
    std::uint64_t frameToken_{0};
    mutable std::atomic<bool> digestValid_{false};
    mutable std::atomic<std::uint64_t> cachedDigest_{0};
};

} // namespace nuski::window
