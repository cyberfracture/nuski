// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/richtext/paginator.h>

#include <algorithm>
#include <cmath>
#include <numeric>
#include <span>
#include <stdexcept>
#include <utility>

namespace nuski::richtext {
namespace {
using namespace gfx;

struct Band {
    float top{}, bottom{};
    float height() const { return bottom - top; }
    bool contains(float y) const { return y >= top && y < bottom; }
    bool owns(const BorderLine& line) const {
        float y = line.from.y;
        if (y != line.to.y) return y < bottom && line.to.y > top;
        return line.bottomEdge ? y > top && y <= bottom : contains(y);
    }
    RectF clipped(RectF rect) const {
        float y = std::max(top, rect.y);
        return {rect.x, y, rect.width, std::min(bottom, rect.bottom()) - y};
    }
};

Rgba8 rgba(Color c) {
    return {c.r, c.g, c.b, c.a};
}

// TextLayout returns visual glyphs, reversing the glyphs within RTL
// clusters as well. Walk cluster starts in source order and keep the full
// byte interval even when several characters produced only one glyph.
struct GlyphText {
    std::size_t begin{}, end{};
    char32_t unicode{};
};

std::vector<GlyphText> glyphText(const ShapedRun& shaped, std::string_view text) {
    const auto& glyphs = shaped.glyphs;
    std::vector<std::size_t> order(glyphs.size());
    std::iota(order.begin(), order.end(), std::size_t{});
    if (shaped.isRtl()) std::reverse(order.begin(), order.end());
    std::stable_sort(order.begin(), order.end(), [&](auto a, auto b) {
        return glyphs[a].cluster_byte < glyphs[b].cluster_byte;
    });
    std::vector<GlyphText> result(order.size());
    std::size_t pos = 0;
    for (std::size_t i = 0; i < order.size();) {
        auto start = glyphs[order[i]].cluster_byte;
        auto last = i + 1;
        while (last < order.size() && glyphs[order[last]].cluster_byte == start) ++last;
        auto end = last < order.size() ? glyphs[order[last]].cluster_byte : text.size();
        // An OpenType substitution may also expand one scalar into
        // multiple glyphs. Never consume a scalar from the next cluster.
        while (i < last) {
            auto& source = result[order[i++]];
            source.begin = pos;
            pos = std::max(start, pos);
            if (pos < end) {
                auto scalar = decodeUtf8(text, pos);
                source.unicode = scalar.codepoint;
                pos = scalar.next_byte;
            }
            if (i == last) pos = end;
            source.end = pos;
        }
    }
    return result;
}

template<class T>
std::span<const T> subset(const std::vector<T>& all, const TableBox::Range* range) {
    std::span<const T> items(all);
    return range ? items.subspan(range->first, range->count) : items;
}

struct Writer {
    const RichLayout& layout;
    const PageOptions& options;
    DocumentImageCache* cache;
    VectorRecording page{};

    VectorCommand& emit(VectorCmdKind kind) {
        auto& cmd = page.commands.emplace_back();
        cmd.kind = kind;
        return cmd;
    }

    void fill(RectF rect, Color color) {
        if (!color.a || rect.empty()) return;
        auto& cmd = emit(VectorCmdKind::FillRect);
        cmd.rect = rect;
        cmd.paint.color = rgba(color);
    }

    void border(BorderLine line, Band band) {
        if (line.from.x == line.to.x) {
            line.from.y = std::max(line.from.y, band.top);
            line.to.y = std::min(line.to.y, band.bottom);
        }
        auto& cmd = emit(VectorCmdKind::StrokePath);
        cmd.paint.color = rgba(line.edge.color);
        cmd.path.moveTo(line.from.x, line.from.y);
        cmd.path.lineTo(line.to.x, line.to.y);
        float w = cmd.stroke.width = line.edge.width;
        if (line.edge.style == BorderStyle::Dashed) cmd.stroke.dashes = {3 * w, 2 * w};
        if (line.edge.style == BorderStyle::Dotted) cmd.stroke.dashes = {w, w};
    }

