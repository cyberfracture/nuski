#include "nuski/gpu/gpu_presenter.h"
#include "nuski/gfx/painter.h"
#include "nuski/gfx/software_backend.h"

#include <cstdio>
#include <cstdlib>

namespace {
using namespace nuski;
using namespace nuski::gfx;
constexpr unsigned width = 256, height = 192;
constexpr Rgba8 clear{17, 34, 51, 255};

void require(bool condition, const char* message) {
    if (condition) return;
    std::fprintf(stderr, "%s\n", message);
    std::exit(1);
}

struct Scene {
    DrawList list;
    SkylineAtlas masks{AtlasFormat::R8}, sprites{AtlasFormat::RGBA8};
    AtlasRegion glyph{}, sprite{};

    void textures(unsigned phase) {
        std::vector<std::uint8_t> coverage, colors;
        for (unsigned y = 0; y < 32; ++y) {
            for (unsigned x = 0; x < 32; ++x) {
                coverage.push_back(std::uint8_t((x * 7 + y * 3 + phase) % 256));
                colors.insert(colors.end(), {std::uint8_t(x * 6), std::uint8_t(y * 6),
                                             std::uint8_t(180 - phase), 224});
            }
        }
        require(masks.write(glyph, coverage), "mask upload or frame fence release failed");
        require(sprites.write(sprite, colors), "sprite upload or frame fence release failed");
    }

