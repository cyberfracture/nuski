// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/canvas/codecs.h>
#include <nuski/gfx/image.h>
#include <nuski/ui/app_chrome.h>
#include <nuski/ui/data_views.h>
#include <nuski/ui/desktop_controls.h>
#include <nuski/ui/overlays.h>
#include <nuski/ui/text_controls.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <source_location>
#include <string>
#include <vector>

using namespace nuski;
using namespace nuski::ui;

namespace {

void check(bool ok, std::source_location at = std::source_location::current()) {
    if (ok) return;
    std::cerr << at.file_name() << ':' << at.line() << '\n';
    std::abort();
}

using Bytes = std::vector<std::uint8_t>;

Bytes minimalGrayJpeg(unsigned w, unsigned h) {
    Bytes b{255, 216, 255, 219, 0, 67, 0};
    b.insert(b.end(), 64, 8);
    b.insert(b.end(), {255, 196, 0, 38, 0, 1});
    b.insert(b.end(), 15, 0);
    b.insert(b.end(), {0, 16, 1});
    b.insert(b.end(), 15, 0);
    b.insert(b.end(), {0, 255, 192, 0, 11, 8, std::uint8_t(h >> 8), std::uint8_t(h),
                       std::uint8_t(w >> 8), std::uint8_t(w), 1, 1, 0x11, 0,
                       255, 218, 0, 8, 1, 1, 0, 0, 63, 0});
    const std::size_t mcus = std::size_t((w + 7) / 8) * ((h + 7) / 8);
    b.insert(b.end(), mcus / 4, 0);
    if (const unsigned rem = unsigned(mcus % 4)) b.push_back(std::uint8_t((1u << (8 - 2 * rem)) - 1));
    b.insert(b.end(), {255, 217});
    return b;
}

void testPromotedJpeg() {
    const auto bytes = minimalGrayJpeg(16, 8);
    const auto direct = gfx::decodeJpeg(bytes);
    check(direct && direct->width == 16 && direct->height == 8);
    check(direct->pixels[0] == 128 && direct->pixels[3] == 255);
    const auto canvas = canvas::decodeJpeg(bytes);
    check(canvas && canvas->pixels == direct->pixels);
    check(!gfx::decodeJpeg(std::span(bytes).first(bytes.size() - 2)));
}

void testLucideSvg() {
    constexpr std::string_view svg = R"svg(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><path d="m6 9 6 6 6-6"/><path d="M4 21v-3a4 4 0 0 1 4-4h2"/><rect x="3" y="3" width="8" height="8" rx="2" ry="2"/><circle cx="17" cy="7" r="4"/><line x1="4" x2="20" y1="15" y2="15"/><polyline points="4 20 8 17 12 20"/></svg>)svg";
    const auto image = gfx::rasterizeSvg(svg, 24, 24);
    check(image && image->width == 24 && image->height == 24);
    unsigned covered = 0;
    for (std::size_t i = 3; i < image->pixels.size(); i += 4)
        covered += image->pixels[i] > 32;
    check(covered > 30);
}

struct Scene {
    gfx::DrawList list;
    UiContext c;
    OverlayStack root;

    explicit Scene(gfx::FontFace face) : c(std::move(face)) {
        root.role = SemanticRole::Window;
        root.semanticId = "root";
    }

    void frame(float w = 480, float h = 320) { c.RenderFrame(root, list, w, h, 1.f); }
    bool send(const window::InputEvent& e) { return c.dispatch(root, e); }

    void key(Key k) {
        KeyEvent e;
        e.key = k;
        e.pressed = true;
        check(send(e));
    }

