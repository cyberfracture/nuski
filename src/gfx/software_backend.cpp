#include "nuski/gfx/software_backend.h"

#include "nuski/gfx/sdf_common.h"

namespace nuski::gfx {
namespace {

std::uint8_t coverageByte(float value) {
    if (!(value > 0)) return 0;
    return static_cast<std::uint8_t>(std::min(value, 1.0f) * 255 + 0.5f);
}

Rgba8 scale(Rgba8 color, std::uint8_t factor) {
    return {Rgba8::multiply(color.r, factor), Rgba8::multiply(color.g, factor),
            Rgba8::multiply(color.b, factor), Rgba8::multiply(color.a, factor)};
}

std::uint8_t saturatingAdd(std::uint8_t a, std::uint8_t b) {
    return static_cast<std::uint8_t>(std::min(255u, unsigned(a) + b));
}

Rgba8 add(Rgba8 a, Rgba8 b) {
    return {saturatingAdd(a.r, b.r), saturatingAdd(a.g, b.g),
            saturatingAdd(a.b, b.b), saturatingAdd(a.a, b.a)};
}

std::uint8_t lerpByte(std::uint8_t a, std::uint8_t b, unsigned t) {
    return static_cast<std::uint8_t>((a * (256 - t) + b * t + 128) / 256);
}

Rgba8 lerp(Rgba8 a, Rgba8 b, unsigned t) {
    return {lerpByte(a.r, b.r, t), lerpByte(a.g, b.g, t),
            lerpByte(a.b, b.b, t), lerpByte(a.a, b.a, t)};
}

float boxDistance(float x, float y, ClipRect box) {
    const float hw = (box.x1 - box.x0) * 0.5f, hh = (box.y1 - box.y0) * 0.5f;
    return sdf::sdRoundedBox(x - box.x0 - hw, y - box.y0 - hh, hw, hh,
                             box.r_tl, box.r_tr, box.r_br, box.r_bl);
}

bool contains(ClipRect box, float x, float y) {
    return x >= box.x0 && x < box.x1 && y >= box.y0 && y < box.y1;
}

bool hasCorners(ClipRect box) {
    return box.r_tl > 0 || box.r_tr > 0 || box.r_br > 0 || box.r_bl > 0;
}

std::uint8_t clipCoverage(const DrawList& list, std::uint16_t id, float x, float y) {
    std::uint8_t coverage = 255;
    while (id != 0) {
        const auto box = list.clips()[id];
        if (!contains(box, x, y)) return 0;
        if (hasCorners(box)) coverage = std::min(coverage, coverageByte(sdf::sdfCoverage(boxDistance(x, y, box))));
        id = list.clipParents()[id];
    }
    return coverage;
}

ClipRect primBox(const DrawPrim& p) {
    return {p.x0, p.y0, p.x1, p.y1, p.p0, p.p1, p.p2, p.p3};
}

struct Texture {
    std::span<const std::uint8_t> pixels;
    unsigned size{};
    AtlasFormat format{};

    Rgba8 texel(unsigned x, unsigned y) const {
        const auto index = y * size + x;
        if (format == AtlasFormat::R8) return {0, 0, 0, pixels[index]};
        const auto* p = pixels.data() + index * 4;
        return {p[0], p[1], p[2], p[3]};
    }

