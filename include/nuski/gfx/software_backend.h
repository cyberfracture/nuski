#pragma once

#include "nuski/gfx/atlas.h"
#include "nuski/gfx/draw_list.h"

#include <array>
#include <utility>

namespace nuski::gfx {

enum class FramebufferFormat { RGBA8, BGRA8 };

// Coverage remap round(255 * pow(i / 255, 1 / 1.45)). Upload the same bytes for GPU glyphs.
inline constexpr std::array<std::uint8_t, 256> glyphStemDarkening = {
      0,   6,   9,  12,  15,  17,  19,  21,  23,  25,  27,  29,  31,  33,  34,  36,
     38,  39,  41,  43,  44,  46,  47,  49,  50,  51,  53,  54,  56,  57,  58,  60,
     61,  62,  64,  65,  66,  67,  69,  70,  71,  72,  74,  75,  76,  77,  78,  79,
     81,  82,  83,  84,  85,  86,  87,  89,  90,  91,  92,  93,  94,  95,  96,  97,
     98,  99, 100, 101, 102, 104, 105, 106, 107, 108, 109, 110, 111, 112, 113, 114,
    115, 116, 117, 118, 119, 120, 121, 121, 122, 123, 124, 125, 126, 127, 128, 129,
    130, 131, 132, 133, 134, 135, 136, 136, 137, 138, 139, 140, 141, 142, 143, 144,
    145, 145, 146, 147, 148, 149, 150, 151, 152, 152, 153, 154, 155, 156, 157, 158,
    159, 159, 160, 161, 162, 163, 164, 164, 165, 166, 167, 168, 169, 169, 170, 171,
    172, 173, 174, 174, 175, 176, 177, 178, 178, 179, 180, 181, 182, 183, 183, 184,
    185, 186, 186, 187, 188, 189, 190, 190, 191, 192, 193, 194, 194, 195, 196, 197,
    197, 198, 199, 200, 201, 201, 202, 203, 204, 204, 205, 206, 207, 207, 208, 209,
    210, 210, 211, 212, 213, 213, 214, 215, 216, 216, 217, 218, 219, 219, 220, 221,
    222, 222, 223, 224, 225, 225, 226, 227, 227, 228, 229, 230, 230, 231, 232, 232,
    233, 234, 235, 235, 236, 237, 237, 238, 239, 240, 240, 241, 242, 242, 243, 244,
    245, 245, 246, 247, 247, 248, 249, 249, 250, 251, 252, 252, 253, 254, 254, 255,
};

class SoftwareBackend {
public:
    // The framebuffer stores premultiplied sRGB. Invalid sizes clear it and return false.
    bool resize(unsigned width, unsigned height, FramebufferFormat format = FramebufferFormat::BGRA8);
    void render(const DrawList& list, const SkylineAtlas& masks, const SkylineAtlas& sprites,
                Rgba8 clearColor = {});

    unsigned width() const { return width_; }
    unsigned height() const { return height_; }
    FramebufferFormat format() const { return format_; }
    std::span<const std::uint8_t> pixels() const { return pixels_; }
    std::uint64_t frameDigest() const; // FNV-1a over bytes in framebuffer order.

private:
    void store(std::uint8_t* pixel, Rgba8 color) const;
    void blend(std::uint8_t* pixel, Rgba8 color) const;
    void draw(const DrawList& list, const DrawPrim& prim, const SkylineAtlas& atlas);
    std::pair<int, int> fillInterior(const DrawPrim& prim, int y, int left, int right);

    unsigned width_{}, height_{};
    FramebufferFormat format_{FramebufferFormat::BGRA8};
    std::vector<std::uint8_t> pixels_;
};

} // namespace nuski::gfx