    void click(float x, float y) {
        send(PointerButtonEvent{x, y, MouseButton::Left, true});
        send(PointerButtonEvent{x, y, MouseButton::Left, false});
    }
};

std::string wrappedParagraph() {
    return "alpha beta gamma delta epsilon zeta eta theta iota kappa lambda mu";
}

void exerciseWrappedNavigation(TextEdit& edit, Scene& s) {
    edit.select(0, 0);
    s.key(Key::End);
    const std::size_t firstEnd = edit.cursor();
    check(firstEnd > 0 && firstEnd < edit.text().size());
    s.key(Key::Down);
    check(edit.cursor() > firstEnd);
    s.key(Key::Home);
    check(edit.cursor() > 0 && edit.cursor() <= firstEnd + 2);
    const std::size_t secondStart = edit.cursor();
    s.key(Key::Up);
    check(edit.cursor() < secondStart);
    edit.select(0, 0);
    s.click(edit.bounds.x + 10.f, edit.bounds.y + 6.f + 21.f * 1.5f);
    check(edit.cursor() > 0);
}

void testWrappedTextEdit(gfx::FontFace face) {
    Scene s(face);
    UiContext shared(s.c.textResources());
    const auto generation = s.c.glyphs.glyphMapGeneration();
    s.c.setMonospaceFont(face);
    check(s.c.glyphs.glyphMapGeneration() > generation);
    check(s.c.monospaceFont().has_value());
    check(shared.monospaceFont() && shared.monospaceFont()->revision() == face.revision());
    auto& edit = s.root.emplace<TextEdit>(wrappedParagraph());
    edit.wordWrap = true;
    edit.monospace = true;
    edit.semanticId = "editor/wrapped";
    s.frame(150, 110);
    s.c.focus(&edit);
    exerciseWrappedNavigation(edit, s);
    edit.select(0, edit.text().size() / 2);
    s.frame(150, 110);

    Scene plain(face);
    auto& unwrapped = plain.root.emplace<TextEdit>(wrappedParagraph());
    plain.frame(150, 110);
    plain.c.focus(&unwrapped);
    unwrapped.select(0, 20);
    plain.key(Key::Home);
    check(unwrapped.cursor() == 0);
}

float caretTop(const Scene& s) {
    float top = -1;
    for (const auto& prim : s.list.prims()) {
        if (prim.kind != std::uint8_t(gfx::PrimKind::RoundedRect)) continue;
        if (std::abs(prim.x1 - prim.x0 - 1.f) > 0.01f || prim.y1 - prim.y0 != 17.f) continue;
        check(top < 0);
        top = prim.y0;
    }
    check(top >= 0);
    return top;
}

void testWrappedCaret(gfx::FontFace face) {
    Scene s(face);
    auto& edit = s.root.emplace<TextEdit>("word word word word word word");
    edit.wordWrap = true;
    s.frame(70, 160);
    s.c.focus(&edit);
    edit.select(0, 0);
    s.key(Key::End);
    const auto firstEnd = edit.cursor();
    check(firstEnd == 5 && edit.caretAffinity() == gfx::CaretAffinity::Upstream);
    s.frame(70, 160);
    const float firstTop = caretTop(s);
    check(firstTop == edit.bounds.y + 8.f);
    s.key(Key::Down);
    check(edit.cursor() == 2 * firstEnd && edit.caretAffinity() == gfx::CaretAffinity::Upstream);
    s.frame(70, 160);
    check(caretTop(s) == firstTop + 21.f);
    s.key(Key::Home);
    check(edit.cursor() == firstEnd && edit.caretAffinity() == gfx::CaretAffinity::Downstream);
    s.frame(70, 160);
    check(caretTop(s) == firstTop + 21.f);

    edit.baseDirection = gfx::BidiDirection::Rtl;
    edit.select(0, 0);
    const gfx::TextShapeParams rtl{.direction = edit.baseDirection};
    const auto layout = gfx::TextLayout::wrap(edit.text(), s.c.fontCollection(false), 14, 54, rtl);
    check(layout.lines.size() > 1);
    s.key(Key::End);
    check(edit.cursor() == layout.lines[1].beginByte);
}

void testEditorReflow(gfx::FontFace face) {
    Scene s(face);
    auto& edit = s.root.emplace<TextEdit>(wrappedParagraph());
    edit.wordWrap = true;
    s.frame(85, 75);
    s.c.focus(&edit);
    edit.select(edit.text().size(), edit.text().size());
    s.frame(85, 75);
    const float top = edit.bounds.y + 8.f;
    check(caretTop(s) > top);

    // Widening must not leave the entire document above the viewport.
    s.frame(1200, 75);
    check(caretTop(s) == top);
    s.frame(85, 75);
    check(caretTop(s) > top);
    edit.wordWrap = false;
    s.frame(85, 75);
    check(caretTop(s) == top);
    edit.wordWrap = true;
    s.frame(85, 75);
    check(caretTop(s) > top);
    check(edit.onScroll({0, 0, 0, -1000}, s.c));
    s.frame(90, 75);
    check(!edit.canConsumeScroll(0, -1));
}

void testWrappedEdits(gfx::FontFace face) {
    Scene s(face);
    auto& edit = s.root.emplace<TextEdit>("first\n\nlast\n");
    edit.wordWrap = true;
    s.frame(80, 500);
    s.c.focus(&edit);
    edit.select(6, 6);
    edit.insert(wrappedParagraph());
    s.frame(80, 500);
    const float wrappedTop = caretTop(s);
    const float secondTop = edit.bounds.y + 8.f + 21.f;
    check(wrappedTop > secondTop);
    edit.undo();
    s.frame(80, 500);
    check(caretTop(s) == secondTop);
    edit.redo();
    s.frame(80, 500);
    check(caretTop(s) == wrappedTop);
    edit.select(6, edit.text().size() - 6);
    edit.insert("two\nthree");
    s.frame(80, 500);
    check(caretTop(s) == secondTop + 21.f);
    edit.select(edit.text().size(), edit.text().size());
    s.frame(80, 500);
    check(caretTop(s) == secondTop + 63.f);
    s.key(Key::Up);
    check(edit.cursor() == edit.text().find("last"));

    // Direct Widget::value changes of equal byte length bypass the gap buffer.
    edit.setText("a\nb");
    s.frame(80, 500);
    check(caretTop(s) == secondTop);
    edit.value = "abc";
    s.frame(80, 500);
    check(caretTop(s) == edit.bounds.y + 8.f);
}

void testClosableTabs(gfx::FontFace face) {
    Scene s(face);
    auto& tabs = s.root.emplace<TabBar>();
    tabs.addTab("one", "One");
    auto& two = tabs.addTab("two", "Two", true);
    auto& three = tabs.addTab("three", "Three");
    tabs.addTab("four", "Four");
    std::vector<std::string> closes;
    auto conn = tabs.closeRequested.connect([&](std::string key) { closes.push_back(key); });
    s.frame(420, 60);
    s.click(two.bounds.x + 12.f, two.bounds.y + two.bounds.height * 0.5f);
    check(tabs.currentKey() == "two");
    s.click(two.bounds.right() - 14.f, two.bounds.y + two.bounds.height * 0.5f);
    check(closes.size() == 1 && closes[0] == "two");
    check(tabs.currentKey() == "two" && tabs.tabCount() == 4);
    check(tabs.removeTab("two"));
    check(tabs.tabCount() == 3 && tabs.currentKey() == "three");
    s.frame(420, 60);
    tabs.select(0);
    s.click(three.bounds.x + 12.f, three.bounds.y + three.bounds.height * 0.5f);
    check(tabs.currentKey() == "three" && tabs.currentIndex() == 1);
    check(!tabs.removeTab("missing"));
    tabs.clearTabs();
    check(tabs.tabCount() == 0 && tabs.currentKey().empty());
    s.frame(420, 60);
}

void testSelectionInk(gfx::FontFace face) {
    Scene s(face);
    s.c.theme.text = {15, 20, 32};
    s.c.theme.onSelection = {245, 250, 255};
    auto& edit = s.root.emplace<LineEdit>("125");
    edit.compact = true;
    s.frame();
    s.c.focus(&edit);
    edit.select(2, 1);
    s.frame();
    std::vector<std::uint32_t> ink;
    for (const auto& prim : s.list.prims())
        if (prim.kind == std::uint8_t(gfx::PrimKind::GlyphMask)) ink.push_back(prim.fill_rgba);
    check(ink.size() == 3);
    check(ink[0] == s.c.rgba(s.c.theme.text).premultiply().pack() && ink[0] == ink[2]);
    check(ink[1] == s.c.rgba(s.c.theme.onSelection).premultiply().pack());
}

void testCompactDesktop(gfx::FontFace face) {
    Scene s(face);
    auto& split = s.root.emplace<Splitter>();
    auto& edit = split.emplace<LineEdit>("hello");
    edit.compact = true;
    auto& table = split.emplace<TableView>();
    table.setHeaderHeight(22);
    table.setColumns({{"id", "ID"}});
    table.setRows({{"A"}, {"B"}});
    s.frame(508, 90);
    check(table.headerCellBounds(0).height == 22 && table.rowBounds(0).y == 22);
    check(table.maxScrollY() == 0);
    s.click(table.bounds.x + 24, 25);
    check(table.selectedRow() == 0);
    split.firstCollapsible = true;
    split.minFirst = 150.f;
    s.send(PointerButtonEvent{254.f, 12.f, MouseButton::Left, true});
    s.send(PointerMoveEvent{12.f, 12.f});
    s.send(PointerButtonEvent{12.f, 12.f, MouseButton::Left, false});
    s.frame(508, 90);
    check(!edit.visible && split.dividerBounds().x == 0 && table.bounds.width == 500);
    s.send(PointerButtonEvent{4.f, 12.f, MouseButton::Left, true});
    s.send(PointerMoveEvent{204.f, 12.f});
    s.send(PointerButtonEvent{204.f, 12.f, MouseButton::Left, false});
    check(edit.visible && edit.bounds.width == 200 && table.bounds.width == 300);
    check(edit.text() == "hello" && table.selectedRow() == 0);
}

void testSplitterBounds(gfx::FontFace face) {
    Scene s(face);
    auto& split = s.root.emplace<Splitter>(Direction::Row, 0.5f);
    auto& first = split.emplace<Button>("first");
    auto& second = split.emplace<Button>("second");
    split.minFirst = 310.5f;
    split.minSecond = 140.f;
    s.frame(508, 160);
    split.setRatio(0.01f);
    check(first.bounds.width == 310.5f);
    split.setRatio(0.99f);
    check(second.bounds.width >= 140.f);
    const float ratio = split.ratio();
    const auto divider = split.dividerBounds();
    s.send(PointerButtonEvent{divider.x + 4.f, divider.y + 10.f, MouseButton::Left, true});
    check(split.states.pressed && s.c.captured() == &split);
    split.setSecondVisible(false);
    check(!split.states.pressed && !s.c.captured());
    check(!second.visible);
    check(split.dividerBounds().empty());
    check(first.bounds.width == split.bounds.width);
    check(second.bounds.width == 0.f);
    s.frame(508, 160);
    s.c.focus(&first);
    s.key(Key::Tab);
    check(s.c.focused() == &split);
    split.setSecondVisible(true);
    check(!split.dividerBounds().empty());
    check(second.visible && second.bounds.width > 0.f);
    s.send(PointerMoveEvent{40.f, 10.f});
    check(split.ratio() == ratio);
    s.c.focus(&first);
    s.key(Key::Tab);
    check(s.c.focused() == &second);

    split.direction = Direction::Column;
    split.minPaneSize = 150.f;
    split.minFirst = 80.f;
    split.minSecond = 410.f;
    s.frame(160, 508);
    split.setRatio(0.01f);
    check(first.bounds.height == 80.f);
    split.setRatio(0.99f);
    check(second.bounds.height == 410.f);
}

void testMenuColumns(gfx::FontFace face) {
    Scene s(face);
    auto popup = std::make_unique<PopupMenu>();
    popup->minimumWidth = 0;
    auto& row = popup->addItem("x", "X", false, false, "XX");
    popup->addItem("y", "Y", false, false, "X");
    check(row.accessibleName == "X" && row.semanticDescription() == "XX");
    auto& menu = s.root.push(std::move(popup), s.c, RectF{10, 20, 0, 0});
    s.frame();
    const auto width = menu.bounds.width;
    check(menu.bounds.height == 68 && row.bounds.height == 28);
    check(row.bounds.y == menu.bounds.y + 6);
    std::vector<gfx::DrawPrim> glyphs;
    for (const auto& prim : s.list.prims())
        if (prim.kind == std::uint8_t(gfx::PrimKind::GlyphMask)) glyphs.push_back(prim);
    check(glyphs.size() == 5);
    check(glyphs[1].x0 - glyphs[0].x1 >= 21);
    check(std::abs(glyphs[2].x1 - glyphs[4].x1) <= 1);
    check(glyphs[0].fill_rgba != glyphs[1].fill_rgba);
    row.states.checked = true;
    s.frame();
    check(std::abs(menu.bounds.width - width - 22) < 0.01f);
    row.states.checked = false;
    static_cast<PopupMenu&>(menu).addItem("z", "X", true);
    s.frame();
    check(std::abs(menu.bounds.width - width - 22) < 0.01f);
}

void testTallDropdown(gfx::FontFace face) {
    for (bool up : {false, true}) {
        Scene s(face);
        auto popup = std::make_unique<PopupMenu>();
        for (int i = 0; i < 40; ++i) popup->addItem(std::to_string(i), "Item");
        const RectF trigger{72, up ? 276.f : 12.f, 60, 32};
        auto& menu = s.root.push(std::move(popup), s.c, trigger);
        s.frame();
        check(menu.bounds.x == trigger.x);
        check(up ? menu.bounds.bottom() == trigger.y : menu.bounds.y == trigger.bottom());
        check(menu.bounds.height == 276);
        check(menu.children().front()->bounds.right() < menu.bounds.right() - 12);
        s.frame(480, 360);
        check(menu.bounds.height == (up ? 276 : 316));
    }
}

void testTallSubmenu(gfx::FontFace face) {
    Scene s(face);
    auto popup = std::make_unique<PopupMenu>();
    auto& row = popup->addSubmenu("lang", "Language", [](PopupMenu& m) {
        for (int i = 0; i < 40; ++i) m.addItem(std::to_string(i), "Item");
    });
    const RectF trigger{275, 8, 40, 32};
    auto& parent = s.root.push(std::move(popup), s.c, trigger);
    s.frame();
    s.send(PointerMoveEvent{row.bounds.x + 10, row.bounds.y + 10});
    s.frame();
    auto* child = s.root.top();
    check(child && child != &parent && child->bounds.right() <= parent.bounds.x);
    check(child->bounds.y == trigger.bottom() && child->bounds.bottom() == 320);
}

void testMenuChevron(gfx::FontFace face) {
    Scene s(face);
    auto popup = std::make_unique<PopupMenu>();
    auto& more = popup->addSubmenu("more", "More", [](PopupMenu&) {});
    s.root.push(std::move(popup), s.c, RectF{40, 50, 0, 0});
    s.c.RenderFrame(s.root, s.list, 480, 320, 2.f);
    for (const auto& prim : s.list.prims()) {
        if (prim.kind != std::uint8_t(gfx::PrimKind::GlyphMask)) continue;
        if (prim.x1 - prim.x0 != 36) continue;
        check(prim.x1 == 2 * (more.bounds.right() - 8));
        check((prim.y0 + prim.y1) / 2 == 2 * (more.bounds.y + 14));
        return;
    }
    check(false);
}

void testPopupKeys(gfx::FontFace face) {
    Scene s(face);
    auto popup = std::make_unique<PopupMenu>();
    popup->addSeparator();
    popup->addItem("off", "Disabled").states.enabled = false;
    auto& first = popup->addItem("first", "First");
    popup->addSeparator();
    auto& more = popup->addSubmenu("more", "More", [](PopupMenu& sub) {
        sub.addItem("off", "Disabled").states.enabled = false;
        sub.addItem("leaf", "Leaf");
    });
    popup->addSeparator();
    auto& menu = static_cast<PopupMenu&>(s.root.push(std::move(popup), s.c));
    s.frame();
    check(!first.states.selected && !more.states.selected);
    s.key(Key::Up);
    check(more.states.selected);
    s.key(Key::Down);
    check(first.states.selected);
    s.key(Key::End);
    check(more.states.selected);
    s.key(Key::Home);
    check(first.states.selected);
    menu.highlight(PopupMenu::kNoHighlight);
    s.key(Key::Down);
    check(first.states.selected);
    s.key(Key::Down);
    s.key(Key::Right);
    check(s.root.top() != &menu && s.root.top()->children()[1]->states.selected);
    s.key(Key::Left);
    check(s.root.top() == &menu && more.states.selected);
    menu.highlightFirst();
    check(first.states.selected);
}

void testSubmenuCorridor(gfx::FontFace face) {
    HeadlessEventLoop loop;
    Scene s(face);
    s.c.loop = &loop;
    auto popup = std::make_unique<PopupMenu>();
    auto& more = popup->addSubmenu("more", "More", [](PopupMenu& sub) {
        sub.addItem("one", "One");
        sub.addItem("two", "Two");
        sub.addItem("three", "Three");
    });
    auto& next = popup->addItem("next", "Next");
    auto& menu = s.root.push(std::move(popup), s.c, RectF{10, 20, 0, 0});
    s.frame();
    const PointerMoveEvent start{more.bounds.x + 12, more.bounds.y + 14};
    const PointerMoveEvent diagonal{next.bounds.right() - 20, next.bounds.y + 4};
    s.send(start);
    auto* child = s.root.top();
    check(child != &menu && !child->children()[0]->states.selected);
    s.send(diagonal);
    loop.advance(Clock::Time{140});
    loop.runOnce();
    check(s.root.top() == child && more.states.selected);
    s.send(PointerMoveEvent{child->bounds.x + 12, child->bounds.y + 40});
    loop.advance(Clock::Time{120});
    loop.runOnce();
    check(s.root.top() == child && child->children()[1]->states.selected);
    s.send(start);
    s.send(diagonal);
    loop.advance(Clock::Time{250});
    loop.runOnce();
    check(s.root.top() == &menu && next.states.selected);
    s.send(start);
    s.send(PointerMoveEvent{next.bounds.x + 10, next.bounds.y + 4});
    check(s.root.top() == &menu);
    s.c.loop = nullptr;
    s.send(start);
    s.send(diagonal);
    check(s.root.top() == &menu && next.states.selected);
}

void testSubmenuHoverCancellation(gfx::FontFace face) {
    HeadlessEventLoop loop;
    Scene s(face);
    s.c.loop = &loop;
    auto popup = std::make_unique<PopupMenu>();
    auto& more = popup->addSubmenu("more", "More", [](PopupMenu& sub) {
        sub.addItem("one", "One");
        sub.addItem("two", "Two");
    });
    auto& next = popup->addItem("next", "Next");
    popup->addSeparator();
    auto& menu = s.root.push(std::move(popup), s.c, RectF{10, 20, 0, 0});
    s.frame();
    const PointerMoveEvent start{more.bounds.x + 12, more.bounds.y + 14};
    const PointerMoveEvent diagonal{next.bounds.right() - 20, next.bounds.y + 4};
    s.send(start);
    auto* child = s.root.top();
    check(child && child != &menu);
    auto enterCorridor = [&] {
        s.send(start);
        s.send(diagonal);
        check(loop.activeTimerCount() == 1);
    };
    auto waitPastDelay = [&] {
        loop.advance(Clock::Time{250});
        loop.runOnce();
        check(more.states.selected && !next.states.selected);
    };
    const auto divider = menu.children().back()->bounds;
    const PointerMoveEvent padding{menu.bounds.x + 2, next.bounds.y + 4};
    const PointerMoveEvent separator{divider.x + 4, divider.y + 0.5f};
    const PointerMoveEvent outside{s.root.bounds.right() - 4, s.root.bounds.bottom() - 4};
    for (auto exit : {padding, separator, outside}) {
        enterCorridor();
        s.send(exit);
        check(loop.activeTimerCount() == 0);
        waitPastDelay();
        check(s.root.top() == child);
    }

    enterCorridor();
    auto& modal = s.root.push(std::make_unique<ModalDialog>("Settings"), s.c);
    waitPastDelay();
    check(s.root.top() == &modal);
    check(s.root.close(s.c));
    check(s.root.top() == child);
}

void testAdjacentSubmenuCorridor(gfx::FontFace face, bool flipped) {
    HeadlessEventLoop loop;
    Scene s(face);
    s.c.loop = &loop;
    auto popup = std::make_unique<PopupMenu>();
    auto populate = [](PopupMenu& sub) {
        sub.addItem("one", "One");
        sub.addItem("two", "Two");
    };
    auto& first = popup->addSubmenu("first", "First", populate);
    auto& second = popup->addSubmenu("second", "Second", populate);
    auto& next = popup->addItem("next", "Next");
    std::vector<std::string> chosen;
    auto connection = popup->triggered.connect([&](std::string key) { chosen.push_back(key); });
    s.root.push(std::move(popup), s.c, RectF{flipped ? 470.f : 10.f, 20, 0, 0});
    s.frame();
    const float x = flipped ? first.bounds.right() - 12 : first.bounds.x + 12;
    s.send(PointerMoveEvent{x, first.bounds.y + 14});
    auto* original = s.root.top();
    s.send(PointerMoveEvent{x, second.bounds.y + 14});
    auto* child = s.root.top();
    check(child != original && second.states.selected);
    const PointerMoveEvent diagonal{flipped ? next.bounds.x + 20 : next.bounds.right() - 20,
                                    next.bounds.y + 4};
    s.send(diagonal);
    loop.advance(Clock::Time{150});
    loop.runOnce();
    check(s.root.top() == child && second.states.selected);
    s.click(diagonal.x, diagonal.y);
    check(!s.root.top());
    check(chosen == std::vector<std::string>{"next"});
    loop.advance(Clock::Time{100});
    loop.runOnce();
    check(!s.root.top() && chosen.size() == 1);
}

void testSubmenuExit(gfx::FontFace face, bool flipped) {
    HeadlessEventLoop loop;
    Scene s(face);
    s.c.loop = &loop;
    auto popup = std::make_unique<PopupMenu>();
    auto& more = popup->addSubmenu("more", "More", [](PopupMenu& sub) {
        sub.addItem("one", "One");
        sub.addItem("two", "Two");
        sub.addItem("three", "Three");
    });
    auto& next = popup->addItem("next", "Next");
    auto& menu = s.root.push(std::move(popup), s.c, RectF{flipped ? 470.f : 10.f, 20, 0, 0});
    s.frame();
    const float start = flipped ? more.bounds.right() - 12 : more.bounds.x + 12;
    const float exit = flipped ? next.bounds.x + 20 : next.bounds.right() - 20;
    s.send(PointerMoveEvent{start, more.bounds.y + 14});
    auto* child = s.root.top();
    check(child);
    check(child != &menu);
    if (flipped) check(child->bounds.right() == menu.bounds.x);
    else check(child->bounds.x == more.bounds.right());
    const auto leaf = child->children()[1]->bounds;
    s.send(PointerMoveEvent{leaf.x + 10, leaf.y + 10});
    check(child->children()[1]->states.selected);
    // This point is inside the original corridor, but the pointer has already entered the child.
    s.send(PointerMoveEvent{exit, next.bounds.y + 4});
    check(s.root.top() == &menu && next.states.selected);
}

void testNestedHover(gfx::FontFace face) {
    Scene s(face);
    auto popup = std::make_unique<PopupMenu>();
    auto& first = popup->addSubmenu("one", "One", [](PopupMenu& sub) {
        sub.addSubmenu("two", "Two", [](PopupMenu& leaf) { leaf.addItem("end", "End"); });
    });
    auto& next = popup->addItem("next", "Next");
    auto& menu = s.root.push(std::move(popup), s.c, RectF{10, 20, 0, 0});
    s.frame();
    s.send(PointerMoveEvent{first.bounds.x + 12, first.bounds.y + 12});
    auto* child = s.root.top();
    check(child && child != &menu);
    auto second = child->children().front()->bounds;
    s.send(PointerMoveEvent{second.x + 12, second.y + 12});
    check(s.root.top() != child && s.root.top()->children().front()->accessibleName == "End");
    s.send(PointerMoveEvent{next.bounds.x + 12, next.bounds.y + 12});
    check(s.root.top() == &menu && next.states.selected);
    check(s.c.focused() == &menu);
}

void testClippedMenuRow(gfx::FontFace face) {
    Scene s(face);
    auto popup = std::make_unique<PopupMenu>();
    auto& first = popup->addItem("one", "One");
    auto& second = popup->addItem("two", "Two");
    auto& menu = s.root.push(std::move(popup), s.c);
    s.frame(240, 44);
    const auto row = second.bounds;
    check(row.bottom() > second.clippedBounds.bottom());
    check(!menu.onMove({row.x + 10, row.bottom() - 1}, s.c));
    check(!first.states.selected && !second.states.selected);
}

void testPopupSubmenu(gfx::FontFace face) {
    Scene s(face);
    auto popup = std::make_unique<PopupMenu>();
    popup->addSubmenu("more", "More", [](PopupMenu& sub) {
        sub.addItem("leaf", "Leaf action");
    });
    std::vector<std::string> triggered;
    auto conn = popup->triggered.connect([&](std::string key) { triggered.push_back(key); });
    auto& menu = static_cast<PopupMenu&>(s.root.push(std::move(popup), s.c, RectF{20, 20, 0, 0}));
    s.frame();
    check(s.root.top() == &menu);
    const auto item = menu.children()[0]->bounds;
    s.send(PointerMoveEvent{item.x + item.width * 0.5f, item.y + item.height * 0.5f});
    auto* top = s.root.top();
    check(top && top != &menu);
    s.frame();
    const auto leaf = top->children()[0]->bounds;
    s.click(leaf.x + leaf.width * 0.5f, leaf.y + leaf.height * 0.5f);
    check(triggered.size() == 1 && triggered[0] == "leaf");
    check(s.root.top() == nullptr);
}

void testPopupReopen(gfx::FontFace face) {
    Scene s(face);
    auto popup = std::make_unique<PopupMenu>();
    auto populate = [](PopupMenu& menu) { menu.addItem("leaf", "Leaf"); };
    auto& first = popup->addSubmenu("first", "First", populate);
    auto& second = popup->addSubmenu("second", "Second", populate);
    auto& parent = s.root.push(std::move(popup), s.c);
    s.frame();
    first.activate(s.c);
    auto* original = s.root.top();
    check(original && original != &parent);
    first.activate(s.c);
    check(s.root.top() == original);
    check(s.root.close(s.c));
    check(!original->visible);
    first.activate(s.c);
    auto* reopened = s.root.top();
    check(reopened && reopened != original && reopened != &parent);
    second.activate(s.c);
    check(!reopened->visible);
    check(s.root.top() && s.root.top() != &parent);
    check(s.root.close(s.c));
    check(s.root.top() == &parent);
}

void testPopupDialog(gfx::FontFace face) {
    Scene s(face);
    auto& opener = s.root.emplace<Button>("Open");
    s.frame();
    s.c.focus(&opener);
    auto popup = std::make_unique<PopupMenu>();
    popup->addSubmenu("one", "One", [&](PopupMenu& child) {
        child.addSubmenu("two", "Two", [&](PopupMenu& leaf) {
            leaf.addItem("show", "Show dialog");
            leaf.keep(leaf.triggered.connect([&](std::string) { check(!s.root.top()); }));
        });
    });
    auto conn = popup->triggered.connect([&](std::string key) {
        check(key == "show" && !s.root.top());
        check(s.c.focused() == &opener);
        s.c.flushDeferred();
        s.root.push(std::make_unique<ModalDialog>("Opened"), s.c);
    });
    popup->highlightFirst();
    s.root.push(std::move(popup), s.c);
    s.key(Key::Return);
    s.key(Key::Return);
    const auto item = s.root.top()->children().front()->bounds;
    s.click(item.x + 10, item.y + 10);
    check(s.root.top() && s.root.top()->role == SemanticRole::Dialog);
    check(!s.root.top()->states.focusable);
    check(s.c.focused() && s.c.focused()->within(*s.root.top()));
    check(s.c.focused()->accessibleName == "Close");
    check(s.root.close(s.c));
    check(!s.root.top() && s.c.focused() == &opener);
}

void testToolButtonCaption(gfx::FontFace face) {
    Scene s(face);
    auto& tool = s.root.emplace<ToolButton>("", "Add");
    tool.setMask("add", gfx::MaskImage{16, 16, Bytes(256, 255)});
    s.frame(34, 34);
    check(!tool.showTextBesideIcon && tool.measure(200, 34).width == 34);
    tool.preferred = {30, 30};
    tool.showTextBesideIcon = true;
    const auto size = tool.measure(200, 30);
    check(size.width >= 30 + s.c.width("Add") && size.height == 30);
    s.frame(size.width, size.height);
    check(!tool.textTruncated);
    std::vector<gfx::DrawPrim> masks;
    for (const auto& prim : s.list.prims())
        if (prim.kind == std::uint8_t(gfx::PrimKind::GlyphMask)) masks.push_back(prim);
    check(masks.size() == 4);
    check(masks.front().x1 - masks.front().x0 == 16.f);
    check(masks.front().x1 < masks[1].x0);
}

} // namespace

