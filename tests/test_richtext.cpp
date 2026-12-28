// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/richtext/document_view.h>
#include <nuski/richtext/paginator.h>
#include <nuski/gfx/software_backend.h>
#include <nuski/ui/ui_context.h>

#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <utility>

namespace {
using namespace nuski;
using namespace nuski::richtext;

void check(bool ok, const char* what, int line) {
    if (ok) return;
    std::cerr << "test_richtext.cpp:" << line << " failed " << what << '\n';
    std::exit(1);
}
#define CHECK(expr) check((expr), #expr, __LINE__)

Block paragraph(std::string text) {
    Block b;
    b.text = std::move(text);
    return b;
}

Block linked() {
    auto b = paragraph("Link to Straße");
    InlineSpan span{};
    span.length = 4;
    span.style.href = "https://example.org/";
    span.style.underline = true;
    span.style.fontSizePx = 20;
    b.spans.push_back(span);
    return b;
}

bool rejected(const RichDocument& doc) {
    try {
        (void)doc.plainText();
        return false;
    } catch (const std::invalid_argument&) {
        return true;
    }
}

void limits() {
    RichDocument doc{{linked()}};
    doc.blocks[0].spans.push_back(doc.blocks[0].spans[0]);
    CHECK(rejected(doc));
    doc.blocks = {linked()};
    doc.blocks[0].text = "abcé";
    CHECK(rejected(doc));
    doc.blocks = {paragraph("leaf")};
    for (unsigned i = 1; i < RichDocument::maxDepth; ++i) {
        Block outer;
        outer.children = std::move(doc.blocks);
        doc.blocks.push_back(std::move(outer));
    }
    CHECK(doc.plainText() == "leaf");
    Block outer;
    outer.children = std::move(doc.blocks);
    doc.blocks.push_back(std::move(outer));
    CHECK(rejected(doc));
    doc.blocks = {Block{}};
    doc.blocks.front().kind = BlockKind::Table;
    doc.blocks.front().table.rows.emplace_back().cells.resize(RichDocument::maxTableCells + 1);
    CHECK(rejected(doc));
}

void invalidRanges() {
    RichDocument doc{{linked()}};
    auto& b = doc.blocks[0];
    b.spans[0].length = std::string::npos;
    CHECK(rejected(doc));
    b.spans[0].length = 0;
    b.spans[0].isImage = true;
    CHECK(rejected(doc));
    b.text = "x\ny";
    b.spans[0].length = 3;
    CHECK(rejected(doc));
    b.spans.clear();
    b.kind = BlockKind::Hr;
    CHECK(rejected(doc));
    b.kind = BlockKind::Table;
    CHECK(rejected(doc));
    b.text.clear();
    b.table.rows.emplace_back().cells.emplace_back().rowSpan = 0;
    CHECK(rejected(doc));
    b.kind = BlockKind::Paragraph;
    CHECK(rejected(doc));
    b.table.rows.clear();
    b.text = "\xff";
    CHECK(rejected(doc));
}

void inlineText(gfx::FontCollection& fonts) {
    RichDocument doc{{linked(), paragraph("אבג abc"), paragraph("  x   y  z\n  end ")}};
    doc.blocks[0].style.margins.bottom = 8;
    doc.blocks[1].style.margins.top = 5;
    doc.blocks[1].style.direction = gfx::BidiDirection::Rtl;
    doc.blocks[2].kind = BlockKind::Pre;
    auto l = RichLayoutEngine::layout(doc, fonts, 300, 14, 2);
    CHECK(l.lines().size() == 4);
    CHECK(l.lines()[1].rect.y == l.lines()[0].rect.bottom() + 8);
    CHECK(l.selectedPlainText(l.end(), {}) == doc.plainText());
    CHECK(l.findText("STRASSE").size() == 1);
    CHECK(l.findText("STRASSE").front().end.utf8Offset == doc.blocks[0].text.size());
    auto match = l.findText("אבג").at(0);
    CHECK(!match.rects.empty());
    auto rect = match.rects.front();
    CHECK(l.hitTest({rect.right() - .1f, rect.y + 2}) == match.start);
    auto narrow = RichLayoutEngine::layout(doc, fonts, 29);
    CHECK(narrow.lines().size() > l.lines().size());
    CHECK(narrow.lines().back().rect.width > 29);
    CHECK(narrow.findText("Link to").front().rects.size() >= 2);
    CHECK(l.selectionRects({}, {}).empty());
    CHECK(l.findText("").empty());
    CHECK(l.findText("\xff").empty());
    CHECK(l.selectedPlainText({1, 1}, {1, 2}) == "א");
    CHECK(l.selectedPlainText({99, 1}, {99, 2}).empty());
}

void nested(gfx::FontCollection& fonts) {
    auto item = linked();
    item.kind = BlockKind::ListItem;
    item.style.listMarker = ListMarker::Decimal;
    item.style.listIndex = 7;
    item.spans.front().style.verticalAlign = VerticalAlign::Super;
    Block quote;
    quote.kind = BlockKind::Blockquote;
    quote.style.padding.left = 2;
    quote.style.background = Color{100, 120, 140};
    quote.children = {paragraph("before"), item};
    RichDocument doc{{quote}};
    auto l = RichLayoutEngine::layout(doc, fonts, 280);
    CHECK(l.lines()[0].rect.x == 23);
    CHECK(l.lines()[1].rect.x == 44);
    CHECK(l.runs()[1].marker);
    CHECK(l.runs()[1].altText == "7.");
    CHECK(l.runs()[2].baseline < l.runs().back().baseline);
    CHECK(l.selectedPlainText({}, l.end()) == doc.plainText());
    CHECK(!l.fills().empty());
}

void flow(gfx::FontCollection& fonts) {
    auto left = paragraph("L"), right = paragraph("R");
    left.style.floatMode = FloatMode::Left;
    left.style.widthPx = 40;
    left.style.padding.bottom = 24;
    right.style.floatMode = FloatMode::Right;
    right.style.widthPx = 30;
    auto clear = paragraph("clear");
    clear.style.clear = ClearMode::Both;
    auto l = RichLayoutEngine::layout({{left, right, paragraph("text"), clear}}, fonts, 180);
    CHECK(l.lines()[1].rect.x == 150);
    CHECK(l.lines()[2].rect.x == 40);
    CHECK(l.lines()[3].rect.y >= l.lines()[0].rect.bottom() + 24);
    Block row;
    row.kind = BlockKind::Container;
    row.style.flexRow = true;
    row.style.flexGap = 10;
    row.children = {paragraph("one"), paragraph("two")};
    auto flex = RichLayoutEngine::layout({{row}}, fonts, 180);
    CHECK(flex.lines()[1].rect.x == 95);
    CHECK(flex.lines()[1].rect.y == flex.lines()[0].rect.y);
}

TableCell cell(std::string text) {
    TableCell c;
    c.blocks.push_back(paragraph(std::move(text)));
    Border edge{1, {20, 30, 40}, BorderStyle::Dashed};
    c.style.borders = {edge, edge, edge, edge};
    c.style.padding = {2, 2, 2, 2};
    return c;
}

Block table() {
    Block t;
    t.kind = BlockKind::Table;
    t.table.borderCollapse = true;
    auto header = cell("HEADER");
    header.colSpan = 2;
    t.table.rows.push_back({true, {header}});
    auto first = cell("widecontent");
    first.rowSpan = 2;
    t.table.rows.push_back({false, {first, cell("x")}});
    t.table.rows.push_back({false, {cell("y")}});
    return t;
}

bool sameBox(gfx::RectF a, gfx::RectF b) {
    return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
}

bool nearFloat(float a, float b) { return std::abs(a - b) <= 1e-3f; }

bool nearBox(gfx::RectF a, gfx::RectF b) {
    return nearFloat(a.x, b.x) && nearFloat(a.y, b.y) &&
           nearFloat(a.width, b.width) && nearFloat(a.height, b.height);
}

void compareTables(const RichLayout& actual, const RichLayout& cold) {
    CHECK(actual.tables().size() == cold.tables().size());
    for (std::size_t i = 0; i < cold.tables().size(); ++i) {
        const auto& a = actual.tables()[i];
        const auto& b = cold.tables()[i];
        CHECK(nearBox(a.rect, b.rect));
        CHECK(nearFloat(a.headerBottom, b.headerBottom));
        CHECK(a.rowBottoms.size() == b.rowBottoms.size());
        CHECK(std::ranges::equal(a.rowBottoms, b.rowBottoms, nearFloat));
        CHECK(a.cells.size() == b.cells.size());
        CHECK(std::ranges::equal(a.cells, b.cells, nearBox));
        CHECK(a.groupBottoms.size() == b.groupBottoms.size());
        CHECK(std::ranges::equal(a.groupBottoms, b.groupBottoms, nearFloat));
        CHECK(a.lines.first == b.lines.first && a.lines.count == b.lines.count);
        CHECK(a.fills.first == b.fills.first && a.fills.count == b.fills.count);
        CHECK(a.borders.first == b.borders.first && a.borders.count == b.borders.count);
    }
}

void compareLayout(const RichLayout& actual, const RichLayout& cold, bool exact = true) {
    auto cmpF = [&](float a, float b) { return exact ? a == b : nearFloat(a, b); };
    auto cmpB = [&](gfx::RectF a, gfx::RectF b) { return exact ? sameBox(a, b) : nearBox(a, b); };
    CHECK(cmpF(actual.width(), cold.width()));
    CHECK(cmpF(actual.height(), cold.height()));
    CHECK(std::ranges::equal(actual.blockBounds(), cold.blockBounds(), cmpB));
    CHECK(actual.lines().size() == cold.lines().size());
    for (std::size_t i = 0; i < cold.lines().size(); ++i) {
        CHECK(cmpB(actual.lines()[i].rect, cold.lines()[i].rect));
        CHECK(actual.lines()[i].firstRun == cold.lines()[i].firstRun);
        CHECK(actual.lines()[i].runCount == cold.lines()[i].runCount);
    }
    CHECK(actual.runs().size() == cold.runs().size());
    for (std::size_t i = 0; i < cold.runs().size(); ++i) {
        const auto& a = actual.runs()[i];
        const auto& b = cold.runs()[i];
        CHECK(a.start == b.start && a.end == b.end);
        CHECK(cmpF(a.baseline, b.baseline) && cmpB(a.rect, b.rect));
        CHECK(a.style.href == b.style.href);
        CHECK(actual.hitTest({b.rect.x, b.baseline}) == cold.hitTest({b.rect.x, b.baseline}));
    }
    CHECK(actual.fills().size() == cold.fills().size());
    for (std::size_t i = 0; i < cold.fills().size(); ++i)
        CHECK(cmpB(actual.fills()[i].rect, cold.fills()[i].rect));
    CHECK(actual.borders().size() == cold.borders().size());
    for (std::size_t i = 0; i < cold.borders().size(); ++i) {
        CHECK(cmpF(actual.borders()[i].from.y, cold.borders()[i].from.y));
        CHECK(cmpF(actual.borders()[i].to.y, cold.borders()[i].to.y));
    }
    compareTables(actual, cold);
}

void incrementalLayout(gfx::FontCollection& fonts, bool withTable) {
    auto item = linked();
    item.kind = BlockKind::ListItem;
    item.style.listMarker = ListMarker::Decimal;
    item.style.background = Color{11, 25, 45};
    item.style.borders.bottom = {1.5f, {45, 78, 34}, BorderStyle::Solid};
    item.spans.front().style.background = Color{67, 89, 23};
    RichDocument doc{{paragraph("first"), item, paragraph("אבג דהו"), item}};
    if (withTable) {
        doc.blocks.push_back(table());
        Block noHeader;
        noHeader.kind = BlockKind::Table;
        noHeader.table.rows.push_back({false, {cell("body-only")}});
        doc.blocks.push_back(std::move(noHeader));
        Block wrap;
        wrap.kind = BlockKind::Container;
        wrap.children = {paragraph("inside container")};
        doc.blocks.push_back(std::move(wrap));
    }
    auto cache = richtext::detail::createRichLayoutCache();
    auto layout = richtext::detail::layoutCached(doc, fonts, 123, 14, 1, nullptr, nullptr, *cache);
    for (auto text : {"Link to a much longer paragraph with more lines", "Link"}) {
        auto glyphs = layout.runs().front().shaped.glyphs.data();
        doc.blocks[1].text = text;
        layout = richtext::detail::layoutCachedPatch(doc, fonts, 123, 14, 1, nullptr, nullptr,
                                                      *cache, std::move(layout), 1);
        CHECK(layout.runs().front().shaped.glyphs.data() == glyphs);
        compareLayout(layout, RichLayoutEngine::layout(doc, fonts, 123), !withTable);
    }
}

void incrementalTableCellPatch(gfx::FontCollection& fonts) {
    RichDocument doc{{paragraph("head"), table(), paragraph("tail")}};
    auto cache = richtext::detail::createRichLayoutCache();
    auto layout = richtext::detail::layoutCached(doc, fonts, 180, 14, 1, nullptr, nullptr, *cache);
    auto headGlyphs = layout.runs().front().shaped.glyphs.data();
    doc.blocks[1].table.rows[1].cells[1].blocks.front().text = "much longer cell text wrapping";
    layout = richtext::detail::layoutCachedPatch(doc, fonts, 180, 14, 1, nullptr, nullptr,
                                                  *cache, std::move(layout), 1);
    CHECK(layout.runs().front().shaped.glyphs.data() == headGlyphs);
    compareLayout(layout, RichLayoutEngine::layout(doc, fonts, 180), false);
    CHECK(layout.selectedPlainText({}, layout.end()) == doc.plainText());
    // Structural row addition inside the table changes textBlockCount and falls back cleanly.
    doc.blocks[1].table.rows.push_back({false, {cell("extra"), cell("row")}});
    layout = richtext::detail::layoutCachedPatch(doc, fonts, 180, 14, 1, nullptr, nullptr,
                                                  *cache, std::move(layout), 1);
    CHECK(layout.runs().front().shaped.glyphs.data() != headGlyphs);
    compareLayout(layout, RichLayoutEngine::layout(doc, fonts, 180), false);
    CHECK(layout.selectedPlainText({}, layout.end()) == doc.plainText());
}

void incrementalFloatFallback(gfx::FontCollection& fonts) {
    Block floated = paragraph("float");
    floated.style.floatMode = FloatMode::Left;
    floated.style.widthPx = 40;
    RichDocument doc{{paragraph("head"), floated, paragraph("tail")}};
    auto cache = richtext::detail::createRichLayoutCache();
    auto layout = richtext::detail::layoutCached(doc, fonts, 123, 14, 1, nullptr, nullptr, *cache);
    auto glyphs = layout.runs().front().shaped.glyphs.data();
    doc.blocks[2].text = "updated tail wrapping around";
    layout = richtext::detail::layoutCachedPatch(doc, fonts, 123, 14, 1, nullptr, nullptr,
                                                  *cache, std::move(layout), 2);
    CHECK(layout.runs().front().shaped.glyphs.data() != glyphs);
    compareLayout(layout, RichLayoutEngine::layout(doc, fonts, 123));
}

void tables(gfx::FontCollection& fonts) {
    auto t = table();
    RichDocument doc{{t}};
    CHECK(doc.plainText() == "HEADER\nwidecontent\tx\ny");
    auto l = RichLayoutEngine::layout(doc, fonts, 240);
    auto& cells = l.tables().front().cells;
    CHECK(cells[0].width == cells[1].width + cells[2].width);
    CHECK(cells[1].bottom() == cells[3].bottom());
    CHECK(cells[2].x == cells[3].x);
    CHECK(cells[1].width > cells[2].width);
    CHECK(l.borders().size() < 16);
    t.table.fixedLayout = true;
    auto fixed = RichLayoutEngine::layout({{t}}, fonts, 240);
    CHECK(fixed.tables().front().cells[1].width == 120);
    t.table.borderCollapse = false;
    auto spaced = RichLayoutEngine::layout({{t}}, fonts, 240);
    CHECK(spaced.tables().front().cells[1].right() < spaced.tables().front().cells[2].x);
    t.table.rows = {{false, {TableCell{}, cell("tail")}}};
    t.table.rows[0].cells[0].style.widthPercent = 25;
    t.table.cellSpacing = 0;
    auto empty = RichLayoutEngine::layout({{t}}, fonts, 240);
    CHECK(empty.tables().front().cells[0].width == 60);
    CHECK(empty.selectedPlainText({}, empty.end()) == "\ttail");
}

void floatIntervals(gfx::FontCollection& fonts) {
    auto before = paragraph("before"), left = paragraph("float");
    before.style.margins.bottom = 6;
    left.style.floatMode = FloatMode::Left;
    left.style.widthPx = 90;
    left.style.margins.top = 8;
    left.style.padding.bottom = 24;
    auto l = RichLayoutEngine::layout({{before, left, paragraph("text")}}, fonts, 160);
    CHECK(l.lines()[1].rect.y == l.lines()[0].rect.bottom() + 14);
    CHECK(l.lines()[2].rect.x == 90);
    auto t = RichLayoutEngine::layout({{left, table()}}, fonts, 160);
    CHECK(t.tables()[0].rect.y >= t.lines()[0].rect.bottom() + 24);
    CHECK(t.tables()[0].rect.x == 0);

    Block wrapper;
    wrapper.kind = BlockKind::Container;
    wrapper.children = {paragraph("inside")};
    wrapper.children[0].style.widthPx = 100;
    auto c = RichLayoutEngine::layout({{left, wrapper}}, fonts, 160);
    CHECK(c.lines()[1].rect.y >= c.lines()[0].rect.bottom() + 24);
    auto tall = linked();
    tall.spans[0].style.fontSizePx = 40;
    left.style.margins.top = 30;
    auto overlap = RichLayoutEngine::layout({{left, tall}}, fonts, 250);
    CHECK(overlap.lines()[1].rect.x == 90);
}

void lowerShelf(gfx::FontCollection& fonts) {
    auto first = paragraph("L"), second = paragraph("R");
    first.style.floatMode = FloatMode::Left;
    first.style.widthPx = 30;
    second.style.floatMode = FloatMode::Right;
    second.style.widthPx = 140;
    second.style.clear = ClearMode::Both;
    auto large = linked();
    large.spans[0].style.fontSizePx = 40;
    auto lines = RichLayoutEngine::layout({{first, second, large}}, fonts, 180);
    CHECK(lines.lines()[2].rect.y >= lines.lines()[1].rect.bottom());
    Block wrapper;
    wrapper.kind = BlockKind::Container;
    wrapper.children = {paragraph("a"), paragraph("b")};
    wrapper.style.minWidth = 120;
    auto blocks = RichLayoutEngine::layout({{first, second, wrapper}}, fonts, 180);
    CHECK(blocks.lines()[2].rect.y >= blocks.lines()[1].rect.bottom());
}

void floatMargins(gfx::FontCollection& fonts) {
    auto first = paragraph("L"), next = paragraph("R");
    first.style.floatMode = FloatMode::Left;
    first.style.widthPx = 55;
    first.style.margins.bottom = 3;
    next.style.floatMode = FloatMode::Right;
    next.style.margins.top = 12;
    next.style.margins.bottom = 4;
    for (auto clear : {ClearMode::Left, ClearMode::None}) {
        next.style.clear = clear;
        next.style.widthPx = clear == ClearMode::Left ? 40.f : 130.f;
        auto l = RichLayoutEngine::layout({{first, next, paragraph("side")}}, fonts, 180);
        CHECK(l.lines()[1].rect.y == l.lines()[0].rect.bottom() + 15);
        CHECK(l.lines()[2].rect.x == 55);
        CHECK(l.lines()[2].rect.y == 0);
        CHECK(l.height() == l.lines()[1].rect.bottom() + 4);
    }

    // The third float's border box would fit beside L, but its bottom
    // margin reaches the lower shelf occupied by R.
    auto third = paragraph("C");
    third.style.floatMode = FloatMode::Left;
    third.style.widthPx = 100;
    third.style.margins.bottom = 8;
    auto l = RichLayoutEngine::layout({{first, next, third}}, fonts, 180);
    CHECK(l.lines()[2].rect.y == l.lines()[1].rect.bottom() + 4);
}

void fractionalBorders(gfx::FontCollection& fonts) {
    auto t = table();
    t.table.fixedLayout = true;
    t.table.rows = {{false, {cell("a"), cell("b"), cell("c")}},
                    {false, {cell("d"), cell("e"), cell("f")}}};
    t.style.margins.left = .37f;
    t.style.borders.top = {4, {30, 40, 50}, BorderStyle::Solid};
    t.style.borders.left = {.5f, {}, BorderStyle::Solid};
    t.table.rows[0].cells[0].style.borders.right.width = 2;
    auto l = RichLayoutEngine::layout({{t}}, fonts, 216.125f);
    CHECK(l.borders().size() == 17);
    CHECK(std::count_if(l.borders().begin(), l.borders().end(), [](const auto& edge) {
        return edge.edge.width == 4;
    }) == 3);
    CHECK(std::count_if(l.borders().begin(), l.borders().end(), [](const auto& edge) {
        return edge.edge.width == 2;
    }) == 1);
}

int occurrences(const gfx::VectorRecording& page, std::string_view text) {
    return int(std::count_if(page.commands.begin(), page.commands.end(),
                             [&](const auto& cmd) { return cmd.utf8Text == text; }));
}

void spacedPages(gfx::FontCollection& fonts) {
    auto t = table();
    t.table.borderCollapse = false;
    t.table.cellSpacing = 7;
    for (int i = 0; i < 4; ++i) t.table.rows.push_back({false, {cell("body")}});
    auto l = RichLayoutEngine::layout({{t}}, fonts, 200);
    auto pages = DocumentPaginator::paginate(l, {210, l.tables()[0].rowBottoms[1] + 1, {}});
    CHECK(pages.size() > 2);
    CHECK(occurrences(pages[0], "x") == 1);
    CHECK(occurrences(pages[0], "y") == 1);
    CHECK(pages[0].commands[0].transform.d < 1);
    for (const auto& page : pages) {
        CHECK(occurrences(page, "HEADER") == 1);
        CHECK(occurrences(page, "widecontent") + occurrences(page, "body") > 0);
    }
    auto intro = paragraph("intro");
    intro.style.padding.bottom = 23;
    auto near = RichLayoutEngine::layout({{intro, t}}, fonts, 200);
    pages = DocumentPaginator::paginate(near, {210, near.tables()[0].headerBottom - 3, {}});
    CHECK(occurrences(pages[0], "intro") == 1);
    CHECK(occurrences(pages[0], "HEADER") == 0);
    CHECK(occurrences(pages[1], "HEADER") == 1);
    CHECK(occurrences(pages[1], "widecontent") == 1);
}

void scopedHeader(gfx::FontCollection& fonts) {
    auto t = table();
    for (int i = 0; i < 6; ++i) t.table.rows.push_back({false, {cell("body")}});
    t.table.rows.front().cells.front().style.borders.top.width = 6;
    Block row;
    row.kind = BlockKind::Container;
    row.style.flexRow = true;
    row.children = {paragraph("sibling"), t};
    row.children.front().style.background = Color{13, 14, 15};
    auto l = RichLayoutEngine::layout({{row}}, fonts, 400);
    auto pages = DocumentPaginator::paginate(l, {420, 84, {5, 5, 5, 5}});
    CHECK(pages.size() > 1);
    CHECK(occurrences(pages[0], "sibling") == 1);
    CHECK(occurrences(pages[1], "sibling") == 0);
    CHECK(occurrences(pages[1], "HEADER") == 1);
    CHECK(std::none_of(pages[1].commands.begin(), pages[1].commands.end(), [](const auto& cmd) {
        return cmd.paint.color.r == 13;
    }));
    auto& clip = pages[1].commands.at(1);
    CHECK(clip.kind == gfx::VectorCmdKind::ClipRect);
    CHECK(clip.rect.x <= -3);
    CHECK(clip.rect.y <= -3);
    CHECK(clip.rect.bottom() == l.tables()[0].headerBottom);
}

int strokes(const gfx::VectorRecording& page, unsigned red) {
    return int(std::count_if(page.commands.begin(), page.commands.end(), [&](const auto& cmd) {
        return cmd.kind == gfx::VectorCmdKind::StrokePath && cmd.paint.color.r == red;
    }));
}

void seamClips(const gfx::VectorRecording& page, float headerBottom, float bodyTop) {
    int clips = 0, backgrounds = 0;
    for (const auto& cmd : page.commands) {
        if (cmd.kind == gfx::VectorCmdKind::ClipRect) {
            if (++clips == 1) CHECK(cmd.rect.bottom() == headerBottom);
            else CHECK(cmd.rect.y == bodyTop);
        }
        if (cmd.kind != gfx::VectorCmdKind::FillRect) continue;
        if (cmd.paint.color.r == 101) ++backgrounds;
        if (clips == 1) CHECK(cmd.rect.bottom() <= headerBottom);
        else CHECK(cmd.rect.y >= bodyTop);
    }
    CHECK(clips == 2);
    CHECK(backgrounds == 2);
}

void seamBorders(gfx::FontCollection& fonts) {
    auto t = table();
    t.style.background = Color{101, 0, 0};
    t.table.cellSpacing = 0;
    auto header = cell("head"), first = cell("first"), second = cell("second");
    header.style.background = Color{102, 0, 0};
    header.style.borders.bottom = {8, {103, 0, 0}, BorderStyle::Solid};
    first.style.borders.top = {2, {104, 0, 0}, BorderStyle::Solid};
    first.style.borders.bottom = {6, {105, 0, 0}, BorderStyle::Solid};
    second.style.borders.top = {4, {106, 0, 0}, BorderStyle::Solid};
    for (bool collapsed : {false, true}) {
        t.table.borderCollapse = collapsed;
        for (float width : {4.f, 10.f}) {
            second.style.borders.top.width = width;
            t.table.rows = {{true, {header}}, {false, {first}}, {false, {second}}};
            auto l = RichLayoutEngine::layout({{t}}, fonts, 200);
            auto& box = l.tables().front();
            auto pages = DocumentPaginator::paginate(l, {220, box.rowBottoms[1] + 1, {}});
            CHECK(pages.size() == 2);
            CHECK(strokes(pages[0], 106) == 0);
            CHECK(strokes(pages[0], 105) == int(!collapsed || width < 6));
            CHECK(strokes(pages[1], 103) == 1);
            CHECK(strokes(pages[1], 104) == 0);
            CHECK(strokes(pages[1], 105) == 0);
            CHECK(strokes(pages[1], 106) == int(!collapsed || width > 6));
            seamClips(pages[1], box.headerBottom, box.rowBottoms[1]);
        }
    }
}

void verticalBorders(gfx::FontCollection& fonts) {
    auto t = table();
    t.table.borderCollapse = false;
    t.style.borders.left = {8, {107, 0, 0}, BorderStyle::Solid};
    t.table.rows = {{true, {cell("head")}}, {false, {cell("one")}}, {false, {cell("two")}}};
    auto layout = RichLayoutEngine::layout({{t}}, fonts, 200);
    const auto& box = layout.tables().front();
    float split = box.rowBottoms[1];
    auto pages = DocumentPaginator::paginate(layout, {220, split + 1, {}});
    CHECK(pages.size() == 2);
    CHECK(strokes(pages[0], 107) == 1);
    CHECK(strokes(pages[1], 107) == 2);
    std::vector<std::pair<float, float>> segments;
    for (const auto& page : pages) {
        for (const auto& cmd : page.commands) {
            if (cmd.kind != gfx::VectorCmdKind::StrokePath || cmd.paint.color.r != 107) continue;
            CHECK(cmd.path.points.size() == 2);
            segments.emplace_back(cmd.path.points.front().y, cmd.path.points.back().y);
        }
    }
    CHECK((segments[0] == std::pair{box.rect.y, split}));
    CHECK((segments[1] == std::pair{box.rect.y, box.headerBottom}));
    CHECK((segments[2] == std::pair{split, box.rect.bottom()}));
}

void unicodeRuns(gfx::FontCollection& fonts) {
    auto l = RichLayoutEngine::layout({{paragraph("q\u0301"), paragraph("אבג"), paragraph("office")}}, fonts, 240);
    auto pages = DocumentPaginator::paginate(l);
    auto& page = pages.at(0);
    CHECK(occurrences(page, "q\u0301") == 1);
    CHECK(occurrences(page, "אבג") == 1);
    CHECK(occurrences(page, "office") == 1);
    for (const auto& cmd : page.commands) {
        if (cmd.utf8Text == "q\u0301") {
            CHECK(cmd.glyphs.size() == 2);
            CHECK(cmd.glyphs[0].unicode == U'q');
            CHECK(cmd.glyphs[1].unicode == U'\u0301');
        }
        if (cmd.utf8Text == "אבג") CHECK(cmd.glyphs.front().unicode == U'ג');
    }
    auto search = RichLayoutEngine::layout({{paragraph("Straße")}}, fonts, 200);
    CHECK(search.findText("s").size() == 1);
    CHECK(search.findText("se").empty());
    CHECK(search.findText("as").empty());
    auto m = search.findText("ss").at(0);
    CHECK(search.selectedPlainText(m.start, m.end) == "ß");
}

void childMarker(gfx::FontCollection& fonts) {
    Block item;
    item.kind = BlockKind::ListItem;
    item.style.listMarker = ListMarker::Decimal;
    item.style.listIndex = 10000;
    item.children = {paragraph("first"), paragraph("second")};
    auto l = RichLayoutEngine::layout({{item}}, fonts, 200);
    CHECK(l.runs().size() == 3);
    CHECK(l.runs()[0].marker);
    CHECK(l.runs()[0].rect.x >= 0);
    CHECK(l.runs()[0].rect.right() <= l.runs()[1].rect.x);
    CHECK(l.runs()[0].baseline == l.runs()[1].baseline);
    CHECK(occurrences(DocumentPaginator::paginate(l).front(), "10000.") == 1);
    auto front = linked(), back = linked();
    front.spans[0].style.href.clear();
    back.style.margins.top = -20;
    auto overlap = RichLayoutEngine::layout({{front, back}}, fonts, 300);
    CHECK(!overlap.linkAt({2, overlap.lines()[1].rect.y + 1}).empty());
    front.spans[0].style.href = "lower";
    back.spans[0].style.href = "upper";
    overlap = RichLayoutEngine::layout({{front, back}}, fonts, 300);
    auto point = gfx::PointF{2, overlap.lines()[1].rect.y + 1};
    CHECK(point.y < overlap.runs().front().rect.bottom());
    CHECK(overlap.linkAt(point) == "upper");
    back.spans[0].style.href.clear();
    CHECK(RichLayoutEngine::layout({{front, back}}, fonts, 300).linkAt(point) == "lower");
}

void columnMarkers(gfx::FontCollection& fonts) {
    Block item;
    item.kind = BlockKind::ListItem;
    item.style.listMarker = ListMarker::Decimal;
    item.style.listIndex = 123456789;
    item.style.padding.left = 7;
    item.style.borders.left = {3, {}, BorderStyle::Solid};
    item.children = {paragraph("item")};
    Block row;
    row.kind = BlockKind::Container;
    row.style.flexRow = true;
    row.children = {paragraph("left"), item};
    auto flex = RichLayoutEngine::layout({{row}}, fonts, 400);
    CHECK(flex.runs()[1].marker);
    CHECK(flex.runs()[1].rect.x == 210);
    CHECK(flex.runs()[1].rect.right() < flex.runs()[2].rect.x);

    auto t = table();
    t.table.fixedLayout = true;
    t.table.rows = {{false, {cell("left"), cell("")}}};
    t.table.rows[0].cells[1].blocks = {item};
    auto l = RichLayoutEngine::layout({{t}}, fonts, 400);
    CHECK(l.runs()[1].marker);
    CHECK(l.runs()[1].rect.x == l.tables()[0].cells[1].x + 12.5f);
    CHECK(l.runs()[1].rect.right() < l.runs()[2].rect.x);
}

void pageBounds(gfx::FontCollection& fonts) {
    auto doc = RichLayoutEngine::layout({{paragraph("A\nB")}}, fonts, 80, 48);
    PageOptions options{80, 20, {}};
    auto recordings = DocumentPaginator::paginate(doc, options);
    CHECK(recordings.size() == 2);
    CHECK(recordings.front().commands.front().transform.d < 1);
    options.height = 0;
    try {
        (void)DocumentPaginator::paginate(doc, options);
        CHECK(false);
    } catch (const std::invalid_argument&) {}
}

void pages(gfx::FontCollection& fonts) {
    auto t = table();
    for (int i = 0; i < 18; ++i) t.table.rows.push_back({false, {cell("body"), cell("row")}});
    auto layout = RichLayoutEngine::layout({{t}}, fonts, 200);
    PageOptions options{240, 108, {8, 8, 8, 8}};
    auto pages = DocumentPaginator::paginate(layout, options);
    CHECK(pages.size() > 2);
    int body = 0;
    for (const auto& page : pages) {
        int headers = 0;
        bool dashed = false;
        for (const auto& cmd : page.commands) {
            if (cmd.utf8Text == "HEADER") {
                ++headers;
                CHECK(cmd.glyphs.front().glyphId == fonts.primary().glyphId(U'H'));
                CHECK(cmd.glyphs.front().unicode == U'H');
            }
            if (cmd.utf8Text == "body") ++body;
            if (!cmd.stroke.dashes.empty()) dashed = true;
        }
        CHECK(headers == 1);
        CHECK(dashed);
    }
    CHECK(body == 18);
    pdf::PdfDocument pdf;
    CHECK(pdf.registerTrueTypeFontFile(options.fontName, NUSKI_TEST_FONT));
    DocumentPaginator::exportToPdf(pdf, layout, options);
    CHECK(pdf.pageCount() == pages.size());
    auto bytes = pdf.finalize();
    std::string str(bytes.begin(), bytes.end());
    CHECK(str.starts_with("%PDF-1.4"));
    CHECK(str.find("/CIDFontType2") != str.npos);
    CHECK(str.find("/ToUnicode") != str.npos);
    CHECK(str.find("%%EOF") != str.npos);
}

void view(ui::UiContext& ctx) {
    DocumentView v({{linked()}});
    gfx::DrawList list;
    ctx.RenderFrame(v, list, 240, 100);
    gfx::SoftwareBackend sw;
    CHECK(sw.resize(240, 100));
    sw.render(list, ctx.glyphs.atlas, ctx.sprites.atlas);
    CHECK(ctx.glyphs.rasterizations > 0);
    std::string link;
    v.keep(v.linkActivated.connect([&](std::string s) { link = s; }));
    v.onMove({2, 4}, ctx);
    CHECK(v.cursorShape() == window::CursorShape::Pointer);
    window::PointerButtonEvent press{2, 4, window::MouseButton::Left, true};
    auto release = press;
    release.pressed = false;
    v.onPointer(press, ctx);
    v.onPointer(release, ctx);
    CHECK(link == "https://example.org/");
    link.clear();
    v.onPointer(press, ctx);
    v.onMove({180, 4}, ctx);
    release.x = 180;
    v.onPointer(release, ctx);
    CHECK(link.empty());
    window::KeyEvent key{};
    key.pressed = true;
    key.key = window::Key::C;
    key.mods = window::ModCtrl;
    CHECK(v.onKey(key, ctx));
    CHECK(ctx.paste() == linked().text);
    press.clickCount = 2;
    v.onPointer(press, ctx);
    CHECK(v.selectedPlainText() == "Link");
    v.onCancel();
    key.key = window::Key::A;
    CHECK(v.onKey(key, ctx));
    CHECK(v.selectedPlainText() == linked().text);
    v.setFindQuery("link");
    CHECK(v.nextFindMatch());
    CHECK(v.prevFindMatch());
    v.setZoom(5);
    CHECK(v.zoom() == 3);
    v.setDocument({});
    CHECK(v.selectedPlainText().empty());
    CHECK(!v.nextFindMatch());
}

void images(ui::UiContext& ctx) {
    gfx::DocumentImageCache cache;
    gfx::Image image{1025, 2, std::vector<std::uint8_t>(1025 * 2 * 4, 255)};
    CHECK(cache.insert(42, "photo", image));
    auto b = paragraph("\ufffc");
    InlineSpan span{};
    span.length = b.text.size();
    span.isImage = true;
    span.imageKey = "photo";
    b.spans.push_back(span);
    DocumentView v({{b}, 42}, &cache);
    gfx::DrawList list;
    ctx.RenderFrame(v, list, 200, 80);
    CHECK(ctx.sprites.atlas.pageCount() <= 4);
    CHECK(v.onScroll({0, 0, 900, 0}, ctx));
    CHECK(v.scrollOffset().x == 825);
    CHECK(!v.canConsumeScroll(std::numeric_limits<float>::quiet_NaN(), 0));
    auto pages = DocumentPaginator::paginate(v.layout(), {}, &cache);
    auto& cmds = pages.front().commands;
    CHECK(std::count_if(cmds.begin(), cmds.end(), [](const auto& cmd) {
        return cmd.kind == gfx::VectorCmdKind::DrawImageRgba;
    }) == 2);
    cache.clear();
    ctx.RenderFrame(v, list, 200, 80);
    v.setImageCache(nullptr);
    ctx.RenderFrame(v, list, 200, 80);
    CHECK(v.scrollOffset().x == 0);
}

std::vector<gfx::DrawPrim> sprites(const gfx::DrawList& list) {
    std::vector<gfx::DrawPrim> out;
    for (auto& prim : list.prims())
        if (prim.kind == unsigned(gfx::PrimKind::SpriteRgba)) out.push_back(prim);
    return out;
}

void gradient(ui::UiContext& ctx) {
    gfx::DocumentImageCache cache;
    gfx::Image image{512, 512, std::vector<std::uint8_t>(512 * 512 * 4, 255)};
    for (unsigned i = 0; i < 512 * 512; ++i) {
        image.pixels[i * 4] = std::uint8_t(i % 512 / 2);
        image.pixels[i * 4 + 1] = std::uint8_t(i / 1024);
    }
    CHECK(cache.insert(11, "gradient", image));
    auto b = paragraph("\ufffc");
    InlineSpan span{};
    span.length = b.text.size();
    span.isImage = true;
    span.imageKey = "gradient";
    b.spans.push_back(span);
    DocumentView v({{b}, 11}, &cache);
    gfx::DrawList list;
    ctx.RenderFrame(v, list, 512, 512);
    CHECK(list.prims().size() < 32);
    CHECK(sprites(list).size() == 1);
    gfx::SoftwareBackend sw;
    CHECK(sw.resize(512, 512, gfx::FramebufferFormat::RGBA8));
    sw.render(list, ctx.glyphs.atlas, ctx.sprites.atlas);
    CHECK(sw.pixels()[4 * 400] == 200);
    CHECK(sw.pixels()[4 * 512 * 100 + 1] == 50);
    auto page = sprites(list).front().atlas_page;
    auto serial = ctx.sprites.atlas.pageMutationSerial(page);
    ctx.RenderFrame(v, list, 512, 512);
    CHECK(ctx.sprites.atlas.pageMutationSerial(page) == serial);
    image.pixels[0] = 91;
    CHECK(cache.insert(11, "gradient", image));
    ctx.RenderFrame(v, list, 512, 512);
    sw.render(list, ctx.glyphs.atlas, ctx.sprites.atlas);
    CHECK(sw.pixels()[0] == 91);
    cache.clear();
    ctx.RenderFrame(v, list, 512, 512);
    CHECK(sprites(list).empty());

    image = {5120, 4, std::vector<std::uint8_t>(5120 * 4 * 4, 255)};
    CHECK(cache.insert(12, "gradient", image));
    b.spans[0].imgWidth = 401;
    b.spans[0].imgHeight = 8;
    v.setDocument({{b}, 12});
    v.setZoom(1.13f);
    ctx.RenderFrame(v, list, 500, 40, 1.25f);
    auto tiles = sprites(list);
    CHECK(tiles.size() == 5);
    for (std::size_t i = 1; i < tiles.size(); ++i) CHECK(tiles[i - 1].x1 == tiles[i].x0);
    CHECK(ctx.sprites.atlas.pageCount() <= 4);
}

void imageRevisions() {
    gfx::DocumentImageCache images(8);
    gfx::Image pixel{1, 1, {32, 42, 52, 255}};
    CHECK(images.revision() == 0);
    CHECK(images.insert(1, "a", pixel));
    CHECK(images.insert(1, "b", pixel));
    auto b = images.entryRevision(1, "b");
    CHECK(images.entryRevision(1, "a") != 0);
    CHECK(images.insert(2, "a", pixel));
    CHECK(images.entryRevision(1, "a") == 0);
    CHECK(images.entryRevision(1, "b") == b);
    auto revision = images.revision();
    CHECK(!images.insert(1, "b", {}));
    CHECK(!images.erase(1, "a"));
    CHECK(images.purgeGeneration(3) == 0);
    CHECK(images.revision() == revision);
    CHECK(images.purgeGeneration(1) == 1);
    CHECK(images.revision() == ++revision);
    CHECK(images.erase(2, "a"));
    CHECK(images.revision() == ++revision);
    images.clear();
    CHECK(images.revision() == ++revision);
}

void implicitAnchor(ui::UiContext& ctx) {
    gfx::DocumentImageCache cache;
    RichDocument doc;
    doc.blocks.resize(80, paragraph("An introduction to text wrapping across several columns."));
    doc.blocks[0] = paragraph("\ufffc");
    doc.blocks[0].spans.push_back({0, 3, {}, true, "photo", {}, 0, 0});
    DocumentView view(std::move(doc), &cache);
    gfx::DrawList list;
    ctx.RenderFrame(view, list, 620, 90);
    view.setScrollOffset({0, view.layout().blockBounds()[37].y + 3});
    auto verify = [&] {
        ctx.RenderFrame(view, list, 185, 90);
        CHECK(view.scrollOffset().y == view.layout().blockBounds()[37].y + 3);
    };
    verify();
    view.setZoom(1.5f);
    verify();
    gfx::Image photo{32, 90, std::vector<std::uint8_t>(32 * 90 * 4, 255)};
    CHECK(cache.insert(0, "photo", photo));
    verify();
    CHECK(view.layout().runs().front().rect.height == 90);
    photo.pixels[0] = 0;
    CHECK(cache.insert(0, "photo", photo));
    verify();
    std::swap(photo.width, photo.height);
    CHECK(cache.insert(0, "photo", photo));
    verify();
    CHECK(view.layout().runs().front().rect.height == 32);
    std::swap(photo.width, photo.height);
    CHECK(cache.insert(0, "photo", photo));
    view.setScrollOffset({0, 400});
    ctx.RenderFrame(view, list, 185, 90);
    CHECK(view.scrollOffset().y == 400);
}

void findAnchor(ui::UiContext& ctx) {
    RichDocument doc;
    doc.blocks.resize(40, paragraph("other"));
    for (auto i : {8, 15, 23}) doc.blocks[i].text = "target";
    DocumentView view(doc);
    gfx::DrawList list;
    ctx.RenderFrame(view, list, 240, 60);
    view.setFindQuery("TARGET");
    CHECK(view.nextFindMatch());
    doc.blocks[3].text = "target";
    view.updateDocument(std::move(doc));
    view.setZoom(1.5f);
    view.setFindQuery("TARGET");
    CHECK(view.findMatches().size() == 4);
    CHECK(view.scrollOffset().y == view.layout().blockBounds()[15].y - 10);
    CHECK(view.nextFindMatch());
    CHECK(view.scrollOffset().y == view.layout().blockBounds()[23].y - 10);
}

void tileReplacement(const gfx::FontFace& face) {
    ui::UiContext ctx(face);
    gfx::DocumentImageCache cache;
    auto b = paragraph("\ufffc");
    auto& span = b.spans.emplace_back();
    span.length = b.text.size();
    span.isImage = true;
    span.imageKey = "replace";
    DocumentView v({{b}, 13}, &cache);
    gfx::Image image{15, 15, std::vector<std::uint8_t>(15 * 15 * 4, 255)};
    gfx::SoftwareBackend sw;
    CHECK(sw.resize(32, 32, gfx::FramebufferFormat::RGBA8));
    gfx::DrawList list;
    auto insert = [&](std::uint8_t red) {
        image.pixels[image.pixels.size() - 4] = red;
        const auto oldRevision = cache.revision();
        const auto oldEntry = cache.entryRevision(13, "replace");
        CHECK(cache.insert(13, "replace", image));
        CHECK(cache.revision() == oldRevision + 1);
        CHECK(cache.entryRevision(13, "replace") > oldEntry);
    };
    auto verify = [&](unsigned red) {
        ctx.RenderFrame(v, list, 32, 32);
        CHECK(sprites(list).size() == 1);
        sw.render(list, ctx.glyphs.atlas, ctx.sprites.atlas);
        auto y = unsigned(sprites(list).front().y1) - 1;
        CHECK(y < sw.height());
        CHECK(sw.pixels()[4 * (y * sw.width() + 14)] == red);
    };
    // Only the last, unpaired RGBA pixel changes. Either sequence can
    // recycle the pixel buffer address observed by the preceding paint.
    insert(11);
    verify(11);
    CHECK(cache.erase(13, "replace"));
    insert(22);
    verify(22);
    insert(33);
    insert(44);
    verify(44);
}

void tileShelves(const gfx::FontFace& face, bool mixed, unsigned maxPages = 4) {
    ui::UiContext ctx(face);
    ctx.sprites.atlas = gfx::SkylineAtlas(gfx::AtlasFormat::RGBA8, maxPages);
    gfx::DocumentImageCache cache;
    RichDocument doc;
    for (unsigned i = 0; i < 27; ++i) {
        unsigned height = mixed ? 160 + i * 8 : 350;
        gfx::Image image{350, height, std::vector<std::uint8_t>(350 * height * 4, 255)};
        auto& b = doc.blocks.emplace_back(paragraph("\ufffc"));
        auto& span = b.spans.emplace_back();
        span.length = b.text.size();
        span.isImage = true;
        span.imgWidth = span.imgHeight = 16;
        span.imageKey = std::to_string(i);
        for (std::size_t p = 0; p < image.pixels.size(); p += 4) image.pixels[p] = std::uint8_t(i + 1);
        CHECK(cache.insert(doc.generation, span.imageKey, image));
    }
    DocumentView v(std::move(doc), &cache);
    gfx::DrawList list;
    gfx::SoftwareBackend sw;
    CHECK(sw.resize(32, 600, gfx::FramebufferFormat::RGBA8));
    for (int frame = 0; frame < 2; ++frame) {
        ctx.RenderFrame(v, list, 32, 600);
        CHECK(sprites(list).size() == (maxPages ? 27u : 0u));
        CHECK(ctx.sprites.atlas.pageCount() <= std::min(3u, maxPages));
        if (!mixed) CHECK(ctx.sprites.atlas.pageCount() == 3);
        sw.render(list, ctx.glyphs.atlas, ctx.sprites.atlas);
        for (unsigned i = 0; i < 27; ++i) {
            auto y = unsigned(v.layout().runs().at(i).rect.y) + 8;
            CHECK(y < sw.height());
            CHECK(sw.pixels()[4 * (y * sw.width() + 8)] == i + 1);
        }
    }
}

void rejectTable(ui::UiContext& ctx) {
    DocumentView v({{linked()}});
    gfx::DrawList list;
    auto t = table();
    auto a = cell("A"), b = cell("B");
    a.colSpan = b.colSpan = 6000;
    a.rowSpan = 2;
    for (bool sameRow : {true, false}) {
        t.table.rows = {{false, {a}}};
        if (sameRow) t.table.rows[0].cells.push_back(b);
        else t.table.rows.push_back({false, {b}});
        try {
            v.setDocument({{t}});
            CHECK(false);
        } catch (const std::invalid_argument&) {}
        ctx.RenderFrame(v, list, 240, 100);
        CHECK(v.layout().text(0) == linked().text);
    }
    a.rowSpan = 1;
    t.table.rows[0].cells[0] = a;
    v.setDocument({{t}});
    ctx.RenderFrame(v, list, 240, 100);
    CHECK(v.layout().tables().front().cells.size() == 2);
}

void viewStyle(ui::UiContext& ctx) {
    DocumentView v({{linked(), paragraph("more")}});
    v.selectAll();
    CHECK(v.selectedPlainText() == v.document().plainText());
    gfx::DrawList list;
    auto old = ctx.theme;
    ctx.theme.link = {14, 24, 120};
    ctx.theme.selection = {83, 167, 43};
    ctx.RenderFrame(v, list, 240, 100);
    CHECK(v.selectedPlainText() == v.document().plainText());
    auto painted = [&](Color color) {
        return std::any_of(list.prims().begin(), list.prims().end(), [&](auto p) {
            return p.fill_rgba == color.rgba8();
        });
    };
    CHECK(painted(ctx.theme.link));
    CHECK(painted(ctx.theme.selection));
    ctx.theme = old;
    std::vector<std::string> changes;
    v.keep(v.linkHovered.connect([&](std::string href) { changes.push_back(href); }));
    ctx.dispatch(v, window::InputEvent{window::PointerMoveEvent{2, 4}});
    CHECK(v.cursorShape() == window::CursorShape::Pointer);
    ctx.dispatch(v, window::InputEvent{window::PointerMoveEvent{300, 4}});
    ctx.RenderFrame(v, list, 240, 100);
    CHECK(v.cursorShape() == window::CursorShape::Text);
    CHECK(changes.size() == 2);
    CHECK(changes.back().empty());
}

RichDocument longDocument() {
    RichDocument doc;
    doc.blocks.push_back(table());
    Block group;
    group.kind = BlockKind::Container;
    group.children = {paragraph("A short introduction"), linked()};
    doc.blocks.push_back(std::move(group));
    for (int i = 0; i < 120; ++i)
        doc.blocks.push_back(paragraph("Long paragraphs change height when wrapped to a narrow column."));
    doc.blocks.at(94) = paragraph("Target");
    doc.blocks.at(94).kind = BlockKind::Heading;
    return doc;
}

void blockNavigation(ui::UiContext& ctx) {
    DocumentView v(longDocument());
    gfx::DrawList list;
    v.selectAll();
    v.setFindQuery("HEADER");
    CHECK(v.scrollToBlock(94));
    CHECK(!v.scrollToBlock(v.document().blocks.size()));
    auto checkAnchor = [&](float width) {
        ctx.RenderFrame(v, list, width, 100);
        const auto& layout = v.layout();
        CHECK(layout.blockBounds().size() == v.document().blocks.size());
        CHECK(layout.blockBounds()[0].y == layout.tables().at(0).rect.y);
        CHECK(layout.blockBounds()[94].y == layout.findText("Target").at(0).rects.at(0).y);
        CHECK(v.scrollOffset().y == layout.blockBounds()[94].y);
        CHECK(v.selectedPlainText() == v.document().plainText());
        CHECK(v.findMatches().size() == 1);
    };
    checkAnchor(800);
    auto initial = v.scrollOffset().y;
    checkAnchor(180);
    CHECK(v.scrollOffset().y > initial);
    v.setZoom(1.25f);
    checkAnchor(180);
    auto updated = longDocument();
    updated.blocks.front().style.padding.top = 23;
    v.updateDocument(std::move(updated));
    checkAnchor(180);
    CHECK(v.nextFindMatch());
    ctx.RenderFrame(v, list, 180, 100);
    const auto match = v.findMatches().front().rects.front();
    CHECK(match.y >= v.scrollOffset().y);
    CHECK(match.bottom() <= v.scrollOffset().y + 100 / v.zoom());
}

void restoreReadingPosition(ui::UiContext& ctx) {
    DocumentView v(longDocument());
    gfx::DrawList list;
    v.setScrollOffset({-5, 134.5f});
    ctx.RenderFrame(v, list, 350, 80);
    CHECK(v.scrollOffset().x == 0);
    CHECK(v.scrollOffset().y == 134.5f);
    CHECK(v.scrollToBlock(94));
    const auto target = v.layout().blockBounds()[94].y;
    CHECK(v.scrollOffset().y == target);
    CHECK(v.onScroll({0, 0, 0, 30}, ctx));
    ctx.RenderFrame(v, list, 350, 80);
    CHECK(v.scrollOffset().y == target + 30);
    CHECK(v.scrollToBlock(v.document().blocks.size() - 1));
    CHECK(v.scrollOffset().y == v.layout().height() - 80);
    v.setScrollOffset({0, 150});
    ctx.RenderFrame(v, list, 350, 80);
    CHECK(v.scrollOffset().y == 150);
    v.setScrollOffset({0, std::numeric_limits<float>::infinity()});
    CHECK(v.scrollOffset().y == 0);
    CHECK(v.scrollToBlock(94));
    v.setDocument(longDocument());
    ctx.RenderFrame(v, list, 350, 80);
    CHECK(v.scrollOffset().y == 0);
    v.setDocument({});
    CHECK(!v.scrollToBlock(0));
}

void keyboardNavigation(ui::UiContext& ctx) {
    using window::Key;
    auto doc = longDocument();
    doc.blocks.front() = paragraph(std::string(200, 'm'));
    doc.blocks.front().kind = BlockKind::Pre;
    DocumentView v(std::move(doc));
    gfx::DrawList list;
    ctx.RenderFrame(v, list, 250, 100);
    window::KeyEvent key;
    auto press = [&](Key k) {
        key.key = k;
        return v.onKey(key, ctx);
    };
    CHECK(!press(Key::PageDown));
    key.pressed = true;
    key.mods = window::ModAlt;
    CHECK(!press(Key::Right));
    key.mods = window::ModNone;
    CHECK(!press(Key::Home));
    CHECK(press(Key::Right));
    CHECK(v.scrollOffset().x > 0);
    CHECK(press(Key::Left));
    CHECK(!press(Key::Left));
    CHECK(press(Key::Down));
    CHECK(press(Key::Up));
    CHECK(v.scrollOffset().y == 0);
    CHECK(press(Key::PageDown));
    CHECK(v.scrollOffset().y == 90);
    CHECK(press(Key::PageUp));
    CHECK(v.scrollOffset().y == 0);
    CHECK(press(Key::End));
    CHECK(v.scrollOffset().y == v.layout().height() - 100);
    CHECK(!press(Key::PageDown));
    CHECK(press(Key::Home));
    CHECK(v.scrollOffset().y == 0);
}

void transitions(ui::UiContext& ctx) {
    DocumentView v({{linked(), linked(), linked()}});
    gfx::DrawList list;
    ctx.RenderFrame(v, list, 150, 32);
    unsigned activated = 0;
    std::string hover;
    v.keep(v.linkActivated.connect([&](std::string) {
        ++activated;
        v.setDocument({});
    }));
    v.keep(v.linkHovered.connect([&](std::string s) { hover = s; }));
    v.onMove({2, 5}, ctx);
    CHECK(!hover.empty());
    window::PointerButtonEvent down{2, 5, window::MouseButton::Left, true};
    auto up = down;
    up.pressed = false;
    v.onPointer(down, ctx);
    v.onFocus(false);
    CHECK(hover.empty());
    CHECK(!v.onPointer(up, ctx));
    CHECK(activated == 0);
    v.setFindQuery("link");
    CHECK(v.prevFindMatch());
    CHECK(v.scrollOffset().y > 0);
    CHECK(v.nextFindMatch());
    CHECK(v.scrollOffset().y == 0);
    v.onPointer(down, ctx);
    v.onPointer(up, ctx);
    CHECK(activated == 1);
    CHECK(v.findMatches().empty());
    CHECK(v.document().blocks.empty());
}
} // namespace

