// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/core/theme.h>
#include <nuski/gfx/bidi.h>
#include <nuski/gfx/types.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace nuski::richtext {

enum class BlockKind { Paragraph, Heading, ListItem, Blockquote, Pre, Hr, Table, Container };
enum class BorderStyle { None, Solid, Dashed, Dotted };
enum class TextAlign { Left, Center, Right, Justify };
enum class ListMarker { None, Disc, Circle, Square, Decimal };
enum class FloatMode { None, Left, Right };
enum class ClearMode { None, Left, Right, Both };
enum class VerticalAlign { Normal, Sub, Super };

struct Border {
    float width{};
    Color color{0, 0, 0, 255};
    BorderStyle style{BorderStyle::None};
    float thickness() const {
        return style == BorderStyle::None || !std::isfinite(width) ? 0 : std::clamp(width, 0.f, 1000000.f);
    }
};

struct Borders {
    Border left{}, top{}, right{}, bottom{};
};

struct BlockStyle {
    gfx::EdgeInsets margins{}, padding{};
    Borders borders{};
    std::optional<Color> background;
    TextAlign align{TextAlign::Left};
    gfx::BidiDirection direction{gfx::BidiDirection::Auto};
    ListMarker listMarker{ListMarker::None};
    int listIndex{1}, listDepth{}, headingLevel{1};
    // Zero means automatic. Percentages are in the range 0..100.
    float widthPx{}, widthPercent{}, minWidth{}, maxWidth{};
    FloatMode floatMode{FloatMode::None};
    ClearMode clear{ClearMode::None};
    bool flexRow{};
    float flexGap{};
    int quoteDepth{};
};

struct InlineStyle {
    bool bold{}, italic{}, underline{}, strike{}, monospace{};
    float fontSizePx{};
    std::optional<Color> foreground, background;
    std::string href, fontFamily;
    VerticalAlign verticalAlign{VerticalAlign::Normal};
};

struct InlineSpan {
    std::size_t start{}, length{}; // UTF-8 bytes, including the image placeholder (U+FFFC).
    InlineStyle style{};
    bool isImage{};
    std::string imageKey, altText;
    float imgWidth{}, imgHeight{};
};

struct Block;
struct TableCell {
    std::size_t colSpan{1}, rowSpan{1};
    BlockStyle style{};
    std::vector<Block> blocks;

    // Even an empty cell owns a caret position and a separator in plain text.
    const std::vector<Block>& content() const;
};

struct TableRow {
    bool isHeader{};
    std::vector<TableCell> cells;
};

struct TableData {
    std::vector<TableRow> rows;
    bool borderCollapse{};
    float cellSpacing{2};
    bool fixedLayout{};

    // First free column per cell in source order, accounting for active row spans.
    std::vector<std::size_t> cellColumns() const;
};

struct Block {
    BlockKind kind{BlockKind::Paragraph};
    BlockStyle style{};
    std::string text;
    std::vector<InlineSpan> spans;
    TableData table;
    std::vector<Block> children;
};

struct RichDocument {
    static constexpr std::size_t maxDepth = 32, maxTableCells = 10000;
    std::vector<Block> blocks;
    std::uint64_t generation{};

    // Document positions number text blocks in depth-first order, cells in
    // source order. Empty structural wrappers do not consume a position.
    struct TextBlock {
        const Block* block;
        char separator; // Before this block, zero for the first one.
    };
    // Throws invalid_argument for malformed UTF-8/ranges or exceeded limits.
    std::vector<TextBlock> textBlocks() const &;
    std::vector<TextBlock> textBlocks() const && = delete;
    std::string plainText() const;
};

} // namespace nuski::richtext
