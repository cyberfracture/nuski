// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

// Private instrumentation for the opt-in Metal comparison build only.
// The probe attaches asynchronous device callbacks before commit.
#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>

namespace nuski::gpu::detail {
struct MetalProbe {
    bool reference{};
    void (*submit)(id<CAMetalDrawable>, id<MTLCommandBuffer>, unsigned, unsigned){};
};
inline thread_local MetalProbe metalProbe;
} // namespace nuski::gpu::detail
