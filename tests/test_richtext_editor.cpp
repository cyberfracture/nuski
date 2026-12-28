// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/richtext/editor.h>
#include <nuski/gfx/software_backend.h>
#include <nuski/ui/ui_context.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <limits>
#include <memory>
#include <utility>

namespace {
using namespace nuski;
using namespace nuski::richtext;
using window::Key;
using window::ModCtrl;
using window::ModShift;

void check(bool passed, const char* expr, int line) {
    if (passed) return;
    std::cerr << "test_richtext_editor.cpp:" << line << " failed " << expr << '\n';
    std::exit(1);
}

#define CHECK(...) check((__VA_ARGS__), #__VA_ARGS__, __LINE__)

void key(RichTextEditor& e, ui::UiContext& ctx, Key code, std::uint8_t mods = 0) {
    window::KeyEvent event{};
    event.pressed = true;
    event.key = code;
    event.mods = mods;
    CHECK(e.onKey(event, ctx));
}

Block paragraph(std::string text) {
    Block b;
    b.text = std::move(text);
    return b;
}

void keyText(RichTextEditor& e, ui::UiContext& ctx, Key code, std::string text,
             std::uint8_t mods = 0, bool repeat = false) {
    window::KeyEvent event{};
    event.pressed = true;
    event.repeat = repeat;
    event.key = code;
    event.mods = mods;
    event.text = std::move(text);
    CHECK(e.onKey(event, ctx));
}

void keyEventTyping(ui::UiContext& ctx) {
    RichTextEditor e;
    // Linux Wayland/X11 backends commit printable key presses via KeyEvent::text.
    keyText(e, ctx, Key::H, "H", ModShift);
    keyText(e, ctx, Key::I, "i");
    keyText(e, ctx, Key::Space, " ");
    keyText(e, ctx, Key::Unknown, "-");
    keyText(e, ctx, Key::Unknown, "é");
    keyText(e, ctx, Key::Digit2, "@", ModCtrl | window::ModAlt);
    keyText(e, ctx, Key::A, "a", 0, true);
    CHECK(e.plainText() == "Hi -é@a");
    // Ctrl shortcuts must not insert text even if a synthetic event carries text.
    keyText(e, ctx, Key::B, "b", ModCtrl);
    CHECK(e.typingStyle().bold && e.plainText() == "Hi -é@a");
    keyText(e, ctx, Key::B, "b");
    CHECK(e.plainText() == "Hi -é@ab" && e.document().blocks.front().spans.size() == 1);
    // Win32/macOS send empty KeyEvent::text followed by TextInputEvent; must return false.
    window::KeyEvent emptyText{};
    emptyText.pressed = true;
    emptyText.key = Key::A;
    CHECK(!e.onKey(emptyText, ctx));
    CHECK(e.plainText() == "Hi -é@ab");
    CHECK(e.undo() && e.plainText() == "Hi -é@a");
}

void typing(ui::UiContext& ctx) {
    RichTextEditor e;
    CHECK(e.onText({"hi "}, ctx));
    CHECK(e.onText({"e\xcc\x81"}, ctx));
    CHECK(e.undo());
    CHECK(e.plainText().empty());
    CHECK(e.redo());
    key(e, ctx, Key::Backspace);
    CHECK(e.plainText() == "hi ");
    CHECK(e.undo());
    CHECK(!e.hasSelection());
    CHECK(e.redo());
    CHECK(e.onText({"second"}, ctx));
    key(e, ctx, Key::Left, ModCtrl);
    CHECK(e.caret() == DocPos{0, 3});
    key(e, ctx, Key::Right, ModCtrl | ModShift);
    CHECK(e.selectedPlainText() == "second");
    key(e, ctx, Key::Return);
    CHECK(e.plainText() == "hi \n");
    key(e, ctx, Key::Backspace);
    CHECK(e.document().blocks.size() == 1);
    key(e, ctx, Key::Backspace, ModCtrl);
    CHECK(e.plainText().empty());
    CHECK(e.onText({"one two"}, ctx));
    key(e, ctx, Key::Home, ModCtrl);
    key(e, ctx, Key::Delete, ModCtrl);
    CHECK(e.plainText() == "two");
    key(e, ctx, Key::Delete);
    CHECK(e.plainText() == "wo");
    key(e, ctx, Key::Return, ModShift);
    CHECK(e.document().blocks.front().text == "\nwo");
}

void history(ui::UiContext& ctx) {
    RichTextEditor e;
    int changes = 0;
    e.keep(e.documentChanged.connect([&] { ++changes; }));
    e.beginTransaction();
    e.toggleBold();
    e.onText({"first"}, ctx);
    e.beginTransaction();
    e.setHeadingLevel(3);
    e.endTransaction();
    CHECK(changes == 0);
    e.endTransaction();
    CHECK(changes == 1);
    CHECK(e.undo());
    CHECK(!e.typingStyle().bold);
    CHECK(e.plainText().empty());
    CHECK(e.redo());
    e.setPlainTextMode(true);
    CHECK(e.plainTextMode());
    CHECK(e.document().blocks.front().spans.empty());
    CHECK(e.document().blocks.front().kind == BlockKind::Paragraph);
    e.toggleItalic();
    CHECK(!e.typingStyle().italic);
    key(e, ctx, Key::Z, ModCtrl);
    CHECK(!e.plainTextMode());
    CHECK(e.document().blocks.front().kind == BlockKind::Heading);
    CHECK(e.document().blocks.front().spans.front().style.bold);
    key(e, ctx, Key::Z, ModCtrl | ModShift);
    CHECK(e.plainTextMode());
    e.setPlainTextMode(false);
    CHECK(e.undo());
    CHECK(e.plainTextMode());
    for (int i = 0; i < 257; ++i) CHECK(e.pastePlain("x"));
    int count = 0;
    while (e.undo()) ++count;
    CHECK(count == 256);
    CHECK(e.pastePlain("y"));
    CHECK(!e.canRedo());
}

void longHistory(ui::UiContext& ctx, Key operation) {
    RichDocument doc;
    doc.blocks.resize(400, paragraph(std::string(1024, 'a')));
    RichTextEditor e(std::move(doc));
    const auto original = e.value;
    for (int i = 0; i < 256; ++i) {
        e.setCaret({200, 512});
        if (operation == Key::Unknown) CHECK(e.onText({"X"}, ctx));
        else key(e, ctx, operation);
    }
    const auto edited = e.value;
    CHECK(edited == e.plainText());
    CHECK(edited != original);
    CHECK(e.historyBytes() <= 8u * 1024 * 1024);
    for (int i = 0; i < 256; ++i) CHECK(e.undo());
    CHECK(!e.canUndo() && e.value == original);
    CHECK(e.historyBytes() <= 8u * 1024 * 1024);
    for (int i = 0; i < 256; ++i) CHECK(e.redo());
    CHECK(!e.canRedo() && e.value == edited);
    CHECK(e.historyBytes() <= 8u * 1024 * 1024);
}

void byteBudget() {
    RichTextEditor e;
    auto block = paragraph("link");
    auto& span = block.spans.emplace_back();
    span.length = block.text.size();
    span.style.href.assign(64 * 1024, 'x');
    e.setDocument({{block}});
    e.selectAll();
    for (int i = 0; i < 80; ++i) {
        e.toggleItalic();
        CHECK(e.historyBytes() <= 8u * 1024 * 1024);
    }
    int undone = 0;
    while (e.undo()) ++undone;
    CHECK(undone > 0 && undone < 80);
    CHECK(e.historyBytes() <= 8u * 1024 * 1024);
    while (e.redo()) --undone;
    CHECK(undone == 0 && !e.typingStyle().italic);
}

void deletionRuns(ui::UiContext& ctx) {
    RichTextEditor e;
    e.setPlainText("abcdef");
    e.setCaret({0, 3});
    key(e, ctx, Key::Backspace);
    key(e, ctx, Key::Backspace);
    key(e, ctx, Key::Delete);
    key(e, ctx, Key::Delete);
    CHECK(e.value == "af");
    CHECK(e.undo() && e.value == "adef");
    CHECK(e.undo() && !e.canUndo());
    CHECK(e.value == "abcdef" && e.caret() == DocPos{0, 3});
    CHECK(e.redo() && e.redo() && e.value == "af");
    e.beginTransaction();
    e.selectAll();
    CHECK(e.pastePlain("one\ntwo"));
    e.beginTransaction();
    e.setCaret({});
    e.toggleBold();
    CHECK(e.onText({"!"}, ctx));
    e.endTransaction();
    e.endTransaction();
    CHECK(e.undo() && e.value == "af");
    CHECK(e.redo() && e.value == "!one\ntwo");
}

void repeatedLetters(ui::UiContext& ctx) {
    RichTextEditor e;
    e.setPlainText("head\naaaa\ntail");
    e.setCaret({1, 1});
    for (auto c : {"a", "b", "c", "a"}) CHECK(e.onText({c}, ctx));
    CHECK(e.value == "head\naabcaaaa\ntail");
    e.setSelection({2, 0}, {2, 4});
    CHECK(e.selectedPlainText() == "tail");
    CHECK(e.undo() && !e.canUndo());
    CHECK(e.value == "head\naaaa\ntail");
    CHECK(e.redo() && e.caret() == DocPos{1, 5});
    for (int i = 0; i < 4; ++i) key(e, ctx, Key::Backspace);
    CHECK(e.value == "head\naaaa\ntail");
    CHECK(e.undo() && e.value == "head\naabcaaaa\ntail");
    e.setCaret({1, 1});
    for (int i = 0; i < 4; ++i) key(e, ctx, Key::Delete);
    CHECK(e.value == "head\naaaa\ntail");
    CHECK(e.undo() && e.value == "head\naabcaaaa\ntail");
    CHECK(e.redo() && e.value == e.plainText());
}

void largeComposition(ui::UiContext& ctx) {
    RichDocument doc;
    doc.blocks.resize(240, paragraph("abc def"));
    RichTextEditor e(std::move(doc));
    e.setCaret({120, 0});
    CHECK(e.onText({"X"}, ctx));
    e.setSelection({120, 4}, {120, 1});
    const auto before = e.historyBytes();
    gfx::DrawList list;
    ctx.RenderFrame(e, list, 220, 60);
    auto glyphs = e.layout().runs().front().shaped.glyphs.data();
    CHECK(e.onPreedit({"more words", 4, 4}, ctx));
    ctx.RenderFrame(e, list, 220, 60);
    CHECK(e.layout().text(120) == "Xmore words def");
    CHECK(e.layout().runs().front().shaped.glyphs.data() == glyphs);
    CHECK(e.document().blocks[120].text == "Xabc def");
    key(e, ctx, Key::Escape);
    ctx.RenderFrame(e, list, 220, 60);
    CHECK(e.layout().text(120) == "Xabc def");
    CHECK(e.layout().runs().front().shaped.glyphs.data() == glyphs);
    CHECK(e.selectedPlainText() == "abc" && e.historyBytes() == before);
    CHECK(e.onPreedit({"new", 3, 3}, ctx));
    CHECK(e.onText({"new"}, ctx));
    CHECK(e.document().blocks[120].text == "Xnew def");
    CHECK(e.undo() && e.selectedPlainText() == "abc");
    CHECK(e.anchor() == DocPos{120, 4} && e.caret() == DocPos{120, 1});
    CHECK(e.undo() && !e.canUndo());
}

void reflowPixels(ui::UiContext& ctx, bool withTable) {
    auto item = paragraph("Link");
    item.kind = BlockKind::ListItem;
    item.style.listMarker = ListMarker::Decimal;
    item.style.background = Color{50, 60, 70};
    item.style.borders.bottom = {1, {10, 20, 30}, BorderStyle::Solid};
    auto& span = item.spans.emplace_back();
    span.length = 4;
    span.style.href = "link";
    RichDocument doc{{paragraph("first"), item, paragraph("אבג דהו"), item}};
    if (withTable) {
        auto& table = doc.blocks.emplace_back();
        table.kind = BlockKind::Table;
        auto& cell = table.table.rows.emplace_back().cells.emplace_back();
        cell.blocks.push_back(paragraph("cell"));
    }
    gfx::SoftwareBackend sw;
    CHECK(sw.resize(154, 320));
    gfx::DrawList list;
    auto render = [&](RichTextEditor& e) {
        ctx.RenderFrame(e, list, 154, 320);
        sw.render(list, ctx.glyphs.atlas, ctx.sprites.atlas);
        return sw.frameDigest();
    };
    RichTextEditor editor(std::move(doc));
    const auto initial = render(editor);
    editor.setCaret({1, 4});
    CHECK(editor.onText({" with enough words to wrap twice"}, ctx));
    const auto edited = render(editor);
    RichTextEditor cold(editor.document());
    CHECK(edited != initial);
    CHECK(edited == render(cold));
    CHECK(editor.undo());
    CHECK(initial == render(editor));
}

void formatting(ui::UiContext& ctx) {
    RichTextEditor e;
    e.toggleBold();
    e.toggleItalic();
    e.toggleUnderline();
    e.toggleStrike();
    e.setTextColor(Color{10, 20, 30});
    e.setBackgroundColor(Color{40, 50, 60});
    e.setFontSize(19);
    e.setFontFamily("serif");
    const auto& style = e.typingStyle();
    CHECK(style.bold && style.italic && style.underline && style.strike);
    CHECK(style.foreground == Color{10, 20, 30});
    CHECK(style.background == Color{40, 50, 60});
    CHECK(style.fontSizePx == 19 && style.fontFamily == "serif");
    e.onText({"abc"}, ctx);
    e.setSelection({0, 1}, {0, 2});
    e.toggleBold();
    CHECK(e.document().blocks[0].spans.size() == 3);
    CHECK(!e.document().blocks[0].spans[1].style.bold);
    e.insertLink("https://example.org");
    CHECK(e.document().blocks[0].spans[1].style.href == "https://example.org");
    e.removeLink();
    CHECK(e.document().blocks[0].spans[1].style.href.empty());
    e.selectAll();
    e.clearFormatting();
    CHECK(e.document().blocks.front().spans.empty());
    e.setAlignment(TextAlign::Right);
    e.setHeadingLevel(5);
    CHECK(e.document().blocks[0].style.align == TextAlign::Right);
    CHECK(e.document().blocks[0].style.headingLevel == 5);
    e.setHeadingLevel(0);
    CHECK(e.document().blocks[0].kind == BlockKind::Paragraph);
    e.toggleBlockquote();
    CHECK(e.document().blocks[0].kind == BlockKind::Blockquote);
    e.toggleBlockquote();
    e.toggleList(ListMarker::Decimal);
    e.indent();
    CHECK(e.document().blocks[0].style.listDepth == 1);
    e.outdent();
    CHECK(e.document().blocks[0].style.listDepth == 0);
    e.setCaret({0, 3});
    key(e, ctx, Key::Return);
    CHECK(e.document().blocks[1].style.listIndex == 2);
    key(e, ctx, Key::Return);
    CHECK(e.document().blocks[1].kind == BlockKind::Paragraph);
    e.insertLink("https://example.org", "site");
    CHECK(e.document().blocks[1].text == "site");
    e.removeLink();
    CHECK(e.document().blocks[1].spans.empty());
    e.insertImage("cid:one", "photo", 40, 20);
    CHECK(e.referencedImageKeys().contains("cid:one"));
    key(e, ctx, Key::Backspace);
    CHECK(e.referencedImageKeys().empty());
    CHECK(e.undo());
    CHECK(e.referencedImageKeys().contains("cid:one"));
    e.insertHorizontalRule();
    CHECK(e.document().blocks[2].kind == BlockKind::Hr);
    CHECK(e.caret() == DocPos{3, 0});
}

void backwardsSelection() {
    RichTextEditor e;
    e.setPlainText("aéz");
    e.setSelection({0, 1}, {0, 3});
    e.toggleBold();
    e.toggleItalic();
    e.toggleUnderline();
    e.toggleStrike();
    int selections = 0, formats = 0;
    e.keep(e.selectionChanged.connect([&] { ++selections; }));
    e.keep(e.formattingChanged.connect([&] { ++formats; }));
    e.setSelection({0, 3}, {0, 1});
    CHECK(selections == 1 && formats == 1);
    const auto& style = e.typingStyle();
    CHECK(style.bold && style.italic && style.underline && style.strike);
    e.toggleBold();
    e.toggleItalic();
    e.toggleUnderline();
    e.toggleStrike();
    CHECK(e.document().blocks.front().spans.empty());
    CHECK(formats == 5);
    e.setCaret({0, 1});
    e.toggleBold();
    CHECK(formats == 7);
}

void selectionAtBlockEnd() {
    RichTextEditor e;
    e.setPlainText("abc\n\néx\ntail");
    e.setSelection({2, 0}, {2, 2});
    e.toggleBold();
    e.setSelection({0, 3}, {3, 1});
    CHECK(e.typingStyle().bold);
    e.setSelection({2, 2}, {0, 3});
    CHECK(e.typingStyle().bold);
    e.setCaret({0, 3});
    CHECK(!e.typingStyle().bold);
}

void blockChanges() {
    RichTextEditor e;
    e.toggleBlockquote();
    e.setHeadingLevel(2);
    CHECK(e.document().blocks.front().style.quoteDepth == 0);
    e.toggleList(ListMarker::None);
    CHECK(e.document().blocks.front().kind == BlockKind::Heading);
    CHECK(e.undo());
    CHECK(e.document().blocks.front().kind == BlockKind::Blockquote);
    e.toggleList(ListMarker::Disc);
    CHECK(e.document().blocks.front().style.quoteDepth == 0);
    Block rule, container;
    rule.kind = BlockKind::Hr;
    container.kind = BlockKind::Container;
    e.setDocument({{rule, container, paragraph("text")}});
    int changes = 0;
    e.keep(e.documentChanged.connect([&] { ++changes; }));
    e.setHeadingLevel(3);
    e.setCaret({1, 0});
    e.indent();
    e.setCaret({2, 0});
    e.setAlignment(TextAlign::Left);
    e.outdent();
    CHECK(changes == 0 && !e.canUndo());
    e.selectAll();
    e.setHeadingLevel(4);
    CHECK(changes == 1 && e.document().blocks.back().kind == BlockKind::Heading);
    CHECK(e.undo() && !e.canUndo());
}

void linksAndImages() {
    RichTextEditor e;
    e.setPlainText("abc");
    e.selectAll();
    e.toggleBold();
    e.setSelection({0, 1}, {0, 2});
    e.insertLink("url");
    e.setCaret({0, 1});
    e.removeLink();
    CHECK(e.document().blocks[0].spans.size() == 1);
    CHECK(e.document().blocks[0].spans[0].length == 3);
    CHECK(e.undo());
    CHECK(e.document().blocks[0].spans[1].style.href == "url");
    Block image = paragraph("\xef\xbf\xbc");
    InlineSpan span{};
    span.length = image.text.size();
    span.isImage = true;
    image.spans.push_back(span);
    e.setDocument({{image}});
    CHECK(e.referencedImageKeys().empty());
}

void tables(ui::UiContext& ctx) {
    RichTextEditor e;
    CHECK(!e.insertTable(101, 1));
    CHECK(!e.insertTable(1, 21));
    CHECK(!e.insertTable(0, 2));
    CHECK(e.insertTable(3, 3));
    CHECK(e.onText({"a"}, ctx));
    key(e, ctx, Key::Tab);
    CHECK(e.caret() == DocPos{1, 0});
    CHECK(e.onText({"b"}, ctx));
    key(e, ctx, Key::Tab, ModShift);
    CHECK(e.caret() == DocPos{0, 0});
    CHECK(e.plainText().starts_with("a\tb\t"));
    CHECK(e.insertTableRow());
    CHECK(e.document().blocks.front().table.rows.size() == 4);
    CHECK(e.insertTableColumn(false));
    CHECK(e.document().blocks.front().table.rows[0].cells.size() == 4);
    CHECK(e.deleteTableRow());
    CHECK(e.deleteTableColumn());
    CHECK(e.plainText().starts_with("a\tb\t"));
    CHECK(e.undo());
    CHECK(e.document().blocks.front().table.rows[0].cells.size() == 4);
    CHECK(e.redo());
    CHECK(e.insertTableRow(false));
    CHECK(e.undo());
    gfx::DrawList list;
    ctx.RenderFrame(e, list, 240, 100);
    CHECK(e.layout().tables().size() == 1);
    for (std::size_t col = 0; col < 3; ++col) {
        e.setCaret({col, 0});
        key(e, ctx, Key::Down);
        CHECK(e.caret() == DocPos{col + 3, 0});
        key(e, ctx, Key::Up);
        CHECK(e.caret() == DocPos{col, 0});
    }
    e.selectAll();
    CHECK(e.onText({"replacement"}, ctx));
    CHECK(e.plainText() == "replacement");
    CHECK(e.undo());
    CHECK(e.document().blocks[0].table.rows.size() == 3);
}

void tableColumnMovement(ui::UiContext& ctx) {
    RichTextEditor e;
    CHECK(e.insertTable(3, 3));
    CHECK(e.onText({"1234567890"}, ctx));
    e.setCaret({4, 0});
    CHECK(e.onText({"neighbor"}, ctx));
    e.setCaret({6, 0});
    CHECK(e.onText({"1234567890"}, ctx));
    gfx::DrawList list;
    ctx.RenderFrame(e, list, 300, 120);
    const auto& cell = e.layout().tables().at(0).cells.at(0);
    CHECK(e.layout().runs().at(0).rect.width > cell.width / 2);
    e.setCaret({0, 10});
    key(e, ctx, Key::Down);
    CHECK(e.caret() == DocPos{3, 0});
    e.setCaret({6, 10});
    key(e, ctx, Key::Up);
    CHECK(e.caret() == DocPos{3, 0});
}

void cutEditableTable(ui::UiContext& ctx) {
    Block table;
    table.kind = BlockKind::Table;
    auto& cells = table.table.rows.emplace_back().cells;
    cells.resize(2);
    cells[0].blocks.push_back(paragraph("left"));
    cells[1].blocks.push_back(paragraph("right"));
    RichTextEditor e({{table}});
    ctx.copy("keep");
    e.setSelection({0, 1}, {1, 5});
    e.cut(ctx);
    CHECK(ctx.paste() == "keep");
    CHECK(!e.canUndo());
    e.selectAll();
    e.cut(ctx);
    CHECK(ctx.paste() == "left\tright");
    CHECK(e.document().blocks.size() == 1);
    CHECK(e.document().blocks.front().kind == BlockKind::Paragraph);
    CHECK(e.plainText().empty());
    CHECK(e.undo());
    CHECK(e.document().blocks.front().kind == BlockKind::Table);
    CHECK(e.selectedPlainText() == "left\tright");
}

void protectedTable(ui::UiContext& ctx, std::size_t rows, std::size_t cols, std::size_t colSpan,
                    std::size_t rowSpan) {
    Block b;
    b.kind = BlockKind::Table;
    b.table.rows.resize(rows);
    for (auto& r : b.table.rows) r.cells.resize(cols);
    auto& cell = b.table.rows.front().cells.front();
    cell.colSpan = colSpan;
    cell.rowSpan = rowSpan;
    cell.blocks.push_back(paragraph("protected"));
    RichTextEditor e({{paragraph("start"), b, paragraph("finish")}});
    e.setCaret({1, 0});
    CHECK(e.isProtectedTableAt(e.caret()));
    CHECK(!e.onPreedit({"ignored", 2, 2}, ctx));
    CHECK(!e.onText({"ignored"}, ctx));
    CHECK(!e.insertTableRow());
    CHECK(!e.deleteTableColumn());
    ctx.copy("keep");
    e.setSelection({1, 0}, {1, 4});
    e.cut(ctx);
    CHECK(ctx.paste() == "keep");
    e.toggleBold();
    e.selectAll();
    key(e, ctx, Key::Delete);
    CHECK(!e.canUndo());
    e.setCaret({0, 5});
    CHECK(e.onText({"!"}, ctx));
    key(e, ctx, Key::End, ModCtrl);
    CHECK(e.onText({"!"}, ctx));
    auto& table = e.document().blocks.at(1).table;
    CHECK(table.rows.size() == rows);
    CHECK(table.rows.front().cells[0].colSpan == colSpan);
    CHECK(table.rows.front().cells[0].rowSpan == rowSpan);
    CHECK(table.rows.front().cells[0].blocks.front().text == "protected");
    CHECK(table.rows.back().cells.back().blocks.empty());
    CHECK(e.undo());
    CHECK(e.undo());
    CHECK(e.document().blocks[0].text == "start");
}

void checkProtectedSelection(RichTextEditor& e, ui::UiContext& ctx) {
    auto text = e.plainText();
    e.selectAll();
    CHECK(!e.onText({"overwrite"}, ctx));
    key(e, ctx, Key::Delete);
    ctx.copy("keep");
    e.cut(ctx);
    CHECK(ctx.paste() == "keep");
    CHECK(!e.canUndo());
    CHECK(e.selectedPlainText() == text);
}

void replacementGuards(ui::UiContext& ctx) {
    RichTextEditor e;
    CHECK(e.insertTable(2, 2));
    e.setSelection({}, {1, 0});
    ctx.copy("keep");
    e.cut(ctx);
    CHECK(ctx.paste() == "keep");
    Block table;
    table.kind = BlockKind::Table;
    table.table.rows.resize(101);
    e.setDocument({{paragraph("start"), table, paragraph("end")}});
    checkProtectedSelection(e, ctx);
    CHECK(e.document().blocks.at(1).table.rows.size() == 101);

    Block editable;
    editable.kind = BlockKind::Table;
    editable.table.rows.emplace_back().cells.resize(2);
    e.setDocument({{paragraph("start"), table, editable, paragraph("end")}});
    checkProtectedSelection(e, ctx);
    CHECK(e.document().blocks.at(1).table.rows.size() == 101);

    Block container;
    container.kind = BlockKind::Container;
    container.children = {paragraph("x"), table};
    e.setDocument({{paragraph("start"), container, paragraph("end")}});
    checkProtectedSelection(e, ctx);
    CHECK(e.document().blocks.at(1).children.at(1).table.rows.size() == 101);
}

void nestedProtection() {
    Block nested;
    nested.kind = BlockKind::Table;
    nested.table.rows.emplace_back().cells.emplace_back().colSpan = 2;
    Block outer;
    outer.kind = BlockKind::Table;
    outer.table.rows.resize(2);
    for (auto& row : outer.table.rows) row.cells.resize(2);
    outer.table.rows[0].cells[1].blocks.push_back(nested);
    RichTextEditor e({{outer}});
    CHECK(!e.deleteTableRow());
    e.setCaret({3, 0});
    CHECK(!e.deleteTableColumn());
    CHECK(!e.canUndo());
}

void callbacks(ui::UiContext& ctx) {
    RichTextEditor e;
    e.keep(e.documentChanged.connect([&] {
        if (e.plainText() == "reset") e.setPlainText("fresh");
    }));
    CHECK(e.onText({"reset"}, ctx));
    CHECK(e.plainText() == "fresh");
    CHECK(!e.canUndo());
    e.setPasteSanitizer([&](RichDocument&) { e.setPlainText("reset paste"); });
    CHECK(!e.pastePlain("stale"));
    CHECK(e.plainText() == "reset paste");
    e.setPlainTextMode(true);
    e.setPlainText("new");
    CHECK(e.plainTextMode());
    e.setPasteSanitizer({});
    Block b = paragraph("rich");
    b.kind = BlockKind::Heading;
    CHECK(e.pasteRich({{b}}));
    CHECK(e.document().blocks[0].kind == BlockKind::Paragraph);
}

struct Checker : SpellChecker {
    int calls{};
    std::function<void()> onCheck;

