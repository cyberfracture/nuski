// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/richtext/document.h>
#include <nuski/core/unicode_norm.h>

#include <stdexcept>
#include <string_view>
#include <utility>

namespace nuski::richtext {
namespace {

bool boundary(std::string_view text, std::size_t offset) {
    return offset == text.size() || (text[offset] & 0xc0) != 0x80;
}

void validateSpans(const Block& b) {
    std::size_t end = 0;
    for (const auto& span : b.spans) {
        if (span.start < end || span.start > b.text.size() || span.length > b.text.size() - span.start)
            throw std::invalid_argument("Overlapping or out-of-range inline span");
        end = span.start + span.length;
        if (!boundary(b.text, span.start) || !boundary(b.text, end))
            throw std::invalid_argument("Invalid inline span boundary");
        auto range = std::string_view(b.text).substr(span.start, span.length);
        if (span.isImage && (range.empty() || range.find_first_of("\r\n") != range.npos))
            throw std::invalid_argument("Expected a nonempty inline image placeholder");
    }
}

void validate(const Block& b) {
    if (!core::isValidUtf8(b.text)) throw std::invalid_argument("Invalid block UTF-8");
    if (b.kind == BlockKind::Table && (!b.children.empty() || !b.text.empty()))
        throw std::invalid_argument("Table content belongs in cells");
    if (b.kind != BlockKind::Table && !b.table.rows.empty())
        throw std::invalid_argument("Rows require a table block");
    if (b.kind == BlockKind::Hr && (!b.children.empty() || !b.text.empty()))
        throw std::invalid_argument("Horizontal rules cannot contain text or children");
    validateSpans(b);
}

std::size_t freeRange(const std::vector<std::size_t>& until, std::size_t row,
                      std::size_t col, const TableCell& c) {
    constexpr auto limit = RichDocument::maxTableCells;
    if (!c.colSpan || !c.rowSpan || c.colSpan > limit || c.rowSpan > limit)
        throw std::invalid_argument("Invalid table span");
    for (auto i = col; i < until.size() && i < col + c.colSpan; ++i)
        if (until[i] > row) col = i + 1;
    if (col + c.colSpan > limit) throw std::invalid_argument("Table too wide");
    return col;
}

struct Walk {
    std::vector<RichDocument::TextBlock> result;
    std::size_t remaining{RichDocument::maxTableCells};

    void table(const TableData& data, std::size_t depth) {
        (void)data.cellColumns();
        for (const auto& row : data.rows) {
            if (row.cells.size() > remaining) throw std::invalid_argument("Too many table cells");
            remaining -= row.cells.size();
            char separator = '\n';
            for (const auto& cell : row.cells) {
                visit(cell.content(), depth + 1, separator);
                separator = '\t';
            }
        }
    }

    void visit(const std::vector<Block>& blocks, std::size_t depth, char separator) {
        for (const auto& b : blocks) {
            if (depth > RichDocument::maxDepth) throw std::invalid_argument("Document too deep");
            validate(b);
            if (b.kind == BlockKind::Table) {
                const auto first = result.size();
                table(b.table, depth);
                if (first && first < result.size()) result[first].separator = separator;
            } else {
                if (!b.text.empty() || b.children.empty()) {
                    result.push_back({&b, result.empty() ? char{} : separator});
                    separator = '\n';
                }
                visit(b.children, depth + 1, separator);
            }
            separator = '\n';
        }
    }
};

} // namespace

std::vector<std::size_t> TableData::cellColumns() const {
    constexpr auto limit = RichDocument::maxTableCells;
    std::vector<std::size_t> until, starts;
    for (std::size_t row = 0; row < rows.size(); ++row) {
        std::size_t col = 0;
        if (rows[row].cells.size() > limit - starts.size()) throw std::invalid_argument("Too many table cells");
        for (const auto& c : rows[row].cells) {
            col = freeRange(until, row, col, c);
            starts.push_back(col);
            until.resize(std::max(until.size(), col + c.colSpan));
            std::fill_n(until.begin() + col, c.colSpan, row + std::min(c.rowSpan, rows.size() - row));
            col += c.colSpan;
        }
    }
    return starts;
}

const std::vector<Block>& TableCell::content() const {
    static const std::vector<Block> emptyCell(1);
    return blocks.empty() ? emptyCell : blocks;
}

std::vector<RichDocument::TextBlock> RichDocument::textBlocks() const & {
    Walk walk;
    walk.visit(blocks, 1, 0);
    return std::move(walk.result);
}

std::string RichDocument::plainText() const {
    std::string out;
    for (auto part : textBlocks()) {
        if (part.separator) out += part.separator;
        out += part.block->text;
    }
    return out;
}

} // namespace nuski::richtext
