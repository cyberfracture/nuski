// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#ifdef __APPLE__
#include "nuski/gpu/gpu_presenter.h"
#include "submission.h"
#import <AppKit/AppKit.h>
#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>
#include "ui_sdf_metallib.h"
#include "frame_ring.h"
#include "metal_rects.h"
#ifdef NUSKI_METAL_PROBE
#include "metal_probe.h"
#endif
#include <chrono>

#include <atomic>
#include <cmath>
#include <cstring>
#include <stdexcept>

namespace nuski::gpu {

namespace {
bool isIntegratedDevice(id<MTLDevice> candidate) {
#if defined(__aarch64__) || defined(__arm64__)
    return candidate != nil;
#else
    return bool(candidate.lowPower);
#endif
}

id<MTLDevice> selectDevice() {
#if !defined(__aarch64__) && !defined(__arm64__)
    for (id<MTLDevice> candidate in MTLCopyAllDevices())
        if (isIntegratedDevice(candidate)) return candidate;
#endif
    return MTLCreateSystemDefaultDevice();
}

id<MTLLibrary> loadShaderLibrary(id<MTLDevice> device) {
#ifdef NUSKI_METAL_USE_SOURCE
    auto* src = [NSString stringWithUTF8String:ui_sdf_msl_source];
    return [device newLibraryWithSource:src options:nil error:nullptr];
#else
    auto data = dispatch_data_create(ui_sdf_metallib, ui_sdf_metallib_len,
                                     nullptr, DISPATCH_DATA_DESTRUCTOR_DEFAULT);
    return [device newLibraryWithData:data error:nullptr];
#endif
}

constexpr unsigned kBufferSlots = 2;
constexpr unsigned kMaxTextureDim = 16384;

// Before commit the caller owns the permit. Afterwards only the completion
// handler returns it, including when the GPU reports an error.
struct FramePermit {
    dispatch_semaphore_t sem;

    explicit FramePermit(dispatch_semaphore_t inflight) : sem(inflight) {
        dispatch_semaphore_wait(sem, DISPATCH_TIME_FOREVER);
    }
    FramePermit(const FramePermit&) = delete;
    FramePermit& operator=(const FramePermit&) = delete;
    ~FramePermit() {
        if (sem) dispatch_semaphore_signal(sem);
    }

    void commit(id<MTLCommandBuffer> cmd, std::atomic_bool* failed) {
        auto completion = sem;
        [cmd addCompletedHandler:^(id<MTLCommandBuffer> buffer) {
            if (buffer.status == MTLCommandBufferStatusError) failed->store(true);
            dispatch_semaphore_signal(completion);
        }];
        [cmd commit];
        sem = nil;
    }
};

// Only shared Metal buffers survive commit. Borrow the list during encoding.
struct MetalFrame : detail::FrameResources {
    std::span<const gfx::DrawPrim> prims;
    MetalFrame(const gfx::DrawList& list, gfx::SkylineAtlas& masks, gfx::SkylineAtlas& sprites)
        : FrameResources(list, masks, sprites), prims(list.prims()) {}
};

struct UploadBuffer {
    id<MTLBuffer> buffer = nil;
    size_t capacity{};

    void reserve(id<MTLDevice> device, size_t needed) {
        if (!buffer || needed > capacity) {
            buffer = [device newBufferWithLength:needed options:MTLResourceStorageModeShared];
            if (!buffer) throw std::runtime_error("Metal buffer allocation failed");
            capacity = needed;
        }
    }

    template<class Range> id<MTLBuffer> store(id<MTLDevice> device, const Range& items) {
        size_t bytes = items.size() * sizeof(items[0]);
        reserve(device, std::max<size_t>(64, bytes));
        if (bytes) std::memcpy(buffer.contents, items.data(), bytes);
        return buffer;
    }
};

struct Texture {
    struct Copy {
        unsigned page;
        gfx::AtlasRect rect;
        size_t pitch, offset;
    };

    id<MTLTexture> texture = nil;
    detail::AtlasUploadTracker tracker;
    std::vector<Copy> copies;

    bool ensure(id<MTLDevice> device, const detail::AtlasLayout& layout, MTLPixelFormat format,
                FrameRing<kBufferSlots>& ring) {
        if (texture && texture.width == layout.size && texture.arrayLength == layout.pages) return false;
        auto* desc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:format
                      width:layout.size height:layout.size mipmapped:NO];
        desc.textureType = MTLTextureType2DArray;
        desc.arrayLength = layout.pages;
        desc.usage = MTLTextureUsageShaderRead;
        desc.storageMode = MTLStorageModePrivate;
        auto next = [device newTextureWithDescriptor:desc];
        if (!next) throw std::runtime_error("Metal atlas allocation failed");
        if (texture) ring.retire(ring.index(), [old = texture] { (void)old; });
        texture = next;
        return true;
    }

