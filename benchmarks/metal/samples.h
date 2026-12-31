// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#import <QuartzCore/QuartzCore.h>
#import <Metal/Metal.h>
#include "../desktop/cadence.h"
#include <atomic>
#include <cstdio>

namespace metal {
constexpr int count = desktop::total * int(desktop::counts.size());
struct Frame {
    double start{}, wait{}, submit{};
    std::atomic<double> gpu{-1}, shown{-1};
    unsigned solids{}, draws{};
};
// Keep completion storage alive through shutdown even on a failed or timed-out run.
inline Frame* frames = new Frame[count];
inline int position{}, startup{};
inline std::atomic<int> visible{}, discarded{};
inline bool invalid{};
inline unsigned drawables{}, width{}, height{};
inline NSString* deviceName;
inline void submitted(id<CAMetalDrawable> drawable, id<MTLCommandBuffer> command,
                      unsigned solids = 0, unsigned draws = 0) {
    if (position >= count) return;
    // Core Animation may retire dozens of drawables before the new layer
    // is visible. Require actual presentation before starting the 24 warmups.
    if (!visible.load()) {
        ++startup;
        [drawable addPresentedHandler:^(id<MTLDrawable> d) {
            if (d.presentedTime > 0) ++visible;
            else ++discarded;
        }];
        return;
    }
    const int index = position++;
    auto* layer = drawable.layer;
    if (!index) {
        drawables = unsigned(layer.maximumDrawableCount);
        width = unsigned(drawable.texture.width);
        height = unsigned(drawable.texture.height);
        deviceName = command.device.name;
    }
    invalid |= !layer.displaySyncEnabled || drawables != layer.maximumDrawableCount ||
               width != drawable.texture.width || height != drawable.texture.height ||
               ![deviceName isEqualToString:command.device.name];
    auto& frame = frames[index];
    frame.solids = solids;
    frame.draws = draws;
    [command addCompletedHandler:^(id<MTLCommandBuffer> b) {
        if (b.status == MTLCommandBufferStatusCompleted && b.GPUStartTime > 0)
            frames[index].gpu.store(b.GPUEndTime - b.GPUStartTime);
    }];
    [drawable addPresentedHandler:^(id<MTLDrawable> d) {
        frames[index].shown.store(d.presentedTime);
    }];
    frame.submit = CACurrentMediaTime();
}

inline bool report(unsigned expected, const char* version) {
    if (position != count || invalid || expected != drawables || !deviceName) return false;
    std::printf("METAL\t%s\t%s\t%u\t%u\t%u\n", version, deviceName.UTF8String, width, height, drawables);
    std::printf("STARTUP %d %d %d\n", startup, visible.load(), discarded.load());
    for (int i = 0; i < count; ++i) {
        auto& f = frames[i];
        std::printf("FRAME %d %.9f %.9f %.9f %.9f %.9f %u %u\n", i, f.start, f.wait, f.submit,
                    f.gpu.load(), f.shown.load(), f.solids, f.draws);
    }
    return true;
}
} // namespace metal
