// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/gfx/bidi.h>
#include <nuski/gfx/font.h>
#include <nuski/gfx/line_break.h>
#include <nuski/gfx/ot_shaper.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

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

enum class CaretAffinity : uint8_t {
    Upstream = 0,
    Downstream = 1,
};

struct CaretStop {
    size_t byte{};
    int64_t x_26_6{};
    uint32_t run{};
    uint8_t level{};
    CaretAffinity affinity{CaretAffinity::Downstream};
};

struct VisualCluster {
    size_t start_byte{};
    size_t end_byte{};
    int64_t x0_26_6{};
    int64_t x1_26_6{};
    uint32_t run{};
    uint8_t level{};
};

struct SelectionRect {
    double x0{};
    double x1{};
    double width() const noexcept { return x1 > x0 ? x1 - x0 : 0.0; }
};

struct TextShapeParams {
    BidiDirection direction{BidiDirection::Auto};
    uint32_t language{};
    FontInstanceKey instance{};
    std::vector<OpenTypeFeature> features{};
};

struct ShapedRun {
    std::vector<ShapedGlyph> glyphs{};
    std::vector<ShapedCluster> carets{}; // Logical-order carets; includes end-of-line caret.
    int64_t width_26_6{};
    bool monotonic_carets{false};
    uint8_t base_level{0}; // 0 = LTR, 1 = RTL
    std::vector<CaretStop> stops{}; // Visual left-to-right caret stops.
    std::vector<VisualCluster> clusters{}; // Visual left-to-right cluster spans.

    double width() const noexcept;
    bool isRtl() const noexcept { return (base_level & 1u) != 0; }
    size_t hitTest(double x) const noexcept;
    CaretStop hitTestStop(double x) const noexcept;
    int64_t caretX26_6(size_t byte, CaretAffinity affinity = CaretAffinity::Downstream) const noexcept;
    std::vector<SelectionRect> selectionRects(size_t startByte, size_t endByte) const;
    size_t visualStepCaret(size_t byte, int visualDelta,
                           CaretAffinity* affinity = nullptr) const noexcept;
};

struct LineMetrics {
    double width{}, ascent{}, descent{}, line_gap{};
};

struct WrappedLine {
    std::size_t beginByte{}, endByte{};
    ShapedRun run{};
    double ascent{}, descent{}, lineGap{};
    uint8_t baseLevel{0};
    bool isRtl() const noexcept { return (baseLevel & 1u) != 0; }
};

struct ParagraphLayout {
    std::vector<WrappedLine> lines{};
    double width{}, height{}, lineHeight{};
    uint8_t baseLevel{0};
    bool isRtl() const noexcept { return (baseLevel & 1u) != 0; }
    std::size_t hitTest(double x, double y) const noexcept;
};

class TextLayout {
public:
    // Shapes the first line in visual left-to-right order. The face ID is supplied by the caller.
    static ShapedRun shape(std::string_view utf8, const FontFace& font, double pxSize,
                           double scale = 1, uint32_t face_id = 0);
    static ShapedRun shape(std::string_view utf8, const FontCollection& fonts, double pxSize,
                           double scale = 1, std::uint16_t weight = 400, bool italic = false);
    static ShapedRun shape(std::string_view utf8, const FontFace& font, double pxSize,
                           const TextShapeParams& params, double scale = 1, uint32_t face_id = 0);
    static ShapedRun shape(std::string_view utf8, const FontCollection& fonts, double pxSize,
                           const TextShapeParams& params, double scale = 1,
                           std::uint16_t weight = 400, bool italic = false);

    static LineMetrics measure(std::string_view utf8, const FontFace& font, double pxSize,
                               double scale = 1);
    static LineMetrics measure(std::string_view utf8, const FontCollection& fonts, double pxSize,
                               double scale = 1, std::uint16_t weight = 400, bool italic = false);
    static LineMetrics measure(std::string_view utf8, const FontFace& font, double pxSize,
                               const TextShapeParams& params, double scale = 1);
    static LineMetrics measure(std::string_view utf8, const FontCollection& fonts, double pxSize,
                               const TextShapeParams& params, double scale = 1,
                               std::uint16_t weight = 400, bool italic = false);

    static std::string ellipsize(std::string_view utf8, const FontFace& font, double pxSize,
                                 double max_width, double scale = 1);
    static std::string ellipsize(std::string_view utf8, const FontCollection& fonts, double pxSize,
                                 double max_width, double scale = 1, std::uint16_t weight = 400,
                                 bool italic = false);
    static std::string ellipsize(std::string_view utf8, const FontFace& font, double pxSize,
                                 double max_width, const TextShapeParams& params, double scale = 1);
    static std::string ellipsize(std::string_view utf8, const FontCollection& fonts, double pxSize,
                                 double max_width, const TextShapeParams& params, double scale = 1,
                                 std::uint16_t weight = 400, bool italic = false);

    static ParagraphLayout wrap(std::string_view utf8, const FontCollection& fonts, double pxSize,
                                double maxWidth, double scale = 1, std::uint16_t weight = 400,
                                bool italic = false);
    static ParagraphLayout wrap(std::string_view utf8, const FontFace& font, double pxSize,
                                double maxWidth, double scale = 1);
    static ParagraphLayout wrap(std::string_view utf8, const FontCollection& fonts, double pxSize,
                                double maxWidth, const TextShapeParams& params, double scale = 1,
                                std::uint16_t weight = 400, bool italic = false);
    static ParagraphLayout wrap(std::string_view utf8, const FontFace& font, double pxSize,
                                double maxWidth, const TextShapeParams& params, double scale = 1);
};

} // namespace nuski::gfx