    void image(const InlineRun& run) {
        auto entry = cache ? cache->find(layout.generation(), run.imageKey) : nullptr;
        if (!entry) return;
        for (const auto& tile : entry->tiles) {
            auto& cmd = emit(VectorCmdKind::DrawImageRgba);
            cmd.rect = tileRect(run.rect, *entry, tile);
            cmd.imageWidth = tile.image.width;
            cmd.imageHeight = tile.image.height;
            cmd.imageRgba = tile.image.pixels;
        }
    }

    void glyphs(const InlineRun& run, std::string_view text, Color color) {
        float x = run.rect.x;
        float unit = 1 / (64 * layout.scale());
        auto sources = glyphText(run.shaped, text);
        const auto& glyphs = run.shaped.glyphs;
        for (std::size_t i = 0; i < glyphs.size();) {
            auto face = glyphs[i].face_id;
            auto& cmd = emit(VectorCmdKind::DrawTextRun);
            cmd.fontSize = run.fontSize;
            cmd.fontName = options.fontName;
            if (run.usesMonospaceFont) cmd.fontName += "-mono";
            if (face) cmd.fontName += "-" + std::to_string(face);
            cmd.paint.color = rgba(color);
            std::size_t first = text.size(), last = 0;
            while (i < glyphs.size() && glyphs[i].face_id == face) {
                const auto& g = glyphs[i];
                const auto& source = sources[i++];
                first = std::min(first, source.begin);
                last = std::max(last, source.end);
                cmd.glyphs.push_back({g.glyph_id, source.unicode, x + g.offset_x * unit,
                                      run.baseline - g.offset_y * unit, g.advance_26_6 * unit});
                x += g.advance_26_6 * unit;
            }
            cmd.utf8Text = text.substr(first, last - first);
        }
    }

    void draw(const InlineRun& run) {
        if (run.image) return image(run);
        auto str = layout.text(run.start.blockIndex).substr(run.start.utf8Offset,
                                                          run.end.utf8Offset - run.start.utf8Offset);
        if (run.marker) str = run.altText;
        auto color = run.style.foreground.value_or(run.style.href.empty() ? Color{} : Color{0, 70, 180});
        glyphs(run, str, color);
        if (run.style.underline || !run.style.href.empty())
            fill({run.rect.x, run.baseline + 1, run.rect.width, 1}, color);
        if (run.style.strike)
            fill({run.rect.x, run.baseline - .3f * run.fontSize, run.rect.width, 1}, color);
    }

    void clip(Band band, float width, std::span<const BorderLine> borders, bool header, bool afterHeader) {
        float pad = 0;
        for (const auto& line : borders) pad = std::max(pad, .5f * line.edge.width);
        // Only outside edges have room for the other half of a stroke.
        float top = afterHeader ? band.top : band.top - pad;
        float bottom = header ? band.bottom : band.bottom + pad;
        emit(VectorCmdKind::ClipRect).rect = {-pad, top, width + 2 * pad, bottom - top};
    }

    void render(Band band, float offset, float scale, const TableBox* table = nullptr) {
        if (band.height() <= 0) return;
        auto& m = options.margins;
        auto borders = subset(layout.borders(), table ? &table->borders : nullptr);
        emit(VectorCmdKind::Save).transform = {scale, 0, 0, scale, m.left, m.top + scale * (offset - band.top)};
        clip(band, (options.width - m.left - m.right) / scale, borders, table != nullptr, !table && offset > 0);
        for (const auto& f : subset(layout.fills(), table ? &table->fills : nullptr))
            fill(band.clipped(f.rect), f.color);
        for (const auto& line : borders)
            if (band.owns(line)) border(line, band);
        drawLines(band, table);
        emit(VectorCmdKind::Restore);
    }

