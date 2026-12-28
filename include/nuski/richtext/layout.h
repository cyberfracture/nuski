// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/richtext/document.h>
#include <nuski/gfx/document_image_cache.h>
#include <nuski/gfx/text_layout.h>
#include <nuski/gfx/vector_sink.h>

#include <compare>
#include <memory>
#include <span>
#include <string_view>

namespace nuski::richtext {

struct DocPos {
    std::size_t blockIndex{}, utf8Offset{};
    auto operator<=>(const DocPos&) const = default;
};

struct FindMatch {
    DocPos start, end;
    std::vector<gfx::RectF> rects;
};

struct InlineRun {
    DocPos start, end;
    gfx::RectF rect;
    float baseline{}, fontSize{};
    InlineStyle style;
    gfx::ShapedRun shaped; // Physical pixels at RichLayout::scale().
    bool image{}, marker{}, usesMonospaceFont{};
    std::string imageKey, altText;
};

struct LineBox {
    gfx::RectF rect;
    std::size_t firstRun{}, runCount{};
};

struct Fill {
    gfx::RectF rect;
    Color color;
};

struct BorderLine {
    gfx::PointF from, to;
    Border edge;
    bool bottomEdge{}; // Horizontal seam ownership survives border collapse.
};

struct TableBox {
    gfx::RectF rect;
    float headerBottom{};
    std::vector<float> rowBottoms;
    std::vector<gfx::RectF> cells;
    // Ends of indivisible row groups, including the header with its first body row.
    std::vector<float> groupBottoms;
    struct Range { std::size_t first{}, count{}; };
    Range lines, fills, borders;
};

namespace detail {
// Prefix bottoms and suffix tops stay sorted even across overlapping cells.
struct VerticalIndex {
    std::vector<float> maxBottom, minTop;
    void add(float top, float bottom);
    void finish();
    TableBox::Range range(float top, float bottom) const;
};
} // namespace detail

// Immutable snapshot. Geometry is in logical pixels. No document, font
// collection or cache entry is borrowed by a layout.
class RichLayout {
public:
    float width() const { return width_; }
    float height() const { return height_; }
    float scale() const { return scale_; }
    std::uint64_t generation() const { return generation_; }
    const auto& lines() const { return lines_; }
    const auto& runs() const { return runs_; }
    const auto& fills() const { return fills_; }
    const auto& borders() const { return borders_; }
    const auto& tables() const { return tables_; }
    // Border boxes, one per top-level RichDocument::blocks entry in source order.
    const auto& blockBounds() const { return blockBounds_; }
    std::string_view text(std::size_t index) const;
    DocPos end() const;
    DocPos hitTest(gfx::PointF point) const;
    std::string linkAt(gfx::PointF point) const;
    std::vector<gfx::RectF> selectionRects(DocPos a, DocPos b) const;
    std::string selectedPlainText(DocPos a, DocPos b) const;
    std::vector<FindMatch> findText(std::string_view query) const;

private:
    friend class LayoutBuilder;
    friend class DocumentView;
    friend class RichTextEditor;
    struct BlockSlice {
        std::size_t firstLine{}, lineCount{}, firstRun{}, runCount{};
        std::size_t firstFill{}, fillCount{}, firstBorder{}, borderCount{};
        std::size_t firstTable{}, tableCount{};
        std::size_t firstTextBlock{}, textBlockCount{};
        float right{}, bottom{};
    };
    std::vector<BlockSlice> blockSlices_;
    // Replay the same float additions as cold layout when moving a paragraph.
    struct RunMetrics { float ascent, shift; };
    std::vector<RunMetrics> runMetrics_;
    struct LineMetrics { float ascent, top, bottom; };
    std::vector<LineMetrics> lineMetrics_;
    detail::VerticalIndex lineMaxBottom_, paintLines_, fillIndex_, borderIndex_;
    std::vector<std::size_t> textBlockFirstRun_, textBlockRunCount_;
    bool simpleFlow_{true};
    float viewportWidth_{};
    void buildIndexes();
    std::span<const InlineRun> visibleRuns(float top, float bottom) const;
    const InlineRun* caretRun(DocPos, const LineBox** line) const;
    std::vector<gfx::RectF> visibleSelection(DocPos, DocPos, std::span<const InlineRun>) const;
    float width_{}, height_{}, scale_{1};
    std::uint64_t generation_{};
    std::vector<std::string> text_;
    std::vector<char> separators_;
    std::vector<InlineRun> runs_;
    std::vector<LineBox> lines_;
    std::vector<Fill> fills_;
    std::vector<BorderLine> borders_;
    std::vector<TableBox> tables_;
    std::vector<gfx::RectF> blockBounds_;
};

class RichLayoutEngine {
public:
    static RichLayout layout(const RichDocument&, const gfx::FontCollection&, float viewportWidth,
                             float baseFontSize = 14, float scale = 1,
                             gfx::DocumentImageCache* images = nullptr,
                             const gfx::FontCollection* monospace = nullptr);
};

namespace detail {
struct RichLayoutCache;
std::shared_ptr<RichLayoutCache> createRichLayoutCache();
void clearRichLayoutCache(RichLayoutCache&, bool clearShapedText = true) noexcept;
RichLayout layoutCached(const RichDocument&, const gfx::FontCollection&, float viewportWidth,
                        float baseFontSize, float scale, gfx::DocumentImageCache* images,
                        const gfx::FontCollection* monospace, RichLayoutCache& cache);
// Caller guarantees that only the indicated top-level block was edited.
RichLayout layoutCachedPatch(const RichDocument&, const gfx::FontCollection&, float viewportWidth,
                             float baseFontSize, float scale, gfx::DocumentImageCache* images,
                             const gfx::FontCollection* monospace, RichLayoutCache& cache,
                             RichLayout&& previous, std::size_t block);
} // namespace detail

// Resolve tiles only while painting, so eviction cannot leave dangling pixels.
gfx::RectF tileRect(gfx::RectF box, const gfx::DocumentImageCache::Entry& entry,
                    const gfx::DocumentImageCache::Tile& tile);

} // namespace nuski::richtext
