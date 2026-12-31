// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/gpu/gpu_presenter.h>

namespace nuski::gpu::detail {
// Only the managed paint path may defer. An armed wait posts the next paint.
bool deferWindowFrame(HybridPresenter& presenter, Window& window);
bool deferGpuFrame(GpuBackend& presenter, Window& window);
// For diagnostics, identify the actual device without initializing a second one.
std::uint64_t windowAdapterId(const window::Presenter& presenter);
std::uint64_t gpuAdapterId(const GpuBackend& presenter);
} // namespace nuski::gpu::detail