    Scene() {
        glyph = masks.allocate(32, 32).value();
        sprite = sprites.allocate(32, 32).value();
        textures(0);
        Painter painter(list);
        constexpr CornerRadii corners{20, 16, 12, 8};
        constexpr RectF box{24, 20, 208, 148};
        painter.drawShadow(box, corners, {1, 4}, 5, {0, 0, 0, 160});
        DrawPrim gradient{24, 20, 232, 168, 20, 16, 12, 8};
        gradient.flags = VerticalGradient;
        gradient.fill_rgba = Rgba8{32, 80, 120, 255}.pack();
        gradient.aux_rgba = Rgba8{96, 144, 184, 255}.pack();
        list.append(gradient);
        painter.strokeRoundedRect(box, corners, 3, {244, 164, 24, 255});
        painter.pushClip({38, 36, 180, 112}, CornerRadii::uniform(26));
        painter.pushClip({42, 34, 168, 116}, {8, 38, 32, 8});
        painter.fillRoundedRect({34, 30, 190, 130}, {}, {32, 32, 32, 255});
        painter.drawGlyph({64, 56, 32, 32}, glyph, {220, 196, 140, 255}, Bilinear | StemDarkening);
        painter.drawSprite({136, 56, 32, 32}, sprite);
        painter.drawCapsule({36, 136}, {224, 110}, 7.5f, {92, 200, 160, 255});
        painter.popClip();
        painter.popClip();
    }
};

window::NativeSurfaceHandle headless() {
    window::NativeSurfaceHandle h;
    h.widthPx = width;
    h.heightPx = height;
    return h;
}

void hybrid(window::RendererPolicy policy, Scene& scene) {
    auto presenter = gpu::createPresenter(headless(), policy);
    require(!presenter->isGpu(), "eager GPU startup");
    if (policy == window::RendererPolicy::Software)
        require(!presenter->upgradeToGpu(), "software policy allowed GPU upgrade");
    auto result = presenter->present(scene.list, scene.masks, scene.sprites, clear);
    require(result.ok && !result.usedGpu, "software frame zero failed");
    SoftwareBackend reference;
    require(reference.resize(width, height), "reference resize failed");
    reference.render(scene.list, scene.masks, scene.sprites, clear);
    require(reference.frameDigest() == result.frameDigest, "BGRA digest mismatch");
    std::vector<std::uint8_t> pixels;
    unsigned w{}, h{};
    require(presenter->readbackRgba(pixels, w, h), "software readback failed");
    require(w == width && h == height, "software dimensions changed");
    require(reference.resize(w, h, FramebufferFormat::RGBA8), "RGBA resize failed");
    reference.render(scene.list, scene.masks, scene.sprites, clear);
    require(std::ranges::equal(pixels, reference.pixels()), "software RGBA conversion failed");
    require(presenter->resize(19, 11, 1), "hybrid resize failed");
    require(presenter->present({}, scene.masks, scene.sprites, clear).ok, "clear failed");
    require(presenter->readbackRgba(pixels, w, h) && w == 19 && h == 11, "resized readback failed");
}

// Known interiors of the gradient, border, clipped panel, glyph, sprite and capsule.
bool interior(unsigned x, unsigned y) {
    constexpr RectF areas[]{{50, 20, 154, 2}, {50, 25, 154, 8}, {50, 152, 154, 11},
                            {55, 63, 130, 24}, {70, 90, 100, 16}, {120, 121, 15, 5}};
    for (auto r : areas)
        if (x >= r.x && x < r.right() && y >= r.y && y < r.bottom()) return true;
    return false;
}

void compare(std::span<const std::uint8_t> cpu, std::span<const std::uint8_t> gpu) {
    require(cpu.size() == gpu.size(), "pixel buffer length mismatch");
    unsigned bad = 0, interiorBad = 0;
    for (unsigned i = 0; i < width * height; ++i) {
        int diff = 0;
        for (unsigned c = i * 4; c < i * 4 + 4; ++c)
            diff = std::max(diff, std::abs(int(cpu[c]) - gpu[c]));
        if (diff > 2) ++bad;
        if (diff > 1 && interior(i % width, i / width)) ++interiorBad;
    }
    std::printf("%u/%u pixels exceed 2, %u interior pixels exceed 1\n", bad, width * height, interiorBad);
    require(bad * 1000 <= width * height, "less than 99.9% pixel parity");
    require(interiorBad == 0, "interior parity failed");
}

void parity(window::Presenter& presenter, Scene& scene) {
    SoftwareBackend sw;
    require(sw.resize(width, height, FramebufferFormat::RGBA8), "software resize failed");
    sw.render(scene.list, scene.masks, scene.sprites, clear);
    auto result = presenter.present(scene.list, scene.masks, scene.sprites, clear);
    require(result.ok && result.usedGpu, "offscreen GPU render failed");
    require(scene.masks.dirtyRect(0).empty() && scene.sprites.dirtyRect(0).empty(), "dirty upload pending");
    unsigned w{}, h{};
    std::vector<std::uint8_t> pixels;
    require(presenter.readbackRgba(pixels, w, h), "GPU readback failed");
    require(w == width && h == height, "GPU readback dimensions changed");
    compare(sw.pixels(), pixels);
}

int hardware(Scene& scene) {
    auto info = gpu::queryGpuInfo();
    if (!info.available) {
        auto fallback = gpu::createPresenter(headless(), window::RendererPolicy::GpuFirst);
        require(!fallback->isGpu(), "unexpected hardware or CPU ICD selected");
        require(fallback->present(scene.list, scene.masks, scene.sprites, clear).ok, "fallback failed");
        std::puts("No supported hardware GPU. Software fallback passed.");
        return 77;
    }
    std::printf("Checking %s\n", info.deviceName.c_str());
    auto presenter = gpu::createGpuPresenter(headless(), true);
    require(presenter && presenter->isGpu(), "detected GPU failed initialization");
    parity(*presenter, scene);
    scene.textures(64);
    parity(*presenter, scene);
    auto lazy = gpu::createPresenter(headless(), window::RendererPolicy::HybridAuto);
    require(lazy->upgradeToGpu(), "hybrid upgrade failed");
    parity(*lazy, scene);
    return 0;
}
} // namespace

int main(int argc, char** argv) {
    Scene scene;
    if (argc == 2 && std::string_view(argv[1]) == "--hybrid") {
        hybrid(window::RendererPolicy::Software, scene);
        hybrid(window::RendererPolicy::HybridAuto, scene);
        return 0;
    }
    return hardware(scene);
}