    Rgba8 sample(float x, float y, bool bilinear) const;
};

Rgba8 Texture::sample(float x, float y, bool bilinear) const {
    if (size == 0 || !std::isfinite(x) || !std::isfinite(y)) return {};
    const float offset = bilinear ? 0.5f : 0.0f;
    x = std::clamp(x - offset, 0.0f, float(size - 1));
    y = std::clamp(y - offset, 0.0f, float(size - 1));
    const auto x0 = unsigned(x), y0 = unsigned(y);
    if (!bilinear) return texel(x0, y0);
    const auto x1 = std::min(x0 + 1, size - 1), y1 = std::min(y0 + 1, size - 1);
    const auto u = unsigned((x - x0) * 256 + 0.5f), v = unsigned((y - y0) * 256 + 0.5f);
    return lerp(lerp(texel(x0, y0), texel(x1, y0), u), lerp(texel(x0, y1), texel(x1, y1), u), v);
}

Rgba8 rectColor(const DrawPrim& p, float x, float y) {
    const float distance = boxDistance(x, y, primBox(p));
    const auto fill = Rgba8::unpack(p.fill_rgba);
    const auto aux = Rgba8::unpack(p.aux_rgba);
    const auto outer = coverageByte(sdf::sdfCoverage(distance));
    if (p.param_8_8 != 0) {
        const auto border = coverageByte(sdf::insetBorderCoverage(distance, p.param_8_8 / 256.0f));
        return add(scale(fill, std::uint8_t(outer - std::min(outer, border))), scale(aux, border));
    }
    if (p.flags & VerticalGradient) {
        const auto t = unsigned(std::clamp((y - p.y0) / (p.y1 - p.y0), 0.0f, 1.0f) * 256 + 0.5f);
        return scale(lerp(fill, aux, t), outer);
    }
    return scale(fill, outer);
}

Rgba8 shadowColor(const DrawPrim& p, float x, float y) {
    const float cx = p.x0 + (p.x1 - p.x0) * 0.5f, cy = p.y0 + (p.y1 - p.y0) * 0.5f;
    const float coverage = sdf::roundedBoxShadow(x - cx, y - cy, p.aux0, p.aux1,
                                                 p.p0, p.p1, p.p2, p.p3, p.param_8_8 / 256.0f);
    return scale(Rgba8::unpack(p.fill_rgba), coverageByte(coverage));
}

Rgba8 imageColor(const DrawPrim& p, float x, float y, const Texture& texture) {
    if (!contains(primBox(p), x, y)) return {};
    const float u = (x - p.x0) / (p.x1 - p.x0), v = (y - p.y0) / (p.y1 - p.y0);
    const auto sample = texture.sample((p.p0 + u * (p.p2 - p.p0)) * SkylineAtlas::maxSize,
                                       (p.p1 + v * (p.p3 - p.p1)) * SkylineAtlas::maxSize,
                                       (p.flags & Bilinear) != 0);
    const auto tint = Rgba8::unpack(p.fill_rgba);
    if (p.kind == std::uint8_t(PrimKind::GlyphMask)) {
        return scale(tint, p.flags & StemDarkening ? glyphStemDarkening[sample.a] : sample.a);
    }
    return {Rgba8::multiply(sample.r, tint.r), Rgba8::multiply(sample.g, tint.g),
            Rgba8::multiply(sample.b, tint.b), Rgba8::multiply(sample.a, tint.a)};
}

Rgba8 shade(const DrawPrim& p, float x, float y, const Texture& texture) {
    switch (static_cast<PrimKind>(p.kind)) {
    case PrimKind::RoundedRect: return rectColor(p, x, y);
    case PrimKind::Shadow: return shadowColor(p, x, y);
    case PrimKind::GlyphMask:
    case PrimKind::SpriteRgba: return imageColor(p, x, y, texture);
    case PrimKind::Capsule:
        return scale(Rgba8::unpack(p.fill_rgba), coverageByte(sdf::sdfCoverage(
            sdf::sdCapsule(x, y, p.p0, p.p1, p.p2, p.p3, p.param_8_8 / 256.0f))));
    }
    return {};
}

int scanStart(float value, unsigned limit) {
    return static_cast<int>(std::clamp(std::floor(value - 0.5f), 0.0f, float(limit)));
}

int scanEnd(float value, unsigned limit) {
    return static_cast<int>(std::clamp(std::ceil(value + 0.5f), 0.0f, float(limit)));
}

bool opaqueSolid(const DrawPrim& p) {
    return p.kind == std::uint8_t(PrimKind::RoundedRect) && p.clip_id == 0 && p.param_8_8 == 0 &&
           (p.flags & VerticalGradient) == 0 && (p.fill_rgba >> 24) == 255;
}

} // namespace

bool SoftwareBackend::resize(unsigned width, unsigned height, FramebufferFormat format) {
    constexpr unsigned maxPixels = 64 * 1024 * 1024;
    if (height == 0 || width == 0 || width > maxPixels / height) {
        width_ = height_ = 0;
        pixels_.clear();
        return false;
    }
    pixels_.resize(std::size_t(width) * height * 4);
    width_ = width;
    height_ = height;
    format_ = format;
    return true;
}

void SoftwareBackend::store(std::uint8_t* pixel, Rgba8 color) const {
    if (format_ == FramebufferFormat::BGRA8) std::swap(color.r, color.b);
    pixel[0] = color.r;
    pixel[1] = color.g;
    pixel[2] = color.b;
    pixel[3] = color.a;
}

void SoftwareBackend::blend(std::uint8_t* pixel, Rgba8 color) const {
    if (color.a == 0) return;
    if (color.a == 255) {
        store(pixel, color);
        return;
    }
    if (format_ == FramebufferFormat::BGRA8) std::swap(color.r, color.b);
    const auto mixed = add(color, scale({pixel[0], pixel[1], pixel[2], pixel[3]}, 255 - color.a));
    pixel[0] = mixed.r;
    pixel[1] = mixed.g;
    pixel[2] = mixed.b;
    pixel[3] = mixed.a;
}

std::pair<int, int> SoftwareBackend::fillInterior(const DrawPrim& p, int y, int left, int right) {
    if (!opaqueSolid(p)) return {right, right};
    const float radius = std::max({0.0f, p.p0, p.p1, p.p2, p.p3});
    if (y < p.y0 + radius || y + 1 > p.y1 - radius) return {right, right};
    left = std::max(left, scanEnd(p.x0 + radius, width_));
    right = std::min(right, scanStart(p.x1 - radius, width_));
    if (left >= right) return {right, right};

    std::array<std::uint8_t, 4> pixel{};
    store(pixel.data(), Rgba8::unpack(p.fill_rgba));
    auto* row = pixels_.data() + (std::size_t(y) * width_ + left) * 4;
    for (int x = left; x < right; ++x, row += 4) std::copy(pixel.begin(), pixel.end(), row);
    return {left, right};
}

void SoftwareBackend::draw(const DrawList& list, const DrawPrim& p, const SkylineAtlas& atlas) {
    const auto bounds = list.clipBounds(p.clip_id);
    const int left = scanStart(std::max(bounds.x, p.x0), width_);
    const int right = scanEnd(std::min(bounds.right(), p.x1), width_);
    const int bottom = scanEnd(std::min(bounds.bottom(), p.y1), height_);
    const Texture texture{atlas.pagePixels(p.atlas_page), atlas.pageSize(p.atlas_page), atlas.format()};

    for (int y = scanStart(std::max(bounds.y, p.y0), height_); y < bottom; ++y) {
        // Write the opaque interior directly, then shade the edge pixels.
        const auto [innerLeft, innerRight] = fillInterior(p, y, left, right);
        for (int x = left; x < right; ++x) {
            if (x == innerLeft) x = innerRight;
            if (x >= right) break;
            const auto clip = clipCoverage(list, p.clip_id, x + 0.5f, y + 0.5f);
            if (clip == 0) continue;
            const auto color = shade(p, x + 0.5f, y + 0.5f, texture);
            blend(pixels_.data() + (std::size_t(y) * width_ + x) * 4, scale(color, clip));
        }
    }
}

void SoftwareBackend::render(const DrawList& list, const SkylineAtlas& masks, const SkylineAtlas& sprites,
                             Rgba8 clearColor) {
    if (pixels_.empty()) return;
    const auto color = clearColor.premultiply();
    for (std::size_t i = 0; i < pixels_.size(); i += 4) store(pixels_.data() + i, color);
    for (const auto& prim : list.prims())
        draw(list, prim, prim.kind == std::uint8_t(PrimKind::GlyphMask) ? masks : sprites);
}

std::uint64_t SoftwareBackend::frameDigest() const {
    std::uint64_t hash = 14695981039346656037ull;
    for (auto byte : pixels_) {
        hash ^= byte;
        hash *= 1099511628211ull;
    }
    return hash;
}

} // namespace nuski::gfx