    void stage(id<MTLDevice> device, const detail::AtlasLayout& layout, bool fresh,
               UploadBuffer& staging) {
        copies.clear();
        size_t total = 0;
        const size_t channels = size_t(layout.atlas.format());
        for (unsigned page = 0; page < layout.atlas.pageCount(); ++page) {
            auto rect = tracker.dirtyForPage(layout, page, fresh);
            if (rect.empty()) continue;
            size_t pitch = (rect.width * channels + 255) & ~size_t(255);
            copies.push_back({page, rect, pitch, total});
            total += pitch * rect.height;
        }
        if (!total) return;
        staging.reserve(device, total);
        auto* bytes = static_cast<std::uint8_t*>(staging.buffer.contents);
        for (const auto& c : copies) {
            auto* src = layout.source(c.page, c.rect);
            for (unsigned y = 0; y < c.rect.height; ++y)
                std::memcpy(bytes + c.offset + y * c.pitch, src + y * layout.stride(c.page),
                            c.rect.width * channels);
        }
    }

    void upload(id<MTLBlitCommandEncoder> encoder, id<MTLBuffer> staging) {
        for (const auto& c : copies) {
            const auto r = c.rect;
            [encoder copyFromBuffer:staging sourceOffset:c.offset sourceBytesPerRow:c.pitch
                      sourceBytesPerImage:c.pitch * r.height sourceSize:MTLSizeMake(r.width, r.height, 1)
                      toTexture:texture destinationSlice:c.page destinationLevel:0
                      destinationOrigin:MTLOriginMake(r.x, r.y, 0)];
        }
    }
};

struct MetalPresenter final : detail::GpuBackend {
    id<MTLDevice> device = selectDevice();
    id<MTLCommandQueue> queue = nil;
    id<MTLRenderPipelineState> pipeline = nil, solidPipeline = nil;
    detail::MetalDrawPlan plan;
    UploadBuffer solidBuffers[kBufferSlots];
    CAMetalLayer* layer = nil;
    NSView* view = nil;
    CALayer* previous = nil;
    bool wantedLayer{};
    Texture masks, sprites;
    UploadBuffer primBuffers[kBufferSlots];
    UploadBuffer clipBuffers[kBufferSlots];
    UploadBuffer maskStaging[kBufferSlots], spriteStaging[kBufferSlots];
    dispatch_semaphore_t slotReady[kBufferSlots]{};
    FrameRing<kBufferSlots> ring;
    std::uint64_t serial{};
    id<MTLTexture> color = nil;
    id<MTLBuffer> readback = nil;
    unsigned width{}, height{}, pitch{};
    float currentScale{};
    bool paused{};
    std::atomic_bool failed{};
    std::vector<std::uint8_t> pixels;

    MetalPresenter() {
        for (auto& sem : slotReady) sem = dispatch_semaphore_create(1);
    }

    void drainAll() {
        for (unsigned i = 0; i < kBufferSlots; ++i) {
            if (slotReady[i]) dispatch_semaphore_wait(slotReady[i], DISPATCH_TIME_FOREVER);
        }
        ring.drainAll();
        for (unsigned i = 0; i < kBufferSlots; ++i) {
            if (slotReady[i]) dispatch_semaphore_signal(slotReady[i]);
        }
    }

    ~MetalPresenter() override {
        drainAll();
        if (view && view.layer == layer) {
            view.layer = previous;
            view.wantsLayer = wantedLayer;
        } else if (layer && !view) {
            layer.hidden = YES;
        }
    }

    std::string_view backendName() const noexcept override { return "Metal"; }
    bool isGpu() const noexcept override { return true; }

    bool attach(const NativeSurfaceHandle& h) {
        if (h.kind != window::SurfaceKind::Cocoa || !h.surface) return false;
        id target = (__bridge id)h.surface;
        if ([target isKindOfClass:[CAMetalLayer class]]) layer = target;
        else if ([target isKindOfClass:[NSView class]]) {
            view = target;
            previous = view.layer;
            wantedLayer = view.wantsLayer;
            layer = [CAMetalLayer layer];
            view.wantsLayer = YES;
            view.layer = layer;
        }
        if (!layer) return false;
        layer.device = device;
        layer.pixelFormat = MTLPixelFormatBGRA8Unorm;
        if (CGColorSpaceRef srgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB)) {
            layer.colorspace = srgb;
            CGColorSpaceRelease(srgb);
        }
        return true;
    }

