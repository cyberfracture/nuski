#ifdef __APPLE__
#include "nuski/gpu/gpu_presenter.h"
#import <AppKit/AppKit.h>
#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>
#include "ui_sdf_metallib.h"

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

struct Texture {
    id<MTLTexture> texture = nil;
    const gfx::SkylineAtlas* owner{};

    void update(id<MTLDevice> device, const detail::AtlasLayout& layout, MTLPixelFormat format) {
        bool fresh = texture.width != layout.size || texture.height != layout.height();
        if (fresh) {
            auto* desc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:format
                          width:layout.size height:layout.height() mipmapped:NO];
            desc.usage = MTLTextureUsageShaderRead;
            texture = [device newTextureWithDescriptor:desc];
            if (!texture) throw std::runtime_error("Metal atlas allocation failed");
        }
        for (unsigned page = 0; page < layout.atlas.pageCount(); ++page) {
            auto rect = layout.dirty(page, fresh || owner != &layout.atlas);
            if (rect.empty()) continue;
            auto region = MTLRegionMake2D(rect.x, page * layout.size + rect.y, rect.width, rect.height);
            [texture replaceRegion:region mipmapLevel:0 withBytes:layout.source(page, rect)
                       bytesPerRow:layout.stride(page)];
        }
        owner = &layout.atlas;
    }
};

struct MetalPresenter final : Presenter {
    id<MTLDevice> device = selectDevice();
    id<MTLCommandQueue> queue = nil;
    id<MTLRenderPipelineState> pipeline = nil;
    CAMetalLayer* layer = nil;
    NSView* view = nil;
    CALayer* previous = nil;
    bool wantedLayer{};
    Texture masks, sprites;
    id<MTLTexture> color = nil;
    id<MTLBuffer> readback = nil;
    unsigned width{}, height{}, pitch{};
    std::vector<std::uint8_t> pixels;

    ~MetalPresenter() override {
        if (view && view.layer == layer) {
            view.layer = previous;
            view.wantsLayer = wantedLayer;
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
        layer.device = device;
        layer.pixelFormat = MTLPixelFormatBGRA8Unorm;
        return layer != nil;
    }

    bool initialize(const NativeSurfaceHandle& h, bool offscreen) {
        queue = [device newCommandQueue];
        if (!queue || (!offscreen && !attach(h))) return false;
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
        return !h.widthPx || !h.heightPx || resize(h.widthPx, h.heightPx, h.scale);
    }

    bool resize(unsigned w, unsigned h, float scale) override {
        if (!detail::validSize(w, h)) return false;
        width = w;
        height = h;
        pixels.clear();
        if (layer) {
            layer.contentsScale = scale;
            layer.drawableSize = CGSizeMake(w, h);
            return true;
        }
        auto* desc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
                      width:w height:h mipmapped:NO];
        desc.storageMode = MTLStorageModePrivate;
        desc.usage = MTLTextureUsageRenderTarget;
        color = [device newTextureWithDescriptor:desc];
        pitch = (w * 4 + 255) & ~255u;
        readback = [device newBufferWithLength:NSUInteger(pitch) * h options:MTLResourceStorageModeShared];
        return color && readback;
    }

    template<class T> id<MTLBuffer> buffer(const std::vector<T>& items) {
        auto result = [device newBufferWithLength:std::max<size_t>(64, items.size() * sizeof(T))
                              options:MTLResourceStorageModeShared];
        if (!result) throw std::runtime_error("Metal buffer allocation failed");
        if (!items.empty()) std::memcpy(result.contents, items.data(), items.size() * sizeof(T));
        return result;
    }

    void draw(id<MTLCommandBuffer> cmd, id<MTLTexture> target, detail::Frame& frame, gfx::Rgba8 clear) {
        auto prims = buffer(frame.prims);
        auto clips = buffer(frame.clips);
        auto push = frame.push(width, height);
        auto* pass = [MTLRenderPassDescriptor renderPassDescriptor];
        auto* attachment = pass.colorAttachments[0];
        attachment.texture = target;
        attachment.loadAction = MTLLoadActionClear;
        attachment.storeAction = MTLStoreActionStore;
        auto c = clear.premultiply();
        attachment.clearColor = MTLClearColorMake(c.r / 255., c.g / 255., c.b / 255., c.a / 255.);
        auto encoder = [cmd renderCommandEncoderWithDescriptor:pass];
        if (!encoder) throw std::runtime_error("Metal encoder unavailable");
        [encoder setRenderPipelineState:pipeline];
        [encoder setVertexBuffer:prims offset:0 atIndex:0];
        [encoder setVertexBytes:&push length:sizeof(push) atIndex:4];
        [encoder setFragmentBuffer:prims offset:0 atIndex:0];
        [encoder setFragmentBuffer:clips offset:0 atIndex:1];
        [encoder setFragmentTexture:masks.texture atIndex:2];
        [encoder setFragmentTexture:sprites.texture atIndex:3];
        [encoder setFragmentBytes:&push length:sizeof(push) atIndex:4];
        [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:6
                  instanceCount:frame.prims.size()];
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

    PresentResult render(detail::Frame& frame, gfx::Rgba8 clear) {
        auto drawable = [layer nextDrawable];
        auto target = layer ? drawable.texture : color;
        if (!target) return {};
        masks.update(device, frame.masks, MTLPixelFormatR8Unorm);
        sprites.update(device, frame.sprites, MTLPixelFormatRGBA8Unorm);
        auto cmd = [queue commandBuffer];
        draw(cmd, target, frame, clear);
        if (drawable) [cmd presentDrawable:drawable];
        else copy(cmd);
        [cmd commit];
        [cmd waitUntilCompleted];
        if (cmd.status != MTLCommandBufferStatusCompleted) return {};
        frame.uploaded();
        if (layer) return {true, true, 0};
        pixels.resize(size_t(width) * height * 4);
        auto* bytes = static_cast<const std::uint8_t*>(readback.contents);
        for (unsigned y = 0; y < height; ++y)
            std::memcpy(pixels.data() + y * width * 4, bytes + y * pitch, width * 4);
        return {true, true, detail::digest(pixels)};
    }

    PresentResult present(const gfx::DrawList& list, gfx::SkylineAtlas& m, gfx::SkylineAtlas& s,
                          gfx::Rgba8 clear) override {
        @autoreleasepool {
            try {
                detail::Frame frame(list, m, s);
                return render(frame, clear);
            } catch (const std::exception&) {
                return {};
            }
        }
    }

    bool readbackRgba(std::vector<std::uint8_t>& out, unsigned& w, unsigned& h) const override {
        if (pixels.empty()) return false;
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
        return {true, device.name.UTF8String, isIntegratedDevice(device)};
    }
}

std::unique_ptr<Presenter> createGpuPresenter(const NativeSurfaceHandle& h, bool offscreen) {
    @autoreleasepool {
        auto gpu = std::make_unique<MetalPresenter>();
        if (!gpu->initialize(h, offscreen)) return {};
        return gpu;
    }
}
} // namespace nuski::gpu
#endif