    std::vector<SpellRange> checkBlock(std::string_view text) override {
        ++calls;
        if (onCheck) onCheck();
        if (text == "wrng") return {{0, 4}, {1, std::numeric_limits<std::size_t>::max()}};
        return {};
    }

    std::vector<std::string> suggestions(std::string_view word) override {
        CHECK(word == "wrng");
        return {"wrong"};
    }

    void addWord(std::string_view) override {}
};

void spelling(ui::UiContext& ctx) {
    Checker checker;
    RichTextEditor e;
    e.setPlainText("wrng\ncorrect");
    e.setSpellChecker(&checker);
    CHECK(e.spellErrorAt({0, 1}) == SpellRange{0, 4});
    CHECK(!e.spellErrorAt({0, 4}));
    CHECK(e.spellSuggestionsAt({0, 2}).front() == "wrong");
    CHECK(checker.calls == 1);
    gfx::DrawList list;
    ctx.RenderFrame(e, list, 240, 100);
    CHECK(checker.calls == 2);
    auto red = Color{220, 30, 30}.rgba8();
    CHECK(std::any_of(list.prims().begin(), list.prims().end(),
                      [red](const auto& p) { return p.fill_rgba == red; }));
    gfx::SoftwareBackend sw;
    CHECK(sw.resize(240, 100, gfx::FramebufferFormat::RGBA8));
    sw.render(list, ctx.glyphs.atlas, ctx.sprites.atlas);
    CHECK(std::any_of(sw.pixels().begin(), sw.pixels().end(), [](auto byte) { return byte != 0; }));
    CHECK(!e.replaceSpellRange(0, {0, 3}, "bad"));
    CHECK(e.replaceSpellRange(0, {0, 4}, "wrong"));
    ctx.RenderFrame(e, list, 240, 100);
    CHECK(checker.calls == 3);
    CHECK(e.plainText() == "wrong\ncorrect");
    CHECK(e.undo());
    CHECK(e.plainText() == "wrng\ncorrect");
    e.recheckSpell();
    CHECK(e.spellErrorAt({0, 0}).has_value());
    e.setSpellChecker(nullptr);
    CHECK(!e.spellErrorAt({0, 0}));
}

void spellViewport(ui::UiContext& ctx) {
    Checker checker;
    RichTextEditor e;
    e.setPlainText("wrng\nwrng\nwrng\nwrng");
    e.setSpellChecker(&checker);
    gfx::DrawList list;
    ctx.RenderFrame(e, list, 240, 12);
    CHECK(checker.calls == 1);
    e.setCaret({3, 0});
    ctx.RenderFrame(e, list, 240, 12);
    CHECK(checker.calls == 2);
    e.recheckSpell();
    checker.onCheck = [&] { e.setPlainText("fresh"); };
    ctx.RenderFrame(e, list, 240, 12);
    CHECK(e.plainText() == "fresh");
    CHECK(checker.calls == 3);
    checker.onCheck = {};
    CHECK(!e.spellErrorAt({}));
    CHECK(checker.calls == 4);
}

void largeSpellViewport(ui::UiContext& ctx) {
    Checker checker;
    RichDocument doc;
    doc.blocks.resize(400, paragraph("wrng"));
    RichTextEditor editor(std::move(doc));
    editor.setSpellChecker(&checker);
    gfx::DrawList list;
    ctx.RenderFrame(editor, list, 280, 90);
    const float target = editor.layout().blockBounds()[200].y;
    CHECK(editor.onScroll({0, 0, 0, target}, ctx));
    ctx.RenderFrame(editor, list, 185, 90);
    CHECK(editor.scrollOffset().y == target);
    CHECK(editor.caret() == DocPos{});
    CHECK(checker.calls < 30);
    const auto& run = editor.layout().runs()[200];
    auto rects = editor.layout().selectionRects({200, 0}, {200, 4});
    CHECK(rects.size() == 1);
    CHECK(rects[0].x == run.rect.x && rects[0].y == run.rect.y);
    CHECK(rects[0].width == run.rect.width && rects[0].height == run.rect.height);
    auto red = Color{220, 30, 30}.rgba8();
    CHECK(std::any_of(list.prims().begin(), list.prims().end(), [&](const auto& p) {
        return p.fill_rgba == red && std::abs(p.y0 - (run.rect.bottom() - target - 1)) < 1;
    }));
    editor.setPlainText("replacement");
    ctx.RenderFrame(editor, list, 185, 90);
    CHECK(editor.scrollOffset().y == 0);
}

void spellRefreshDuringCheck() {
    Checker checker;
    RichTextEditor editor;
    editor.setPlainText("wrng");
    editor.setSpellChecker(&checker);
    checker.onCheck = [&] { editor.recheckSpell(); };
    CHECK(!editor.spellErrorAt({}));
    checker.onCheck = {};
    CHECK(editor.spellErrorAt({}) == SpellRange{0, 4});
    CHECK(checker.calls == 2);
}

void spellTeardown(ui::UiContext& ctx) {
    Checker checker;
    auto editor = std::make_unique<RichTextEditor>();
    editor->setPlainText("wrng");
    editor->setSpellChecker(&checker);
    editor->bounds = editor->clippedBounds = {0, 0, 200, 80};
    editor->states.focused = true;
    checker.onCheck = [&] { editor.reset(); };
    gfx::DrawList list;
    gfx::Painter painter(list);
    editor->paint(painter, ctx);
    CHECK(!editor);
}

void spellRelayout(ui::UiContext& ctx) {
    Checker checker;
    RichTextEditor e;
    e.setPlainText("wrng\nwrng");
    e.setSpellChecker(&checker);
    checker.onCheck = [&] {
        e.setImageCache(nullptr);
        e.onScroll({}, ctx);
    };
    e.bounds = {0, 0, 240, 100};
    e.clippedBounds = {0, 0, 240, 4};
    gfx::DrawList list;
    gfx::Painter painter(list);
    e.paint(painter, ctx);
    CHECK(checker.calls == 1);
    CHECK(std::none_of(list.prims().begin(), list.prims().end(), [](const auto& p) {
        return p.fill_rgba == Color{220, 30, 30}.rgba8();
    }));
    e.clippedBounds = e.bounds;
    e.paint(painter, ctx);
    CHECK(checker.calls == 2);
}

void clipboard(ui::UiContext& ctx) {
    RichTextEditor e;
    e.setPlainText("abc");
    key(e, ctx, Key::A, ModCtrl);
    key(e, ctx, Key::C, ModCtrl);
    CHECK(ctx.paste() == "abc");
    key(e, ctx, Key::X, ModCtrl);
    CHECK(e.plainText().empty());
    key(e, ctx, Key::V, ModCtrl);
    CHECK(e.plainText() == "abc");
    CHECK(e.pastePlain("\xff\x01x\r\ny"));
    CHECK(e.plainText() == "abcx\ny");
    Block rich = paragraph("\x01"
                           "abc");
    InlineSpan span{};
    span.start = 1;
    span.length = 3;
    span.style.bold = true;
    rich.spans.push_back(span);
    CHECK(e.pasteRich({{rich}}));
    CHECK(e.document().blocks.back().spans.back().style.bold);
    CHECK(e.document().blocks.back().spans.back().start == 1);
    rich.spans[0].length = 9;
    CHECK(!e.pasteRich({{rich}}));
    CHECK(!e.pastePlain(std::string(262145, 'x')));
    e.setPasteSanitizer([](RichDocument& doc) { doc.blocks.clear(); });
    CHECK(!e.pastePlain("veto"));
    CHECK(!e.pasteRich({{paragraph("veto")}}));
    e.setPasteSanitizer({});
    auto window = window::Window::createHeadless({});
    ctx.window = window.get();
    e.setSelection({1, 1}, {1, 4});
    e.indent();
    e.copy(ctx);
    RichTextEditor other;
    other.paste(ctx);
    CHECK(other.plainText() == "abc");
    CHECK(other.document().blocks.front().spans.at(0).style.bold);
    CHECK(other.document().blocks.front().style.margins.left == 21);
    ctx.window = nullptr;
}

void verticalMovement(ui::UiContext& ctx) {
    Block tall = paragraph("xy");
    tall.style.margins.top = 12;
    tall.style.padding.bottom = 18;
    InlineSpan span{};
    span.start = 1;
    span.length = 1;
    span.style.fontSizePx = 46;
    tall.spans.push_back(span);
    RichTextEditor e({{paragraph("first"), tall, paragraph("last")}});
    gfx::DrawList list;
    ctx.RenderFrame(e, list, 240, 180);
    key(e, ctx, Key::Down);
    CHECK(e.caret() == DocPos{1, 0});
    key(e, ctx, Key::Down, ModShift);
    CHECK(e.caret() == DocPos{2, 0});
    CHECK(e.anchor() == DocPos{1, 0});
    key(e, ctx, Key::Up);
    CHECK(e.caret() == DocPos{1, 0});
    key(e, ctx, Key::Up);
    CHECK(e.caret() == DocPos{});

    // A tall sibling in the first row must not steal Up from column zero.
    e.setDocument({});
    CHECK(e.insertTable(2, 2));
    e.setCaret({1, 0});
    e.setFontSize(60);
    CHECK(e.onText({"X"}, ctx));
    ctx.RenderFrame(e, list, 240, 180);
    e.setCaret({2, 0});
    key(e, ctx, Key::Up);
    CHECK(e.caret() == DocPos{});
}

void returnOnRule(ui::UiContext& ctx) {
    Block rule;
    rule.kind = BlockKind::Hr;
    rule.style.margins.top = 8;
    RichTextEditor e({{rule, paragraph("after")}});
    key(e, ctx, Key::Return);
    const auto& blocks = e.document().blocks;
    CHECK(blocks.size() == 3);
    CHECK(blocks[0].kind == BlockKind::Hr && blocks[0].style.margins.top == 8);
    CHECK(blocks[1].kind == BlockKind::Paragraph && blocks[1].text.empty());
    CHECK(blocks[2].text == "after");
    CHECK(e.caret() == DocPos{1, 0} && !e.hasSelection());
    CHECK(e.undo());
    CHECK(e.caret() == DocPos{} && e.document().blocks.size() == 2);
}

void ruleCaret(ui::UiContext& ctx) {
    Block rule;
    rule.kind = BlockKind::Hr;
    rule.style.margins.top = 8;
    rule.style.background = Color{128, 128, 128};
    RichDocument doc;
    doc.blocks.push_back(rule);
    doc.blocks.resize(15, paragraph("line"));
    InlineSpan highlighted{};
    highlighted.length = 4;
    highlighted.style.background = Color{12, 34, 56};
    doc.blocks[1].spans.push_back(highlighted);
    rule.style.padding.top = 5;
    doc.blocks.push_back(rule);
    doc.blocks.push_back(paragraph("after"));
    RichTextEditor e(std::move(doc));
    gfx::DrawList list;
    ctx.RenderFrame(e, list, 200, 48);
    ctx.focus(&e);
    e.setCaret({16, 0});
    ctx.RenderFrame(e, list, 200, 48);
    auto before = e.scrollOffset().y;
    CHECK(before > 0);
    key(e, ctx, Key::Left);
    CHECK(e.caret() == DocPos{15, 0});
    ctx.RenderFrame(e, list, 200, 48);
    CHECK(e.scrollOffset().y == before);
    auto y = e.layout().fills().back().rect.y - before;
    CHECK(std::any_of(list.prims().begin(), list.prims().end(), [&](const auto& prim) {
        return prim.x1 - prim.x0 == 1 && std::abs(prim.y0 - y) < .01f;
    }));
    key(e, ctx, Key::Down);
    CHECK(e.caret() == DocPos{16, 0});
    ctx.focus(nullptr);
}

void tabDispatch(ui::UiContext& ctx) {
    ui::Widget root;
    auto& editor = root.emplace<RichTextEditor>();
    auto& other = root.emplace<ui::Widget>();
    other.states.focusable = true;
    CHECK(editor.insertTable(2, 2));
    gfx::DrawList list;
    ctx.RenderFrame(root, list, 240, 120);
    ctx.focus(&editor);
    auto dispatch = [&](Key code, std::uint8_t mods = 0) {
        return ctx.dispatch(root, window::KeyEvent{code, 0, true, false, mods, {}});
    };
    CHECK(dispatch(Key::Tab));
    CHECK(ctx.focused() == &editor && editor.caret() == DocPos{1, 0});
    CHECK(dispatch(Key::Tab, ModShift));
    CHECK(ctx.focused() == &editor && editor.caret() == DocPos{});
    CHECK(!dispatch(Key::Tab, ModCtrl));
    CHECK(!dispatch(Key::Tab, window::ModAlt));
    CHECK(!dispatch(Key::B, ModCtrl | window::ModAlt));
    CHECK(!editor.typingStyle().bold && editor.caret() == DocPos{});
    CHECK(dispatch(Key::Tab, ModShift));
    CHECK(ctx.focused() == &other);
    ctx.focus(&editor);
    editor.setCaret({4, 0});
    CHECK(dispatch(Key::Tab));
    CHECK(ctx.focused() == &other);
    CHECK(dispatch(Key::Tab, ModShift));
    CHECK(ctx.focused() == &editor);
    CHECK(dispatch(Key::Tab, ModShift));
    CHECK(ctx.focused() == &other);
    ctx.focus(nullptr);
}

void pointerSignals(ui::UiContext& ctx) {
    RichTextEditor e;
    e.insertLink("url", "link");
    int links = 0, menus = 0;
    e.keep(e.linkActivated.connect([&](std::string url) {
        CHECK(url == "url");
        ++links;
    }));
    e.keep(e.contextMenuRequested.connect([&](gfx::PointF point, DocPos pos) {
        CHECK(point.x == 1 && point.y == 4);
        CHECK(pos == DocPos{});
        ++menus;
    }));
    gfx::DrawList list;
    ctx.RenderFrame(e, list, 240, 100);
    CHECK(e.onPointer({1, 4, window::MouseButton::Right, true}, ctx));
    CHECK(menus == 1);
    CHECK(e.onPointer({1, 4, window::MouseButton::Left, true}, ctx));
    CHECK(e.onPointer({1, 4, window::MouseButton::Left, false}, ctx));
    CHECK(links == 1);
    CHECK(e.onPointer({1, 4, window::MouseButton::Left, true}, ctx));
    e.clippedBounds.x = 10;
    CHECK(e.onPointer({1, 4, window::MouseButton::Left, false}, ctx));
    CHECK(links == 1);
}

void input(ui::UiContext& ctx) {
    RichTextEditor e;
    e.setPlainText("first line\nsecond\nthird\nfourth");
    gfx::DrawList list;
    ctx.RenderFrame(e, list, 240, 40);
    key(e, ctx, Key::End);
    CHECK(e.caret() == DocPos{0, 10});
    key(e, ctx, Key::Home);
    key(e, ctx, Key::Down);
    CHECK(e.caret() == DocPos{1, 0});
    key(e, ctx, Key::Up);
    CHECK(e.caret() == DocPos{});
    window::PointerButtonEvent click{2, 4, window::MouseButton::Left, true, 0, 2};
    CHECK(e.onPointer(click, ctx));
    CHECK(e.selectedPlainText() == "first");
    click.clickCount = 3;
    e.onPointer(click, ctx);
    CHECK(e.selectedPlainText() == "first line");
    click.clickCount = 1;
    e.onPointer(click, ctx);
    e.onMove({150, 4}, ctx);
    CHECK(e.hasSelection());
    e.onCancel();
    CHECK(!e.onMove({1, 2}, ctx));
    key(e, ctx, Key::End, ModCtrl);
    e.states.focused = true;
    CHECK(e.onPreedit({"preview"}, ctx));
    ctx.RenderFrame(e, list, 240, 40);
    CHECK(e.scrollOffset().y > 0);
    CHECK(e.plainText().ends_with("fourth"));
    e.onFocus(false);
}

void desktopScroll(ui::UiContext& ctx) {
    ctx.setCompactDesktop(true);
    RichDocument doc;
    doc.blocks.resize(30, paragraph("long text"));
    RichTextEditor editor(std::move(doc));
    gfx::DrawList list;
    ctx.RenderFrame(editor, list, 240, 100);
    ctx.focus(&editor);
    editor.setCaret({});
    ctx.RenderFrame(editor, list, 240, 100);
    CHECK(editor.scrollOffset().y == 0);
    CHECK(editor.onPointer({233, 6, window::MouseButton::Left, true}, ctx));
    CHECK(editor.onMove({233, 95}, ctx));
    CHECK(editor.onPointer({233, 95, window::MouseButton::Left, false}, ctx));
    ctx.RenderFrame(editor, list, 240, 100);
    CHECK(!editor.canConsumeScroll(0, 1));
    CHECK(editor.scrollOffset().y > 0 && editor.caret() == DocPos{});
    CHECK(!editor.hasSelection());
    ctx.focus(nullptr);
    ctx.setCompactDesktop(false);
}

void tableCellIncrementalSync(ui::UiContext& ctx) {
    Block tbl;
    tbl.kind = BlockKind::Table;
    tbl.table.rows.resize(2);
    tbl.table.rows[0].cells.resize(2);
    tbl.table.rows[1].cells.resize(2);
    tbl.table.rows[0].cells[0].blocks.push_back(paragraph("alpha"));
    tbl.table.rows[0].cells[1].blocks.push_back(paragraph("beta"));
    tbl.table.rows[1].cells[0].blocks.push_back(paragraph("gamma"));
    tbl.table.rows[1].cells[1].blocks.push_back(paragraph("delta"));
    RichDocument doc{{paragraph("before"), std::move(tbl), paragraph("after")}};
    RichTextEditor editor(std::move(doc));
    gfx::DrawList list;
    ctx.RenderFrame(editor, list, 320, 200);
    auto beforeGlyphs = editor.layout().runs().front().shaped.glyphs.data();
    editor.setCaret({2, 4}); // End of "beta" in row 0 col 1
    CHECK(editor.onText(window::TextInputEvent{"-edited"}, ctx));
    ctx.RenderFrame(editor, list, 320, 200);
    CHECK(editor.layout().runs().front().shaped.glyphs.data() == beforeGlyphs);
    CHECK(editor.value == editor.document().plainText());
    CHECK(editor.value == "before\nalpha\tbeta-edited\ngamma\tdelta\nafter");
    CHECK(editor.undo());
    ctx.RenderFrame(editor, list, 320, 200);
    CHECK(editor.value == "before\nalpha\tbeta\ngamma\tdelta\nafter");
}

} // namespace