    bool semaphoresReady() const {
        for (const auto& sem : slotReady) {
            if (!sem) return false;
        }
        return true;
    }

    bool createPipeline() {
        id<MTLLibrary> library = loadShaderLibrary(device);
        if (!library) return false;
        auto* desc = [MTLRenderPipelineDescriptor new];
        desc.vertexFunction = [library newFunctionWithName:@"vsMain"];
        desc.fragmentFunction = [library newFunctionWithName:@"psMain"];
        auto* attachment = desc.colorAttachments[0];
        attachment.pixelFormat = layer ? layer.pixelFormat : MTLPixelFormatRGBA8Unorm;
        attachment.blendingEnabled = YES;
        attachment.sourceRGBBlendFactor = attachment.sourceAlphaBlendFactor = MTLBlendFactorOne;
        attachment.destinationRGBBlendFactor = attachment.destinationAlphaBlendFactor =
            MTLBlendFactorOneMinusSourceAlpha;
        pipeline = [device newRenderPipelineStateWithDescriptor:desc error:nullptr];
        if (!pipeline) return false;
        desc.vertexFunction = [library newFunctionWithName:@"vsSolid"];
        desc.fragmentFunction = [library newFunctionWithName:@"psSolid"];
        attachment.blendingEnabled = NO;
        if (desc.vertexFunction && desc.fragmentFunction)
            solidPipeline = [device newRenderPipelineStateWithDescriptor:desc error:nullptr];
        return true;
    }

    bool initialize(const NativeSurfaceHandle& h, bool offscreen) {
        if (!device || !semaphoresReady()) return false;
        queue = [device newCommandQueue];
        if (!queue || (!offscreen && !attach(h))) return false;
        if (!createPipeline()) return false;
        if (!h.widthPx || !h.heightPx) {
            paused = true;
            return true;
        }
        return resize(h.widthPx, h.heightPx, h.scale);
    }

    static bool validDimensions(unsigned w, unsigned h) {
        return detail::validSize(w, h) && w <= kMaxTextureDim && h <= kMaxTextureDim;
    }

    static bool validScale(float scale) {
        return scale > 0.0f && std::isfinite(scale);
    }

    bool sameTarget(unsigned w, unsigned h, float scale) const {
        if (paused || width != w || height != h) return false;
        return layer ? currentScale == scale : (color && readback);
    }