    void drawLines(Band band, const TableBox* table) {
        for (const auto& line : subset(layout.lines(), table ? &table->lines : nullptr)) {
            if (!band.contains(line.rect.y)) continue;
            for (std::size_t i = 0; i < line.runCount; ++i) draw(layout.runs()[line.firstRun + i]);
        }
    }
};

struct Headers {
    std::vector<const TableBox*> tables;
    float height{};

    Headers(const RichLayout& layout, float top) {
        for (const auto& t : layout.tables()) {
            if (t.headerBottom <= t.rect.y || top < t.headerBottom || top >= t.rect.bottom()) continue;
            tables.push_back(&t);
            height = std::max(height, t.headerBottom - t.rect.y);
        }
    }

    void render(Writer& writer, float scale) const {
        for (auto t : tables) {
            Band band{t->rect.y, t->headerBottom};
            writer.render(band, height - band.height(), scale, t);
        }
    }
};

// Overlapping lines in adjacent cells or floats must stay together.
std::vector<Band> lineBands(const RichLayout& layout) {
    std::vector<Band> sorted, merged;
    for (const auto& line : layout.lines()) sorted.push_back({line.rect.y, line.rect.bottom()});
    for (const auto& table : layout.tables()) {
        float top = table.rect.y;
        for (float bottom : table.groupBottoms) {
            sorted.push_back({top, bottom});
            top = bottom;
        }
    }
    std::sort(sorted.begin(), sorted.end(), [](Band a, Band b) { return a.top < b.top; });
    for (auto band : sorted) {
        if (!merged.empty() && band.top < merged.back().bottom)
            merged.back().bottom = std::max(merged.back().bottom, band.bottom);
        else merged.push_back(band);
    }
    return merged;
}

float pageEnd(const RichLayout& layout, const std::vector<Band>& bands, float start, float capacity) {
    float end = std::min(layout.height(), start + capacity);
    auto it = std::lower_bound(bands.begin(), bands.end(), end,
                               [](Band band, float y) { return band.bottom <= y; });
    if (it != bands.end() && it->top < end)
        end = it->top > start ? it->top : it->bottom;
    return end;
}

template<class Sink>
void paginateInto(const RichLayout& layout, const PageOptions& options, DocumentImageCache* cache, Sink sink) {
    auto m = options.margins;
    float w = options.width - m.left - m.right;
    float h = options.height - m.top - m.bottom;
    if (!(w > 0 && h > 0 && std::isfinite(w) && std::isfinite(h)))
        throw std::invalid_argument("Invalid printable area");
    auto bands = lineBands(layout);
    float fit = std::min(1.f, w / std::max(1.f, layout.width()));
    float start = 0;
    do {
        Headers repeat(layout, start);
        float capacity = h / fit - repeat.height;
        if (capacity <= 0) capacity = h / fit;
        float end = pageEnd(layout, bands, start, capacity);
        if (end <= start && layout.height() > start) throw std::invalid_argument("Page too small");
        float scale = std::min(fit, h / std::max(1.f, repeat.height + end - start));
        Writer writer{layout, options, cache};
        writer.page.width = options.width;
        writer.page.height = options.height;
        writer.page.background = {255, 255, 255, 255};
        repeat.render(writer, scale);
        writer.render({start, end}, repeat.height, scale);
        sink(std::move(writer.page));
        start = end;
    } while (start < layout.height());
}

} // namespace

std::vector<VectorRecording> DocumentPaginator::paginate(const RichLayout& layout, const PageOptions& options,
                                                          DocumentImageCache* images) {
    std::vector<VectorRecording> pages;
    paginateInto(layout, options, images, [&](auto&& page) { pages.push_back(std::move(page)); });
    return pages;
}

void DocumentPaginator::exportToPdf(pdf::PdfDocument& pdf, const RichLayout& layout,
                                     const PageOptions& options, DocumentImageCache* images) {
    paginateInto(layout, options, images, [&](const auto& page) { pdf.addPage(page); });
}

} // namespace nuski::richtext