int main() {
    try {
        auto face = gfx::FontFace::loadFile(NUSKI_TEST_FONT);
        check(face.has_value());
        testPromotedJpeg();
        testLucideSvg();
        testWrappedTextEdit(*face);
        testWrappedCaret(*face);
        testEditorReflow(*face);
        testWrappedEdits(*face);
        testClosableTabs(*face);
        testSplitterBounds(*face);
        testCompactDesktop(*face);
        testSelectionInk(*face);
        testMenuColumns(*face);
        testTallDropdown(*face);
        testTallSubmenu(*face);
        testMenuChevron(*face);
        testPopupKeys(*face);
        testSubmenuCorridor(*face);
        testSubmenuHoverCancellation(*face);
        testAdjacentSubmenuCorridor(*face, false);
        testAdjacentSubmenuCorridor(*face, true);
        testSubmenuExit(*face, false);
        testSubmenuExit(*face, true);
        testNestedHover(*face);
        testClippedMenuRow(*face);
        testPopupSubmenu(*face);
        testPopupReopen(*face);
        testPopupDialog(*face);
        testToolButtonCaption(*face);
    } catch (const std::exception& error) {
        std::cerr << "test_ui_desktop_additions failed: " << error.what() << '\n';
        return 1;
    }
    return 0;
}