int main() {
    auto face = gfx::FontFace::loadFile(NUSKI_TEST_FONT);
    CHECK(face.has_value());
    ui::UiContext ctx(*face);
    auto& fonts = ctx.glyphs.fonts;
    limits();
    invalidRanges();
    inlineText(fonts);
    nested(fonts);
    flow(fonts);
    tables(fonts);
    incrementalLayout(fonts, false);
    incrementalLayout(fonts, true);
    incrementalTableCellPatch(fonts);
    incrementalFloatFallback(fonts);
    fractionalBorders(fonts);
    floatIntervals(fonts);
    lowerShelf(fonts);
    floatMargins(fonts);
    unicodeRuns(fonts);
    childMarker(fonts);
    columnMarkers(fonts);
    spacedPages(fonts);
    scopedHeader(fonts);
    seamBorders(fonts);
    verticalBorders(fonts);
    pages(fonts);
    pageBounds(fonts);
    view(ctx);
    images(ctx);
    gradient(ctx);
    imageRevisions();
    implicitAnchor(ctx);
    findAnchor(ctx);
    tileReplacement(*face);
    tileShelves(*face, false);
    tileShelves(*face, true);
    tileShelves(*face, true, 1);
    tileShelves(*face, true, 0);
    rejectTable(ctx);
    viewStyle(ctx);
    blockNavigation(ctx);
    restoreReadingPosition(ctx);
    keyboardNavigation(ctx);
    transitions(ctx);
}
