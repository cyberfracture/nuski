// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

namespace nuski::gpu::detail {
// Per render thread. A successful no-op, e.g. an occluded surface, is not a submission.
void beginGpuFrameSubmissionTracking() noexcept;
void markGpuFrameSubmitted() noexcept;
bool gpuFrameSubmitted() noexcept;
} // namespace nuski::gpu::detail