    bool recreateOffscreen(unsigned w, unsigned h) {
        drainAll();
        auto* desc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
                      width:w height:h mipmapped:NO];
        desc.storageMode = MTLStorageModePrivate;
        desc.usage = MTLTextureUsageRenderTarget;
        color = [device newTextureWithDescriptor:desc];
        pitch = (w * 4 + 255) & ~255u;
        readback = [device newBufferWithLength:NSUInteger(pitch) * h options:MTLResourceStorageModeShared];
        return color && readback;
    }

    bool resize(unsigned w, unsigned h, float scale) override {
        if (failed || !validScale(scale)) return false;
        if (w == 0 || h == 0) {
            paused = true;
            width = 0;
            height = 0;
            currentScale = scale;
            pixels.clear();
            return true;
        }
        if (!validDimensions(w, h)) return false;
        if (sameTarget(w, h, scale)) return true;
        @autoreleasepool {
            paused = false;
            width = w;
            height = h;
            currentScale = scale;
            pixels.clear();
            if (layer) {
                layer.contentsScale = scale;
                layer.drawableSize = CGSizeMake(w, h);
                return true;
            }
            return recreateOffscreen(w, h);
        }
    }

    void uploadAtlases(id<MTLCommandBuffer> cmd, const MetalFrame& frame) {
        const auto slot = ring.index();
        bool newMask = masks.ensure(device, frame.masks, MTLPixelFormatR8Unorm, ring);
        bool newSprite = sprites.ensure(device, frame.sprites, MTLPixelFormatRGBA8Unorm, ring);
        masks.stage(device, frame.masks, newMask, maskStaging[slot]);
        sprites.stage(device, frame.sprites, newSprite, spriteStaging[slot]);
        if (masks.copies.empty() && sprites.copies.empty()) return;
        auto encoder = [cmd blitCommandEncoder];
        if (!encoder) throw std::runtime_error("Metal upload encoder unavailable");
        masks.upload(encoder, maskStaging[slot].buffer);
        sprites.upload(encoder, spriteStaging[slot].buffer);
        [encoder endEncoding];
    }

    void bindSdf(id<MTLRenderCommandEncoder> encoder, const MetalFrame& frame) {
        const auto slot = ring.index();
        auto prims = primBuffers[slot].buffer;
        auto clips = clipBuffers[slot].buffer;
        [encoder setVertexBuffer:clips offset:0 atIndex:1];
        [encoder setFragmentBuffer:prims offset:0 atIndex:0];
        [encoder setFragmentBuffer:clips offset:0 atIndex:1];
        [encoder setFragmentTexture:masks.texture atIndex:2];
        [encoder setFragmentTexture:sprites.texture atIndex:3];
        auto push = frame.push(width, height);
        [encoder setFragmentBytes:&push length:sizeof(push) atIndex:4];
    }

    void encodeBatches(id<MTLRenderCommandEncoder> encoder, const MetalFrame& frame) {
        const auto slot = ring.index();
        if (plan.needsSdf) bindSdf(encoder, frame);
        auto push = frame.push(width, height);
        [encoder setVertexBytes:&push length:sizeof(push) atIndex:4];
        for (const auto& batch : plan.draws) {
            auto buffer = batch.solid ? solidBuffers[slot].buffer : primBuffers[slot].buffer;
            [encoder setRenderPipelineState:(batch.solid ? solidPipeline : pipeline)];
            [encoder setVertexBuffer:buffer offset:0 atIndex:0];
            auto type = batch.solid ? MTLPrimitiveTypeTriangleStrip : MTLPrimitiveTypeTriangle;
            [encoder drawPrimitives:type vertexStart:0 vertexCount:(batch.solid ? 4 : 6)
                      instanceCount:batch.count baseInstance:batch.first];
        }
    }

    // Finish reading the hot draw list before the UI thread can block on a drawable.
    // The slot permit covers these writes even if drawable acquisition later fails.
    void prepareGeometry(const MetalFrame& frame, gfx::Rgba8 clear) {
        bool optimize = solidPipeline != nil;
#ifdef NUSKI_METAL_PROBE
        optimize = optimize && !detail::metalProbe.reference;
#endif
        plan.build(frame.prims, frame.clips, width, height, clear, optimize);
        const auto slot = ring.index();
        if (plan.needsSdf) {
            primBuffers[slot].store(device, frame.prims);
            clipBuffers[slot].store(device, frame.clips);
        }
        if (!plan.solids.empty()) solidBuffers[slot].store(device, plan.solids);
    }

    void draw(id<MTLCommandBuffer> cmd, id<MTLTexture> target, const MetalFrame& frame) {
        auto* pass = [MTLRenderPassDescriptor renderPassDescriptor];
        auto* attachment = pass.colorAttachments[0];
        attachment.texture = target;
        attachment.loadAction = MTLLoadActionClear;
        attachment.storeAction = MTLStoreActionStore;
        auto c = plan.clear.premultiply();
        attachment.clearColor = MTLClearColorMake(c.r / 255., c.g / 255., c.b / 255., c.a / 255.);
        auto encoder = [cmd renderCommandEncoderWithDescriptor:pass];
        if (!encoder) throw std::runtime_error("Metal encoder unavailable");
        encodeBatches(encoder, frame);
        [encoder endEncoding];
    }

    void copy(id<MTLCommandBuffer> cmd) {
        auto encoder = [cmd blitCommandEncoder];
        if (!encoder) throw std::runtime_error("Metal copy encoder unavailable");
        [encoder copyFromTexture:color sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0,0,0)
                  sourceSize:MTLSizeMake(width,height,1) toBuffer:readback destinationOffset:0
                  destinationBytesPerRow:pitch destinationBytesPerImage:NSUInteger(pitch) * height];
        [encoder endEncoding];
    }

    void copyOffscreenReadback() {
        pixels.resize(size_t(width) * height * 4);
        auto* bytes = static_cast<const std::uint8_t*>(readback.contents);
        for (unsigned y = 0; y < height; ++y)
            std::memcpy(pixels.data() + y * width * 4, bytes + y * pitch, width * 4);
    }

    PresentResult finalizeFrame(id<MTLCommandBuffer> cmd, MetalFrame& frame) {
        if (!layer) {
            [cmd waitUntilCompleted];
            if (cmd.status != MTLCommandBufferStatusCompleted) {
                failed = true;
                return {false, false, 0, PresentStatus::Failed};
            }
        }
        frame.uploaded();
        masks.tracker.markUploaded(frame.masks);
        sprites.tracker.markUploaded(frame.sprites);
        if (layer) {
            layer.hidden = NO;
            return {true, true, 0};
        }
        copyOffscreenReadback();
        return {true, true, eagerDigest ? readbackDigest() : 0};
    }

    id<CAMetalDrawable> acquireDrawable(bool& skipped) {
        skipped = false;
        if (!layer) return nil;
        id<CAMetalDrawable> drawable = [layer nextDrawable];
        skipped = !drawable || !drawable.texture;
        return skipped ? nil : drawable;
    }

    id<MTLTexture> targetForDrawable(id<CAMetalDrawable> drawable) const {
        return layer ? drawable.texture : color;
    }

    void encodeFrame(id<MTLCommandBuffer> cmd, id<MTLTexture> target, MetalFrame& frame,
                     id<CAMetalDrawable> drawable) {
        uploadAtlases(cmd, frame);
        draw(cmd, target, frame);
        if (drawable) [cmd presentDrawable:drawable];
        else copy(cmd);
    }

    PresentResult submitFrame(MetalFrame& frame, id<MTLTexture> target,
                              id<CAMetalDrawable> drawable, FramePermit& permit) {
        auto submission = ring.acquire();
        auto cmd = [queue commandBuffer];
        if (!cmd) throw std::runtime_error("Metal command buffer unavailable");
        encodeFrame(cmd, target, frame, drawable);
#ifdef NUSKI_METAL_PROBE
        if (drawable && detail::metalProbe.submit)
            detail::metalProbe.submit(drawable, cmd, unsigned(plan.solids.size()), unsigned(plan.draws.size()));
#endif
        permit.commit(cmd, &failed);
        detail::markGpuFrameSubmitted();
        submission.commit(++serial);
        return finalizeFrame(cmd, frame);
    }

    PresentResult render(MetalFrame& frame, gfx::Rgba8 clear) {
        const auto slot = ring.index();
        FramePermit permit(slotReady[slot]);
        if (failed) return {false, false, 0, PresentStatus::Failed};
        prepareGeometry(frame, clear);
        bool skipped = false;
        using Clock = std::chrono::steady_clock;
        const auto start = Clock::now();
        id<CAMetalDrawable> drawable = acquireDrawable(skipped);
        const auto wait = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start);
        if (skipped) return {true, true, 0, PresentStatus::Ok};
        id<MTLTexture> target = targetForDrawable(drawable);
        if (!target) return {false, false, 0, PresentStatus::Failed};
        auto result = submitFrame(frame, target, drawable, permit);
        if (drawable && result.ok) result.drawableWaitNs = std::uint64_t(wait.count());
        return result;
    }

    PresentResult present(const gfx::DrawList& list, gfx::SkylineAtlas& m, gfx::SkylineAtlas& s,
                          gfx::Rgba8 clear) override {
        detail::beginGpuFrameSubmissionTracking();
        if (failed) return {false, false, 0, PresentStatus::Failed};
        if (paused || width == 0 || height == 0) return {true, true, 0, PresentStatus::Ok};
        @autoreleasepool {
            try {
                MetalFrame frame(list, m, s);
                return render(frame, clear);
            } catch (const detail::FrameUnsupportedError&) {
                if (layer) layer.hidden = YES;
                return {false, false, 0, PresentStatus::FrameUnsupported};
            } catch (const std::exception&) {
                failed = true;
                return {false, false, 0, PresentStatus::Failed};
            }
        }
    }

    std::uint64_t readbackDigest() const override {
        return failed || pixels.empty() ? 0 : detail::digest(pixels);
    }

    bool readbackRgba(std::vector<std::uint8_t>& out, unsigned& w, unsigned& h) const override {
        if (failed || pixels.empty()) return false;
        out = pixels;
        w = width;
        h = height;
        return true;
    }
};
} // namespace

GpuInfo queryGpuInfo() {
    @autoreleasepool {
        auto device = selectDevice();
        if (!device) return {};
        const char* name = device.name ? device.name.UTF8String : nullptr;
        return {true, name ? name : "", isIntegratedDevice(device)};
    }
}

std::unique_ptr<detail::GpuBackend> detail::makeGpuBackend(const NativeSurfaceHandle& h,
                                                           bool offscreen) {
    @autoreleasepool {
        auto gpu = std::make_unique<MetalPresenter>();
        if (!gpu->initialize(h, offscreen)) return {};
        return gpu;
    }
}
} // namespace nuski::gpu
#endif