int main() {
    auto font = gfx::FontFace::loadFile(NUSKI_TEST_FONT);
    CHECK(font.has_value());
    ui::UiContext ctx(*font);
    typing(ctx);
    keyEventTyping(ctx);
    history(ctx);
    longHistory(ctx, Key::Unknown);
    longHistory(ctx, Key::Backspace);
    longHistory(ctx, Key::Delete);
    byteBudget();
    deletionRuns(ctx);
    repeatedLetters(ctx);
    largeComposition(ctx);
    reflowPixels(ctx, false);
    reflowPixels(ctx, true);
    formatting(ctx);
    backwardsSelection();
    selectionAtBlockEnd();
    blockChanges();
    linksAndImages();
    tables(ctx);
    tableColumnMovement(ctx);
    cutEditableTable(ctx);
    protectedTable(ctx, 105, 2, 1, 1);
    protectedTable(ctx, 2, 21, 1, 1);
    protectedTable(ctx, 2, 2, 2, 1);
    protectedTable(ctx, 2, 2, 1, 2);
    nestedProtection();
    replacementGuards(ctx);
    callbacks(ctx);
    spelling(ctx);
    spellViewport(ctx);
    largeSpellViewport(ctx);
    spellRefreshDuringCheck();
    spellTeardown(ctx);
    spellRelayout(ctx);
    clipboard(ctx);
    verticalMovement(ctx);
    returnOnRule(ctx);
    ruleCaret(ctx);
    tabDispatch(ctx);
    pointerSignals(ctx);
    input(ctx);
    desktopScroll(ctx);
    tableCellIncrementalSync(ctx);
}
