#pragma once

#include <nuski/gfx/font.h>

#include <string_view>

namespace nuski::gfx {

struct Utf8Scalar {
    char32_t codepoint{};
    size_t next_byte{};
};

// Malformed input consumes one byte and yields U+FFFD.
Utf8Scalar decodeUtf8(std::string_view utf8, size_t offset);
size_t prevGrapheme(std::string_view utf8, size_t offset);
size_t nextGrapheme(std::string_view utf8, size_t offset);

struct ShapedGlyph {
    uint16_t glyph_id{};
    uint32_t face_id{};
    size_t cluster_byte{};
    int32_t advance_26_6{};
    int32_t offset_x{}, offset_y{}; // 26.6 pixels, positive Y up.
};

struct ShapedCluster {
    size_t byte{};
    int64_t x_26_6{};
};

struct ShapedRun {
    std::vector<ShapedGlyph> glyphs;
    std::vector<ShapedCluster> carets; // Includes the end-of-line caret.
    int64_t width_26_6{};
    double width() const noexcept;
    size_t hitTest(double x) const noexcept;
};

struct LineMetrics {
    double width{}, ascent{}, descent{}, line_gap{};
};

class TextLayout {
public:
    // Shapes the first line in logical order. The face ID is supplied by the caller.
    static ShapedRun shape(std::string_view utf8, const FontFace& font, double pxSize,
                           double scale = 1, uint32_t face_id = 0);
    static LineMetrics measure(std::string_view utf8, const FontFace& font, double pxSize,
                               double scale = 1);
    static std::string ellipsize(std::string_view utf8, const FontFace& font, double pxSize,
                                 double max_width, double scale = 1);
};

} // namespace nuski::gfx
