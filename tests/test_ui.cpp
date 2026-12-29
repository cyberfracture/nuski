// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/ui/animation.h>
#include <nuski/ui/app_chrome.h>
#include <nuski/ui/desktop_controls.h>
#include <nuski/ui/kit.h>
#include <nuski/ui/overlays.h>
#include <nuski/ui/rich_controls.h>
#include <nuski/ui/text_controls.h>
#include <nuski/ui/virtual_list.h>
#include <nuski/gfx/software_backend.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <iostream>
#include <source_location>

using namespace nuski;
using namespace nuski::ui;

namespace {
void check(bool ok, std::source_location at = std::source_location::current()) {
    if (!ok) throw std::runtime_error(std::string(at.file_name()) + ":" + std::to_string(at.line()));
}

struct Scene {
    gfx::DrawList list;
    UiContext c;
    OverlayStack root;
    explicit Scene(gfx::FontFace face) : c(std::move(face)) { root.role = SemanticRole::Window; }
    void frame(float w = 480, float h = 320, float scale = 1) { c.RenderFrame(root, list, w, h, scale); }
    bool send(const window::InputEvent& e) { return c.dispatch(root, e); }
    void key(Key k, uint8_t mods = 0) {
        KeyEvent e;
        e.key = k;
        e.mods = mods;
        e.pressed = true;
        check(send(e));
    }
    void click(float x, float y) {
        send(PointerButtonEvent{x, y, MouseButton::Left, true});
        send(PointerButtonEvent{x, y, MouseButton::Left, false});
    }
    void click(const Widget& w) {
        auto b = w.bounds;
        click(b.x + b.width / 2, b.y + b.height / 2);
    }
};

void flex(gfx::FontFace face) {
    Scene s(face);
    auto& box = s.root.emplace<FlexBox>(Direction::Row, 10.f, 5.f);
    auto& a = box.emplace<Widget>();
    auto& b = box.emplace<Widget>();
    a.preferred = b.preferred = {60, 20};
    b.flexGrow = 1;
    s.frame(200, 80);
    check(a.bounds.x == 5 && b.bounds.width == 120);
    check(b.bounds.height == 70);
    auto revision = s.c.layoutRevision;
    s.frame(200, 80);
    check(revision == s.c.layoutRevision);
    s.frame(100, 80);
    check(a.bounds.width == 40 && b.bounds.width == 40);
    check(s.c.layoutRevision > revision);
    box.wrap = true;
    box.align = Align::End;
    s.frame(100, 80);
    check(b.bounds.y == 35);
    box.wrap = false;
    b.flexGrow = 0;
    box.justify = Justify::End;
    s.frame(200, 80);
    check(a.bounds.x == 65 && b.bounds.y == 55);
}

void gridAndStack(gfx::FontFace face) {
    Scene s(face);
    auto& grid = s.root.emplace<GridBox>(std::vector<GridTrack>{GridTrack::fixed(30), GridTrack::automatic(),
                                                                GridTrack::fr(), GridTrack::fr(2)},
                                         5.f);
    grid.emplace<Label>("X");
    grid.emplace<Widget>().preferred = {25, 18};
    auto& third = grid.emplace<Widget>();
    auto& stack = grid.emplace<StackBox>();
    auto& one = stack.emplace<Button>("First");
    auto& two = stack.emplace<Button>("Second");
    s.frame(280, 120);
    check(third.bounds.width == 70 && stack.bounds.width == 140);
    check(one.visible && !two.visible);
    stack.active = 1;
    s.frame(280, 120);
    check(s.root.hitTest(200, 10) == &two);
    s.key(Key::Tab);
    check(s.c.focused() == &two);
}

void focusAndLifetime(gfx::FontFace face) {
    Scene s(face);
    auto& page = s.root.emplace<FlexBox>(Direction::Column);
    auto& first = page.emplace<Button>("First", ButtonVariant::Primary);
    first.semanticId = "picker/targets/firefox";
    page.emplace<Button>("Disabled").states.enabled = false;
    auto& second = page.emplace<Button>("Last", ButtonVariant::Danger);
    int calls = 0;
    auto connection = first.clicked.connect([&] { ++calls; });
    s.c.shortcut(Key::S, window::ModCtrl, [&] { ++calls; });
    s.frame();
    check(s.root.find(first.semanticId) == &first);
    s.key(Key::Tab);
    s.key(Key::Return);
    s.key(Key::Tab);
    check(s.c.focused() == &second);
    s.key(Key::Tab, window::ModShift);
    check(first.states.focused);
    s.key(Key::S, window::ModCtrl);
    s.click(first);
    check(calls == 3);
    auto ref = WeakRef<Button>(first);
    s.send(PointerButtonEvent{5, 5, MouseButton::Left, true});
    check(s.c.captured() == &first);
    s.c.destroyLater(first);
    check(ref.alive() && !s.c.focused());
    s.frame();
    check(!ref.alive() && !s.c.captured());
}

void choices(gfx::FontFace face) {
    Scene s(face);
    auto& col = s.root.emplace<FlexBox>(Direction::Column, 4.f);
    auto& toggle = col.emplace<ToggleSwitch>("Enabled");
    auto& checkBox = col.emplace<CheckBox>("Backup");
    auto& a = col.emplace<RadioButton>("Open", "group", true);
    auto& b = col.emplace<RadioButton>("Close", "group");
    auto& seg = col.emplace<SegmentedControl>(std::vector<std::string>{"One", "Two", "Three"});
    auto& combo = col.emplace<ComboBox>(std::vector<std::string>{"A", "B", "C"});
    s.frame();
    s.click(toggle);
    s.click(checkBox);
    s.click(b);
    check(toggle.states.checked && checkBox.states.checked);
    check(!a.states.checked && b.states.checked);
    s.click(seg);
    check(seg.currentIndex() == 1);
    s.key(Key::Right);
    check(seg.value == "Three");
    s.click(combo);
    check(combo.states.expanded && s.root.top());
    s.frame();
    s.key(Key::Home);
    s.key(Key::Down);
    s.key(Key::Return);
    check(combo.value == "B" && !combo.states.expanded);
    check(s.c.focused() == &combo);
    s.key(Key::Space);
    s.key(Key::Escape);
    check(!s.root.top());
}

void edit(gfx::FontFace face) {
    Scene s(face);
    std::string accent = "e\xcc\x81", emoji = "👩‍💻";
    auto& line = s.root.emplace<LineEdit>("a" + accent + emoji);
    s.frame(240, 36);
    s.key(Key::Tab);
    s.key(Key::Left, window::ModShift);
    check(line.selectedText() == emoji);
    s.key(Key::X, window::ModCtrl);
    check(line.text() == "a" + accent);
    s.key(Key::Backspace);
    check(line.text() == "a");
    s.key(Key::Z, window::ModCtrl);
    check(line.text() == "a" + accent);
    s.key(Key::Y, window::ModCtrl);
    s.key(Key::V, window::ModCtrl);
    check(line.text() == "a" + emoji);
    s.key(Key::A, window::ModCtrl);
    s.key(Key::C, window::ModCtrl);
    check(s.c.paste() == line.text());
    s.key(Key::Delete);
    line.placeholder = "Enter text";
    s.frame(240, 36);
    check(s.send(window::ImePreeditEvent{"編", 0, 3}));
    check(line.text().empty() && line.preedit() == "編");
    s.frame(240, 36);
    check(s.send(window::TextInputEvent{"編集"}));
    check(line.text() == "編集" && line.preedit().empty());
    int signals = 0;
    auto enter = line.enterPressed.connect([&] { ++signals; });
    auto escape = line.escapePressed.connect([&] { ++signals; });
    s.key(Key::Return);
    s.key(Key::Escape);
    check(signals == 2);
}

void multiline(gfx::FontFace face) {
    GapBuffer buffer;
    buffer.insert(0, std::string(64, 'a'));
    buffer.replace(1, 62, "B");
    buffer.insert(2, "C");
    buffer.erase(0, 1);
    check(buffer.str() == "BCa");
    Scene s(face);
    auto& edit = s.root.emplace<TextEdit>("abc");
    s.frame(260, 70);
    s.key(Key::Tab);
    s.key(Key::Return);
    s.send(window::TextInputEvent{"xy\r\nz"});
    check(edit.text() == "abc\nxy\nz");
    s.key(Key::Home);
    s.key(Key::Up);
    check(edit.cursor() == 4);
    s.key(Key::Backspace);
    check(edit.text() == "abcxy\nz");
    s.key(Key::Z, window::ModCtrl);
    s.key(Key::A, window::ModCtrl);
    s.frame(260, 70);
    check(edit.selectedText() == "abc\nxy\nz");
}

void scroll(gfx::FontFace face) {
    Scene s(face);
    auto& area = s.root.emplace<ScrollArea>();
    auto& content = area.emplace<FlexBox>(Direction::Column);
    auto& combo = content.emplace<ComboBox>(std::vector<std::string>{"A", "B", "C", "D", "E"});
    auto& inner = content.emplace<ScrollArea>();
    inner.preferred.height = 60;
    auto& child = inner.emplace<Label>("short");
    content.emplace<Widget>().preferred.height = 400;
    s.frame(240, 140);
    check(s.send(ScrollEvent{12, 12, 0, 10}));
    check(combo.currentIndex() == 0 && area.offset() == 10);
    check(s.send(ScrollEvent{12, 40, 0, 10}));
    check(inner.offset() == 0 && area.offset() == 20);
    area.scrollTo(0);
    child.preferred.height = 150;
    s.frame(240, 140);
    check(s.send(ScrollEvent{12, 40, 0, 100}));
    check(inner.offset() == 90 && area.offset() == 0);
    check(s.send(ScrollEvent{12, 40, 0, 15}));
    check(area.offset() == 15);
    check(combo.clippedBounds.height == 19);
    area.scrollTo(0);
    s.click(combo);
    s.frame(240, 140);
    check(s.send(ScrollEvent{12, 50, 0, 30}));
    check(area.offset() == 0);
    s.key(Key::Escape);
    auto thumb = area.handle();
    s.send(PointerButtonEvent{thumb.x + 1, thumb.y + 1, MouseButton::Left, true});
    s.send(PointerMoveEvent{thumb.x + 1, 130});
    s.send(PointerButtonEvent{thumb.x + 1, 130, MouseButton::Left, false});
    check(area.offset() > 0);
}

std::vector<VirtualList::Item> rows() {
    std::vector<VirtualList::Item> result;
    for (int i = 0; i < 1000; ++i)
        result.push_back({std::to_string(i), "Item " + std::to_string(i), "Notes"});
    return result;
}

void listModes(gfx::FontFace face) {
    Scene s(face);
    auto& list = s.root.emplace<VirtualList>(rows());
    list.semanticId = "picker/targets";
    s.frame(440, 220);
    check(list.itemBounds(0).height == 48);
    s.key(Key::Tab);
    s.key(Key::Down);
    check(list.currentIndex() == 0);
    list.setMode(VirtualList::Mode::Compact);
    s.frame(440, 220);
    check(list.itemBounds(1).y == 28);
    list.setMode(VirtualList::Mode::Cards);
    s.frame(440, 220);
    check(list.itemBounds(1).y == 0 && list.itemBounds(1).x > 0);
    s.key(Key::Down);
    check(list.currentIndex() == 2);
    s.key(Key::End);
    check(list.offset() == list.maximum());
    s.key(Key::Up);
    check(list.itemId(list.currentIndex()) == "picker/targets/997");
    s.key(Key::Home);
    int activations = 0;
    auto active = list.activated.connect([&](std::string key, bool ctrl) {
        check(key == "0");
        activations += ctrl ? 2 : 1;
    });
    s.key(Key::Return);
    s.key(Key::Return, window::ModCtrl);
    check(activations == 3);
    int painted = 0;
    list.paintItem = [&](Painter&, UiContext&, RectF, const VirtualList::Item&, bool) { ++painted; };
    s.frame(440, 220);
    check(painted == 6);
}

void drag(gfx::FontFace face) {
    Scene s(face);
    auto& list = s.root.emplace<VirtualList>(rows());
    s.frame();
    int moves = 0;
    auto reorder = list.reorderRequested.connect([&](std::string from, std::string before) {
        check(from == "0" && before == "2");
        ++moves;
    });
    std::string menu;
    auto context = list.contextMenuRequested.connect([&](std::string key, float, float) { menu = key; });
    s.send(PointerButtonEvent{10, 60, MouseButton::Right, true});
    s.send(PointerButtonEvent{10, 60, MouseButton::Right, false});
    check(menu == "1");
    auto start = [&] {
        s.send(PointerButtonEvent{10, 10, MouseButton::Left, true});
        s.send(PointerMoveEvent{20, 100});
        check(list.dragging() && list.insertionIndex() == 2);
        s.frame();
    };
    start();
    s.key(Key::Escape);
    s.send(PointerButtonEvent{20, 100, MouseButton::Left, false});
    check(!list.dragging() && moves == 0);
    start();
    s.send(PointerButtonEvent{20, 100, MouseButton::Left, false});
    check(moves == 1);
}

void overlays(gfx::FontFace face) {
    Scene s(face);
    auto& button = s.root.emplace<Button>("Menu");
    s.frame();
    s.c.focus(&button);
    auto popup = std::make_unique<PopupMenu>();
    popup->addItem("first", "First");
    popup->addSeparator();
    auto& item = popup->addItem("second", "Second", true);
    std::string key;
    auto chosen = popup->triggered.connect([&](std::string id) { key = id; });
    auto& menu = s.root.push(std::move(popup), s.c, RectF{470, 310, 0, 0});
    s.frame();
    check(menu.bounds.right() <= 470 && menu.bounds.bottom() <= 310);
    s.key(Key::Home);
    s.key(Key::Down);
    s.key(Key::Return);
    check(key == "second" && item.states.checked);
    check(s.c.focused() == &button);
    s.frame();
    auto confirm = std::make_unique<ConfirmDialog>("Remove", "Remove the row?");
    bool accepted = false;
    auto result = confirm->finished.connect([&](bool ok) { accepted = ok; });
    s.root.push(std::move(confirm), s.c);
    s.frame();
    s.key(Key::Return);
    check(accepted && !s.root.top());
    s.root.push(std::make_unique<ModalDialog>("Options"), s.c);
    s.key(Key::Escape);
    check(!s.root.top());
    s.root.push(std::make_unique<ConfirmDialog>("Quit", "Exit?"), s.c);
    s.click(1, 1);
    check(!s.root.top());
}

void kit(gfx::FontFace face) {
    Scene s(face);
    auto& row = s.root.emplace<FlexBox>();
    auto& rail = row.emplace<NavRail>();
    rail.semanticId = "nav";
    auto& first = rail.addItem("home", "Home", "H", "1");
    rail.addItem("settings", "Settings", "S");
    auto& col = row.emplace<FlexBox>(Direction::Column, 10.f, 8.f);
    col.flexGrow = 1;
    auto& header = col.emplace<PageHeader>("Preferences", "Configure shortcuts");
    header.actions.emplace<ToolButton>("+", "Add");
    auto& card = col.emplace<SectionCard>("Rules", "Manage rules", std::make_unique<Button>("New"));
    card.addRow(std::make_unique<SettingRow>("Launch", "On login", std::make_unique<ToggleSwitch>()));
    card.addRow(std::make_unique<StatusPill>("Ready", StatusPill::Tone::Success));
    auto& bar = col.emplace<SaveBar>();
    check(!bar.visible);
    bar.setDirty(true);
    int requests = 0;
    auto discard = bar.discardRequested.connect([&] { ++requests; });
    auto save = bar.saveRequested.connect([&] { ++requests; });
    auto back = header.backRequested.connect([&] { ++requests; });
    s.frame(800, 480);
    s.click(first);
    check(rail.value == "home" && first.states.selected);
    s.click(header.back);
    s.click(*bar.children()[2]);
    s.click(*bar.children()[3]);
    check(requests == 3);
    ResponsiveController controller;
    int transitions = 0;
    auto connection = controller.changed.connect([&](auto mode) {
        ++transitions;
        rail.setCompact(mode == ResponsiveController::Mode::Compact);
    });
    for (float width : {1200.f, 900.f, 600.f, 590.f})
        controller.update(width);
    rail.setBadge("home", "3");
    s.frame(590, 480);
    check(transitions == 3 && rail.bounds.width == 64);
}

uint64_t digest(Scene& s, Theme theme) {
    s.c.theme = themeTokens(theme);
    s.frame(240, 140, 1.5f);
    auto prims = s.list.prims();
    check(std::any_of(prims.begin(), prims.end(), [](const auto& p) {
        return p.kind == uint8_t(gfx::PrimKind::GlyphMask) && p.semantic_id == semanticHash("title");
    }));
    gfx::SoftwareBackend backend;
    check(backend.resize(360, 210, gfx::FramebufferFormat::RGBA8));
    backend.render(s.list, s.c.glyphs.atlas, s.c.sprites.atlas);
    auto pixels = backend.pixels();
    gfx::Image image{360, 210, {pixels.begin(), pixels.end()}};
    auto png = gfx::encodePng(image);
    check(png.size() > 64);
    auto decoded = gfx::decodePng(png);
    check(decoded && decoded->pixels == image.pixels);
    uint64_t result = 14695981039346656037ull;
    for (auto b : png)
        result = (result ^ b) * 1099511628211ull;
    return result;
}

void render(gfx::FontFace face) {
    Scene s(face);
    auto& col = s.root.emplace<FlexBox>(Direction::Column, 4.f, 6.f);
    auto& title = col.emplace<Label>("Test glyphs");
    title.semanticId = "title";
    auto& label = col.emplace<Label>(std::string(100, 'A'));
    label.allowElide = true;
    auto& tool = col.emplace<ToolButton>("+", "Add");
    tool.setMask("add", {2, 2, {0, 255, 255, 0}});
    col.emplace<Button>("Save", ButtonVariant::Primary);
    auto light = digest(s, Theme::Daylight);
    check(label.textTruncated && !title.textTruncated);
    check(light != 0 && light == digest(s, Theme::Daylight));
    auto dark = digest(s, Theme::Midnight);
    check(dark != light && dark == digest(s, Theme::Midnight));
    check(light == digest(s, Theme::Daylight));
    auto sprite = s.c.sprites.get("icon", {1, 1, {255, 0, 0, 128}});
    check(sprite && s.c.sprites.atlas.valid(*sprite));
    check(s.c.glyphs.atlas.format() == gfx::AtlasFormat::R8);
    check(s.c.sprites.atlas.format() == gfx::AtlasFormat::RGBA8);
    s.send(PointerMoveEvent{10, tool.bounds.y + 4});
    s.frame();
    check(s.c.hovered() == &tool);
}

bool hasColorRect(const gfx::DrawList& list, Color color) {
    auto expected = UiContext::rgba(color).premultiply().pack();
    for (const auto& p : list.prims())
        if (p.kind == uint8_t(gfx::PrimKind::RoundedRect) && p.fill_rgba == expected) return true;
    return false;
}

bool matchesBox(const gfx::DrawPrim& p, RectF box) {
    return p.x0 == box.x && p.y0 == box.y && p.x1 == box.right() && p.y1 == box.bottom();
}

Color rectFillAt(const Scene& s, RectF box) {
    box = s.c.physical(box);
    const auto prims = s.list.prims();
    for (auto it = prims.rbegin(); it != prims.rend(); ++it) {
        const auto& p = *it;
        if (p.kind == uint8_t(gfx::PrimKind::RoundedRect) && p.fill_rgba && matchesBox(p, box))
            return Color::fromPremultipliedRgba8(p.fill_rgba);
    }
    return {0, 0, 0, 0};
}

void selectedGhostFeedback(gfx::FontFace face) {
    Scene s(face);
    auto& button = s.root.emplace<Button>("Item", ButtonVariant::Ghost);
    button.states.selected = true;
    s.frame(160, 32);
    const auto checkedFill = [&](bool hovered) {
        const ButtonVisualState state{.variant = ButtonVariant::Ghost, .hovered = hovered, .checked = true};
        return resolveButtonAppearance(s.c.theme, s.c.style, state, button.bounds.height).fill;
    };
    check(rectFillAt(s, button.bounds).premultipliedRgba8() == checkedFill(false).premultipliedRgba8());
    s.send(PointerMoveEvent{40, 16});
    for (auto role : {SemanticRole::Button, SemanticRole::MenuItem, SemanticRole::NavItem}) {
        button.role = role;
        s.frame(160, 32);
        check(button.hovered);
        const auto expected = role == SemanticRole::Button ? checkedFill(true) : s.c.theme.selection;
        check(rectFillAt(s, button.bounds).premultipliedRgba8() == expected.premultipliedRgba8());
        const auto stripe = rectFillAt(s, {2, 7, 3, 18});
        check(!stripe.a);
    }
}

void buttonFeedback(gfx::FontFace face) {
    Scene s(face);
    auto& button = s.root.emplace<Button>("Remove", ButtonVariant::Danger);
    s.frame();
    check(hasColorRect(s.list, s.c.theme.danger));
    s.send(PointerMoveEvent{8, 8});
    check(button.cursorShape() == window::CursorShape::Pointer);
    s.frame();
    check(!hasColorRect(s.list, s.c.theme.danger));
    s.send(PointerButtonEvent{8, 8, MouseButton::Left, true});
    check(button.states.pressed);
    s.send(PointerMoveEvent{-2, 8});
    check(!button.states.pressed);
    s.send(PointerMoveEvent{8, 8});
    check(button.states.pressed);
    s.send(PointerMoveEvent{-1e9f, -1e9f});
    check(!s.c.hovered() && !button.states.pressed);
    button.states.enabled = false;
    check(button.cursorShape() == window::CursorShape::Default);
}

void selectionContrast(gfx::FontFace face) {
    Scene s(face);
    auto& column = s.root.emplace<FlexBox>(Direction::Column);
    auto& rail = column.emplace<NavRail>();
    rail.addItem("light", "Daylight", "D");
    rail.select("light");
    column.emplace<SegmentedControl>(std::vector<std::string>{"List"});
    auto& tool = column.emplace<ToolButton>("+", "Add");
    tool.semanticId = "selection/tool";
    tool.states.checked = true;
    for (auto theme : {Theme::Daylight, Theme::Midnight, Theme::SolarizedDark}) {
        s.c.theme = themeTokens(theme);
        s.frame();
        check(hasColorRect(s.list, s.c.theme.selection));
        const auto toolFill = rectFillAt(s, tool.bounds);
        check(toolFill.a > 0);
        const auto toolBg = blend(toolFill, s.c.theme.window);
        size_t glyphs = 0;
        for (const auto& p : s.list.prims()) {
            if (p.kind != uint8_t(gfx::PrimKind::GlyphMask)) continue;
            ++glyphs;
            auto ink = Color::fromPremultipliedRgba8(p.fill_rgba);
            const auto bg = p.semantic_id == semanticHash(tool.semanticId) ? toolBg : s.c.theme.selection;
            check(contrast(ink, bg) >= 4.5);
        }
        check(glyphs > 0);
    }
}

void segmentFeedback(gfx::FontFace face) {
    Scene s(face);
    auto& seg = s.root.emplace<SegmentedControl>(std::vector<std::string>{"One", "Two", "Three"});
    s.frame(300, 34);
    check(seg.cursorShape() == window::CursorShape::Pointer);
    check(hasColorRect(s.list, s.c.theme.selection));
    s.send(PointerMoveEvent{50, 16});
    check(s.send(PointerMoveEvent{150, 16}));
    s.frame(300, 34);
    check(hasColorRect(s.list, s.c.theme.surfaceHover));
    s.send(PointerButtonEvent{150, 16, MouseButton::Left, true});
    s.frame(300, 34);
    check(seg.states.pressed && hasColorRect(s.list, s.c.theme.surfacePressed));
    s.c.cancelCapture();
    s.frame(300, 34);
    check(!seg.states.pressed && !hasColorRect(s.list, s.c.theme.surfacePressed));
    s.click(250, 16);
    check(seg.currentIndex() == 2 && !seg.states.pressed);
}

gfx::MaskImage solidMask(unsigned px) {
    return {px, px, std::vector<uint8_t>(px * px, 255)};
}

void clearableEdit(gfx::FontFace face) {
    Scene s(face);
    auto& line = s.root.emplace<LineEdit>("query");
    line.clearable = true;
    unsigned size = 0;
    line.setLeadingMask("search", [&](unsigned px) { return solidMask(size = px); });
    int changes = 0;
    auto connection = line.changed.connect([&](std::string) { ++changes; });
    s.frame(240, 34, 1.5f);
    check(size == 27);
    s.click(34, 17);
    check(line.cursor() == 0 && line.cursorShape() == window::CursorShape::Text);
    check(s.send(PointerMoveEvent{223, 17}));
    check(line.cursorShape() == window::CursorShape::Pointer);
    s.frame(240, 34, 1.5f);
    check(hasColorRect(s.list, s.c.theme.surfaceHover));
    s.send(PointerButtonEvent{223, 17, MouseButton::Left, true});
    s.send(PointerButtonEvent{40, 17, MouseButton::Left, false});
    check(changes == 0);
    s.click(223, 17);
    check(line.text().empty() && changes == 1);
    check(s.c.focused() == &line && line.cursorShape() == window::CursorShape::Text);
    s.key(Key::Z, window::ModCtrl);
    check(line.text() == "query");
    auto& area = s.root.emplace<TextEdit>("keep");
    area.clearable = true;
    s.frame(240, 34);
    s.click(223, 17);
    check(area.text() == "keep" && area.cursorShape() == window::CursorShape::Text);
}

bool hasDirtyDot(const Scene& s) {
    auto accent = UiContext::rgba(s.c.theme.accent).premultiply().pack();
    for (const auto& p : s.list.prims())
        if (p.kind == uint8_t(gfx::PrimKind::RoundedRect) && p.fill_rgba == accent &&
            p.x1 - p.x0 == 7 && p.y1 - p.y0 == 7)
            return true;
    return false;
}

void railFeedback(gfx::FontFace face) {
    Scene s(face);
    auto& rail = s.root.emplace<NavRail>();
    auto& home = rail.addItem("home", "Home", "H", "1", "Overview");
    auto& other = rail.addItem("other", "Other", "O");
    std::vector<unsigned> sizes;
    rail.setItemMask("home", "house", [&](unsigned px) {
        sizes.push_back(px);
        return solidMask(px);
    });
    rail.select("home");
    rail.setDirty("home", true);
    s.frame(210, 200);
    check(home.bounds.height == 54 && other.bounds.height == 42);
    check(home.cursorShape() == window::CursorShape::Pointer);
    check(hasDirtyDot(s) && hasColorRect(s.list, s.c.theme.selection));
    rail.setDirty("home", false);
    s.frame(210, 200);
    check(!hasDirtyDot(s));
    rail.setCompact(true);
    s.frame(64, 200, 1.5f);
    check(home.bounds.height == 44);
    check(sizes == std::vector<unsigned>{20, 30});
}

void listFeedback(gfx::FontFace face) {
    Scene s(face);
    auto& list = s.root.emplace<VirtualList>(rows());
    s.frame();
    check(list.cursorShape() == window::CursorShape::Default);
    s.send(PointerMoveEvent{10, 10});
    check(s.send(PointerMoveEvent{10, 60}));
    check(list.hoveredIndex() == 1 && list.cursorShape() == window::CursorShape::Pointer);
    s.send(PointerButtonEvent{10, 60, MouseButton::Left, true});
    s.send(PointerMoveEvent{17, 60});
    check(list.pressedIndex() == 1 && !list.dragging());
    s.send(PointerMoveEvent{18, 60});
    check(list.dragging() && list.cursorShape() == window::CursorShape::Grabbing);
    s.send(PointerButtonEvent{18, 60, MouseButton::Left, false});
    check(list.pressedIndex() == VirtualList::none && list.cursorShape() == window::CursorShape::Pointer);
    s.send(ScrollEvent{18, 60, 0, 48});
    check(list.hoveredIndex() == 2);
    s.send(PointerButtonEvent{18, 60, MouseButton::Left, true});
    s.c.cancelCapture();
    check(list.pressedIndex() == VirtualList::none && list.hoveredIndex() == VirtualList::none);
    s.send(PointerMoveEvent{10, 10});
    s.send(PointerMoveEvent{-1e9f, -1e9f});
    check(list.hoveredIndex() == VirtualList::none);
    check(list.cursorShape() == window::CursorShape::Default);
}

void listMetrics(gfx::FontFace face) {
    Scene s(face);
    auto& list = s.root.emplace<VirtualList>(rows());
    list.listStride = 56;
    list.compactStride = 32;
    list.cardStride = 120;
    list.cardMinWidth = 140;
    s.frame(440, 220);
    check(list.itemBounds(1).y == 56);
    list.setMode(VirtualList::Mode::Compact);
    check(list.itemBounds(1).y == 32);
    list.setMode(VirtualList::Mode::Cards);
    check(list.itemBounds(2).y == 0 && list.itemBounds(3).y == 120);
}

void tooltipRegressions(gfx::FontFace face) {
    HeadlessEventLoop loop;
    UiContext c(face, themeTokens(), &loop);
    OverlayStack root;
    gfx::DrawList list;
    auto& rail = root.emplace<NavRail>();
    auto& gen = rail.addItem("general", "General", "G");
    c.RenderFrame(root, list, 480, 320, 1.5f);
    check(c.dispatch(root, PointerMoveEvent{gen.bounds.x + 12, gen.bounds.y + 12}));
    loop.advance(std::chrono::milliseconds(500));
    loop.run();
    c.RenderFrame(root, list, 480, 320, 1.5f);
    check(!hasColorRect(list, c.theme.tooltip));
    rail.setCompact(true);
    c.RenderFrame(root, list, 480, 320, 1.5f);
    c.dispatch(root, PointerMoveEvent{400, 300});
    c.dispatch(root, PointerMoveEvent{gen.bounds.x + 12, gen.bounds.y + 12});
    loop.advance(std::chrono::milliseconds(200));
    loop.run();
    c.RenderFrame(root, list, 480, 320, 1.5f);
    check(!hasColorRect(list, c.theme.tooltip));
    loop.advance(std::chrono::milliseconds(300));
    loop.run();
    c.RenderFrame(root, list, 480, 320, 1.5f);
    check(hasColorRect(list, c.theme.tooltip));
    auto expected = UiContext::rgba(c.theme.onTooltip).premultiply().pack();
    size_t tipGlyphs = 0;
    for (const auto& p : list.prims())
        if (p.kind == uint8_t(gfx::PrimKind::GlyphMask) && p.fill_rgba == expected) ++tipGlyphs;
    check(tipGlyphs == 7);
    auto exact = gfx::TextLayout::measure("General", face, 14, 1.5);
    check(gfx::TextLayout::ellipsize("General", face, 14, exact.width, 1.5) == "General");
}

void overlayAndSaveBar(gfx::FontFace face) {
    Scene s(face);
    auto& col = s.root.emplace<FlexBox>(Direction::Column, 0.f, 0.f);
    auto& sc = col.emplace<ScrollArea>();
    sc.flexGrow = 1;
    sc.overlayScrollbar = true;
    auto& box = sc.emplace<FlexBox>(Direction::Column, 4.f, 4.f);
    for (int i = 0; i < 12; ++i) box.emplace<Button>("Row " + std::to_string(i));
    auto& bar = col.emplace<SaveBar>("Ready");
    bar.alwaysVisible = true;
    bar.setDirty(false);
    s.frame(260, 200);
    check(bar.visible && bar.bounds.height > 0);
    float steadyHeight = bar.bounds.height;
    check(box.bounds.width == sc.bounds.width);
    check(!hasColorRect(s.list, s.c.theme.borderStrong));
    s.send(PointerMoveEvent{sc.bounds.x + 20, sc.bounds.y + 20});
    s.frame(260, 200);
    check(hasColorRect(s.list, s.c.theme.borderStrong));
    bar.setDirty(true);
    s.frame(260, 200);
    check(bar.visible && bar.bounds.height == steadyHeight);
}
size_t countKind(const gfx::DrawList& list, gfx::PrimKind kind) {
    size_t count = 0;
    for (const auto& p : list.prims())
        if (p.kind == uint8_t(kind)) ++count;
    return count;
}

void noMissingGlyphTofu(gfx::FontFace face) {
    Scene s(face);
    auto& col = s.root.emplace<FlexBox>(Direction::Column, 6.f, 6.f);
    col.emplace<PageHeader>("Title", "Sub", true);
    auto& bar = col.emplace<SaveBar>("Unsaved changes");
    bar.setDirty(true);
    col.emplace<Label>("Symbols: \xe2\x9c\x93 \xe2\x86\x90 \xe2\x86\x92 \xe2\x86\x91 \xe2\x86\x93 "
                       "\xe2\x97\x8f \xe2\x80\xa6 \xe2\x80\x93 \xe2\x80\x94 \xe2\x80\xa2 \xc2\xb7");
    auto popup = std::make_unique<PopupMenu>();
    popup->addItem("a", "System", true, true);
    popup->addItem("b", "Dark", true, false);
    s.root.push(std::move(popup), s.c, RectF{20, 20, 0, 0});
    s.frame(480, 320);
    check(countKind(s.list, gfx::PrimKind::Capsule) == 5);
    check(hasDirtyDot(s));
    check(s.c.glyphs.missingGlyphs == 0);

    Scene pua(face);
    pua.root.emplace<Label>("\xee\x80\x80");
    pua.frame(200, 60);
    check(countKind(pua.list, gfx::PrimKind::GlyphMask) == 0);
    check(pua.c.glyphs.missingGlyphs == 1);
}

void reversedDestruction(gfx::FontFace face) {
    OverlayStack root;
    auto& col = root.emplace<FlexBox>(Direction::Column, 4.f, 4.f);
    auto& label = col.emplace<Label>("Hello world");
    auto& btn = col.emplace<Button>("Click");
    gfx::DrawList list;
    {
        UiContext ctx(face);
        ctx.RenderFrame(root, list, 320, 200);
        ctx.focus(&btn);
        ctx.dispatch(root, PointerMoveEvent{btn.bounds.x + 5, btn.bounds.y + 5});
        ctx.dispatch(root, PointerButtonEvent{btn.bounds.x + 5, btn.bounds.y + 5, MouseButton::Left, true});
        check(btn.states.focused);
        check(btn.hovered);
        check(ctx.captured() == &btn);
    }
    check(!btn.states.focused);
    check(!btn.hovered);
    check(!btn.states.pressed);
    auto fallback = label.measureCached(320, 200);
    check(fallback.width > 0);

    UiContext ctx2(face);
    ctx2.RenderFrame(root, list, 320, 200, 1.5f);
    auto& extra = col.emplace<Label>("Added after bind");
    check(std::abs(extra.measure(320, 200).width - ctx2.width("Added after bind", 14)) < 0.01f);
    ctx2.RenderFrame(root, list, 320, 200, 1.5f);
    check(extra.bounds.width > 0);
}

void saveBarAccessors(gfx::FontFace face) {
    Scene s(face);
    auto& bar = s.root.emplace<SaveBar>("Profile changes");
    bar.setDirty(true);
    bar.discardButton().semanticId = "changes/discard";
    bar.saveButton().semanticId = "changes/save";
    check(&bar.discardButton() != &bar.saveButton());
    check(bar.discardButton().accessibleName == "Discard");
    check(bar.saveButton().accessibleName == "Save");
    check(s.root.find("changes/discard") == &bar.discardButton());
    check(s.root.find("changes/save") == &bar.saveButton());
    int discards = 0, saves = 0;
    auto dConn = bar.discardRequested.connect([&] { ++discards; });
    auto sConn = bar.saveRequested.connect([&] { ++saves; });
    s.frame(480, 80);
    s.click(bar.discardButton());
    check(discards == 1);
    check(saves == 0);
    s.click(bar.saveButton());
    check(discards == 1);
    check(saves == 1);
}

void steadyStateCaches(gfx::FontFace face) {
    Scene s(face);
    auto& col = s.root.emplace<FlexBox>(Direction::Column, 4.f, 6.f);
    col.emplace<Label>("Hello   world   with   spaces");
    auto& elided = col.emplace<Label>("A very long label with spaces that must be ellipsized inside a narrow box");
    elided.allowElide = true;
    col.emplace<Button>("Save changes");
    s.frame(160, 140);
    check(elided.textTruncated);
    check(s.c.glyphs.rasterizations > 0);
    check(s.c.shapeMisses > 0);
    check(s.c.ellipsizeMisses > 0);
    s.c.glyphs.rasterizations = 0;
    s.c.shapeMisses = 0;
    s.c.ellipsizeMisses = 0;
    s.frame(160, 140);
    check(s.c.glyphs.rasterizations == 0);
    check(s.c.shapeMisses == 0);
    check(s.c.ellipsizeMisses == 0);

    Scene fit(face);
    fit.root.emplace<Button>("OK");
    fit.frame(200, 40);
    Scene clipped(face);
    clipped.root.emplace<Button>(std::string(80, 'A'));
    clipped.frame(200, 40);
    check(fit.list.clips().size() < clipped.list.clips().size());
}

void layoutConstraintsAndInsets(gfx::FontFace face) {
    Scene s(face);
    auto& wMin = s.root.emplace<Widget>();
    wMin.preferred = {20, 10};
    wMin.minSize = {50, 30};
    auto m1 = wMin.measure(400, 400);
    check(m1.width == 50);
    check(m1.height == 30);

    auto& wMax = s.root.emplace<Widget>();
    wMax.preferred = {200, 100};
    wMax.maxSize = {120, 60};
    auto m2 = wMax.measure(400, 400);
    check(m2.width == 120);
    check(m2.height == 60);

    Scene insetScene(face);
    auto& fb = insetScene.root.emplace<FlexBox>(Direction::Row, 0.f, 99.f);
    fb.insets = {10, 4, 20, 8};
    auto& inner = fb.emplace<Widget>();
    inner.preferred = {40, 20};
    inner.flexGrow = 1;
    auto fbSize = fb.measure(400, 400);
    check(fbSize.width == 70);
    check(fbSize.height == 32);
    insetScene.frame(200, 100);
    check(inner.bounds.x == 10);
    check(inner.bounds.y == 4);
    check(inner.bounds.width == 170);
    check(inner.bounds.height == 88);

    Scene flexScene(face);
    auto& row = flexScene.root.emplace<FlexBox>(Direction::Row, 0.f, 0.f);
    auto& a = row.emplace<Widget>();
    auto& b = row.emplace<Widget>();
    a.preferred = {50, 20};
    b.preferred = {50, 20};
    a.flexGrow = 1;
    b.flexGrow = 1;
    a.maxSize.width = 100;
    flexScene.frame(300, 60);
    check(a.bounds.width == 100);
    check(b.bounds.width == 200);

    b.maxSize.width = 120;
    row.justify = Justify::End;
    flexScene.frame(300, 60);
    check(a.bounds.width == 100);
    check(b.bounds.width == 120);
    check(a.bounds.x == 80);
    check(b.bounds.x == 180);

    row.justify = Justify::Start;
    a.preferred = {100, 20};
    b.preferred = {100, 20};
    a.flexGrow = 0;
    b.flexGrow = 0;
    a.maxSize.width = std::numeric_limits<float>::infinity();
    b.maxSize.width = std::numeric_limits<float>::infinity();
    a.minSize.width = 80;
    b.minSize.width = 0;
    flexScene.frame(140, 60);
    check(a.bounds.width == 80);
    check(b.bounds.width == 60);
}

struct CountingWidget : public Widget {
    int measures{};
    SizeF measure(float w, float h) override {
        ++measures;
        return Widget::measure(w, h);
    }
};

void gridAndOverlayCaching(gfx::FontFace face) {
    Scene s(face);
    auto& grid = s.root.emplace<GridBox>(
        std::vector<GridTrack>{GridTrack::fixed(40), GridTrack::automatic(), GridTrack::fr(1), GridTrack::fr(2)},
        6.f);
    auto& c0 = grid.emplace<CountingWidget>();
    auto& c1 = grid.emplace<CountingWidget>();
    auto& c2 = grid.emplace<CountingWidget>();
    auto& c3 = grid.emplace<CountingWidget>();
    c0.preferred = {30, 20};
    c1.preferred = {50, 25};
    c2.preferred = {20, 15};
    c3.preferred = {20, 35};
    s.frame(240, 100);
    check(c0.bounds.width == 40);
    check(c1.bounds.width == 50);
    check(c2.bounds.width == 44);
    check(c3.bounds.width == 88);
    check(c0.bounds.height == 35);
    check(c3.bounds.height == 35);
    check(c0.measures == 1);
    check(c1.measures == 2);
    check(c2.measures == 1);
    check(c3.measures == 1);
    s.frame(300, 100);
    check(c2.bounds.width == 64);
    check(c3.bounds.width == 128);

    Scene ov(face);
    auto modalPtr = std::make_unique<CountingWidget>();
    modalPtr->preferred = {120, 60};
    auto& modal = static_cast<CountingWidget&>(ov.root.push(std::move(modalPtr), ov.c));
    ov.frame(480, 320);
    check(modal.bounds.x == 180);
    check(modal.bounds.y == 130);
    check(modal.bounds.width == 120);
    check(modal.bounds.height == 60);
    modal.measures = 0;
    ov.frame(480, 320);
    check(modal.measures == 1);
}

struct ImeSpyWindow final : public window::Window {
    int imeCalls{};
    RectF lastIme{};
    window::NativeSurfaceHandle surfaceHandle() const noexcept override { return {}; }
    std::uint32_t logicalWidth() const noexcept override { return 320; }
    std::uint32_t logicalHeight() const noexcept override { return 120; }
    std::uint32_t physicalWidth() const noexcept override { return 320; }
    std::uint32_t physicalHeight() const noexcept override { return 120; }
    float scale() const noexcept override { return 1.0f; }
    void setTitle(std::string_view) override {}
    window::CursorShape lastCursor{window::CursorShape::Default};
    int cursorCalls{};
    void setCursor(window::CursorShape s) override {
        lastCursor = s;
        ++cursorCalls;
    }
    void setImeCursorRect(RectF logicalRect) override {
        ++imeCalls;
        lastIme = logicalRect;
    }
    void show() override {}
    void hide() override {}
    void close() override {}
    bool isClosed() const noexcept override { return false; }
    void requestFrame() override {}
    void activate(std::string_view) override {}
    void requestActivationToken(std::string_view, std::function<void(std::string)>) override {}
    void setClipboardText(std::string_view) override {}
    std::string clipboardText() const override { return {}; }
    void setEventCallback(EventCallback) override {}
    void injectEvent(const window::InputEvent&) override {}
    bool commitSoftwarePixels(std::span<const std::uint8_t>, std::uint32_t, std::uint32_t) override {
        return false;
    }
};

float runTweenSteps(Easing easing, int stepMs, int totalMs) {
    HeadlessEventLoop loop;
    Animator anim(loop);
    float last = -1.f;
    int doneCount = 0;
    anim.tween(1, 0.f, 100.f, 200, easing, [&](float v) { last = v; }, [&] { ++doneCount; });
    check(loop.activeTimerCount() == 1);
    for (int elapsed = 0; elapsed < totalMs; elapsed += stepMs) {
        loop.advance(Clock::Time(stepMs));
        loop.run();
    }
    check(doneCount == 1);
    check(!anim.hasActive());
    check(anim.activeCount() == 0);
    check(loop.activeTimerCount() == 0);
    return last;
}

float runSpringSteps(int stepMs) {
    HeadlessEventLoop loop;
    Animator anim(loop);
    float last = -1.f;
    int doneCount = 0;
    anim.spring(1, 0.f, 100.f, [&](float v) { last = v; }, [&] { ++doneCount; });
    check(loop.activeTimerCount() == 1);
    for (int elapsed = 0; elapsed < 2200; elapsed += stepMs) {
        loop.advance(Clock::Time(stepMs));
        loop.run();
    }
    check(doneCount == 1);
    check(!anim.hasActive());
    check(loop.activeTimerCount() == 0);
    return last;
}

void animatorStepInvariance(gfx::FontFace) {
    float s1 = runTweenSteps(Easing::Smoothstep, 1, 240);
    float s16 = runTweenSteps(Easing::Smoothstep, 16, 240);
    float s100 = runTweenSteps(Easing::Smoothstep, 100, 300);
    check(s1 == 100.f);
    check(s16 == 100.f);
    check(s100 == 100.f);

    float c1 = runTweenSteps(Easing::CubicOut, 1, 240);
    float c16 = runTweenSteps(Easing::CubicOut, 16, 240);
    float c100 = runTweenSteps(Easing::CubicOut, 100, 300);
    check(c1 == 100.f);
    check(c16 == 100.f);
    check(c100 == 100.f);

    HeadlessEventLoop loopA, loopB;
    Animator a(loopA), b(loopB);
    float midA = 0.f, midB = 0.f;
    a.tween(7, 0.f, 100.f, 192, Easing::CubicOut, [&](float v) { midA = v; });
    b.tween(7, 0.f, 100.f, 192, Easing::CubicOut, [&](float v) { midB = v; });
    for (int i = 0; i < 96; ++i) {
        loopA.advance(Clock::Time(1));
        loopA.run();
    }
    loopB.advance(Clock::Time(96));
    loopB.run();
    check(std::abs(midA - 87.5f) < 0.01f);
    check(std::abs(midB - 87.5f) < 0.01f);
    a.cancelAll();
    b.cancelAll();
    check(loopA.activeTimerCount() == 0);
    check(loopB.activeTimerCount() == 0);

    check(runSpringSteps(1) == 100.f);
    check(runSpringSteps(16) == 100.f);
    check(runSpringSteps(100) == 100.f);
}

void animatorSpringAndLifecycle(gfx::FontFace) {
    HeadlessEventLoop loop;
    Animator anim(loop);
    float pos = 0.f;
    int firstDone = 0, secondDone = 0;
    anim.spring(10, 0.f, 100.f, [&](float v) { pos = v; }, [&] { ++firstDone; });
    loop.advance(Clock::Time(48));
    loop.run();
    float midPos = pos;
    check(midPos > 20.f);
    check(midPos < 95.f);
    check(firstDone == 0);

    anim.spring(10, -999.f, 20.f, [&](float v) { pos = v; }, [&] { ++secondDone; });
    loop.advance(Clock::Time(16));
    loop.run();
    check(pos > 0.f);
    check(pos < 120.f);
    for (int i = 0; i < 150 && anim.hasActive(); ++i) {
        loop.advance(Clock::Time(16));
        loop.run();
    }
    check(pos == 20.f);
    check(firstDone == 0);
    check(secondDone == 1);
    check(loop.activeTimerCount() == 0);

    anim.reducedMotion = true;
    float snapped = 0.f;
    int snapDone = 0;
    anim.tween(20, 5.f, 75.f, 300, Easing::Smoothstep, [&](float v) { snapped = v; }, [&] { ++snapDone; });
    check(snapped == 75.f);
    check(snapDone == 1);
    check(!anim.hasActive());
    check(loop.activeTimerCount() == 0);
    anim.spring(21, 75.f, 12.f, [&](float v) { snapped = v; }, [&] { ++snapDone; });
    check(snapped == 12.f);
    check(snapDone == 2);
    check(loop.activeTimerCount() == 0);

    anim.reducedMotion = false;
    auto target = std::make_unique<Widget>();
    int updates = 0;
    anim.tween(WeakRef<Widget>(*target), 30, 0.f, 50.f, 200, Easing::Smoothstep,
               [&](float) { ++updates; });
    loop.advance(Clock::Time(16));
    loop.run();
    check(updates == 1);
    target.reset();
    loop.advance(Clock::Time(16));
    loop.run();
    check(updates == 1);
    check(!anim.hasActive());
    check(loop.activeTimerCount() == 0);
}

void scrollHorizontalAndKeys(gfx::FontFace face) {
    Scene s(face);
    auto& area = s.root.emplace<ScrollArea>();
    area.horizontalPolicy = ScrollArea::ScrollPolicy::Auto;
    area.verticalPolicy = ScrollArea::ScrollPolicy::Auto;
    auto& content = area.emplace<Widget>();
    content.preferred = {600, 400};
    s.frame(240, 140);
    check(area.maximumX() > 0.f);
    check(area.maximum() > 0.f);
    check(area.canConsumeScroll(10.f, 0.f));
    check(!area.canConsumeScroll(-10.f, 0.f));
    check(area.canConsumeScroll(0.f, 10.f));
    check(!area.canConsumeScroll(0.f, -10.f));

    check(s.send(ScrollEvent{20, 20, 40, 0}));
    check(area.offsetX() == 40.f);
    check(area.canConsumeScroll(-10.f, 0.f));

    check(s.send(ScrollEvent{20, 20, 0, 30, window::ModShift}));
    check(area.offsetX() == 70.f);
    check(area.offset() == 0.f);

    auto thumbX = area.handleX();
    check(!thumbX.empty());
    s.send(PointerButtonEvent{thumbX.x + 2, thumbX.y + 2, MouseButton::Left, true});
    s.send(PointerMoveEvent{thumbX.x + 80, thumbX.y + 2});
    s.send(PointerButtonEvent{thumbX.x + 80, thumbX.y + 2, MouseButton::Left, false});
    check(area.offsetX() > 70.f);

    check(area.scrollToX(area.maximumX()));
    check(!area.canConsumeScroll(10.f, 0.f));
    check(area.canConsumeScroll(-10.f, 0.f));

    area.states.focusable = true;
    s.c.focus(&area);
    s.key(Key::PageDown);
    check(area.offset() > 0.f);
    float afterPageDown = area.offset();
    s.key(Key::PageUp);
    check(area.offset() < afterPageDown);
    s.key(Key::End);
    check(area.offset() == area.maximum());
    s.key(Key::Home);
    check(area.offset() == 0.f);
}

void virtualListRangeAndOverlay(gfx::FontFace face) {
    Scene s(face);
    auto& list = s.root.emplace<VirtualList>(rows());
    list.listStride = 40;
    list.overlayScrollbar = true;
    s.frame(300, 120);
    check(list.itemBounds(0).width == 300.f);
    auto range0 = list.visibleRange();
    check(range0.first == 0);
    check(range0.second == 3);
    check(list.scrollTo(60));
    auto range1 = list.visibleRange();
    check(range1.first == 1);
    check(range1.second == 5);
    list.overlayScrollbar = false;
    s.frame(300, 120);
    check(list.itemBounds(0).width == 290.f);
    list.setMode(VirtualList::Mode::Cards);
    list.scrollTo(0);
    s.frame(440, 220);
    auto cardRange = list.visibleRange();
    check(cardRange.first == 0);
    check(cardRange.second == 6);
}

float findCaretX(const gfx::DrawList& list, Color caretColor) {
    auto expected = UiContext::rgba(caretColor).premultiply().pack();
    for (const auto& p : list.prims()) {
        if (p.kind == uint8_t(gfx::PrimKind::RoundedRect) && p.fill_rgba == expected &&
            std::abs((p.x1 - p.x0) - 1.f) < 0.01f)
            return p.x0;
    }
    return -1.f;
}

void previewCaret(gfx::FontFace face) {
    ImeSpyWindow spy;
    Scene s(face);
    s.c.window = &spy;
    auto& edit = s.root.emplace<TextEdit>("abc first\nsecond end");
    edit.wordWrap = true;
    s.frame(120, 72, 1.5f);
    s.c.focus(&edit);
    edit.select(16, 4);
    const auto before = spy.lastIme;
    check(s.send(window::ImePreeditEvent{"wide words\nmore", 0, 15}));
    const auto preview = spy.lastIme;
    check(preview.y != before.y);
    s.key(Key::Escape);
    check(spy.lastIme.x == before.x && spy.lastIme.y == before.y);
    check(s.send(window::ImePreeditEvent{"wide words\nmore", 0, 15}));
    check(s.send(window::TextInputEvent{"wide words\nmore"}));
    check(spy.lastIme.x == preview.x && spy.lastIme.y == preview.y);
}

void editRedoKerningAndIme(gfx::FontFace face) {
    previewCaret(face);
    ImeSpyWindow spy;
    Scene s(face);
    s.c.window = &spy;
    auto& line = s.root.emplace<LineEdit>("AV");
    s.frame(240, 36);
    s.c.focus(&line);
    check(spy.imeCalls > 0);
    line.select(1, 1);
    spy.imeCalls = 0;
    s.frame(240, 36);
    check(spy.imeCalls == 0);

    auto run = gfx::TextLayout::shape("AV", face, 14, 1.0);
    check(run.carets.size() == 3);
    float expectedRelX = float(run.carets[1].x_26_6 / 64.0);
    float paintedCaretX = findCaretX(s.list, s.c.theme.text);
    check(std::abs(paintedCaretX - (line.bounds.x + 8.f + expectedRelX)) < 0.05f);
    line.select(0, 0);
    s.click(line.bounds.x + 8.f + expectedRelX, line.bounds.y + 16.f);
    check(line.cursor() == 1);

    line.insert("X");
    check(line.text() == "AXV");
    s.key(Key::Z, window::ModCtrl);
    check(line.text() == "AV");
    s.key(Key::Z, window::ModCtrl | window::ModShift);
    check(line.text() == "AXV");
}

void editWordsClicksAndPages(gfx::FontFace face) {
    Scene s(face);
    auto& line = s.root.emplace<LineEdit>("one two three");
    s.frame(300, 36);
    s.c.focus(&line);
    s.key(Key::Left, window::ModCtrl);
    check(line.cursor() == 8);
    s.key(Key::Left, window::ModCtrl);
    check(line.cursor() == 4);
    s.key(Key::Right, window::ModCtrl | window::ModShift);
    check(line.selectedText() == "two");
    s.key(Key::Right, window::ModCtrl);
    check(line.cursor() == 13);
    s.key(Key::Backspace, window::ModCtrl);
    check(line.text() == "one two ");
    s.key(Key::Home);
    s.key(Key::Delete, window::ModCtrl);
    check(line.text() == " two ");

    Scene ms(face);
    std::string doc;
    for (int i = 0; i < 16; ++i) {
        if (i) doc += '\n';
        doc += "word" + std::to_string(i) + " tail";
    }
    auto& area = ms.root.emplace<TextEdit>(doc);
    ms.frame(260, 96);
    ms.c.focus(&area);
    check(area.canConsumeScroll(0.f, 10.f));
    check(!area.canConsumeScroll(0.f, -10.f));
    ms.send(ScrollEvent{20, 20, 0, 1000});
    check(!area.canConsumeScroll(0.f, 10.f));
    check(area.canConsumeScroll(0.f, -10.f));

    ms.key(Key::Home, window::ModCtrl);
    check(area.cursor() == 0);
    ms.key(Key::PageDown);
    check(area.cursor() > 0);
    size_t mid = area.cursor();
    ms.key(Key::PageUp);
    check(area.cursor() < mid);
    ms.key(Key::End, window::ModCtrl);
    check(area.cursor() == doc.size());

    ms.key(Key::Home, window::ModCtrl);
    ms.frame(260, 96);
    ms.send(PointerButtonEvent{16, 16, MouseButton::Left, true, window::ModNone, 2});
    ms.send(PointerButtonEvent{16, 16, MouseButton::Left, false, window::ModNone, 2});
    check(area.selectedText() == "word0");
    ms.send(PointerButtonEvent{16, 16, MouseButton::Left, true, window::ModNone, 3});
    ms.send(PointerButtonEvent{16, 16, MouseButton::Left, false, window::ModNone, 3});
    check(area.selectedText() == "word0 tail");
}

void editCoalesceReadOnlyPassword(gfx::FontFace face) {
    HeadlessEventLoop loop;
    UiContext c(face, themeTokens(), &loop);
    OverlayStack root;
    gfx::DrawList list;
    auto& line = root.emplace<LineEdit>();
    c.RenderFrame(root, list, 240, 36);
    c.focus(&line);
    c.dispatch(root, window::TextInputEvent{"a"});
    loop.advance(Clock::Time(200));
    c.dispatch(root, window::TextInputEvent{"b"});
    loop.advance(Clock::Time(200));
    c.dispatch(root, window::TextInputEvent{"c"});
    loop.advance(Clock::Time(600));
    c.dispatch(root, window::TextInputEvent{"d"});
    check(line.text() == "abcd");
    KeyEvent undoKey{Key::Z, 0, true, false, window::ModCtrl, {}};
    KeyEvent redoKey{Key::Z, 0, true, false, window::ModCtrl | window::ModShift, {}};
    c.dispatch(root, undoKey);
    check(line.text() == "abc");
    c.dispatch(root, undoKey);
    check(line.text().empty());
    c.dispatch(root, redoKey);
    check(line.text() == "abc");
    c.dispatch(root, redoKey);
    check(line.text() == "abcd");

    line.clearable = true;
    line.readOnly = true;
    c.copy("paste-blocked");
    c.dispatch(root, window::TextInputEvent{"X"});
    c.dispatch(root, KeyEvent{Key::Backspace, 0, true, false, 0, {}});
    c.dispatch(root, KeyEvent{Key::V, 0, true, false, window::ModCtrl, {}});
    c.dispatch(root, KeyEvent{Key::X, 0, true, false, window::ModCtrl, {}});
    c.dispatch(root, undoKey);
    check(line.text() == "abcd");
    c.dispatch(root, KeyEvent{Key::A, 0, true, false, window::ModCtrl, {}});
    c.dispatch(root, KeyEvent{Key::C, 0, true, false, window::ModCtrl, {}});
    check(c.paste() == "abcd");

    line.readOnly = false;
    line.passwordMode = true;
    line.setText("Secret");
    c.copy("unchanged");
    c.dispatch(root, KeyEvent{Key::A, 0, true, false, window::ModCtrl, {}});
    c.dispatch(root, KeyEvent{Key::C, 0, true, false, window::ModCtrl, {}});
    c.dispatch(root, KeyEvent{Key::X, 0, true, false, window::ModCtrl, {}});
    check(c.paste() == "unchanged");
    check(line.text() == "Secret");
    c.RenderFrame(root, list, 240, 36);
    std::string_view mask = face.glyphId(0x2022) ? "\xe2\x80\xa2" : "*";
    std::string masked;
    for (int i = 0; i < 6; ++i) masked.append(mask);
    auto run = gfx::TextLayout::shape(masked, face, 14, 1.0);
    float x2 = float(run.carets[2].x_26_6 / 64.0);
    c.dispatch(root, PointerButtonEvent{line.bounds.x + 8.f + x2, line.bounds.y + 16.f,
                                        MouseButton::Left, true});
    c.dispatch(root, PointerButtonEvent{line.bounds.x + 8.f + x2, line.bounds.y + 16.f,
                                        MouseButton::Left, false});
    check(line.cursor() == 2);
}

using FontBytes = std::vector<uint8_t>;
using FontTable = std::pair<std::string_view, FontBytes>;

void putU16(FontBytes& out, uint16_t v) {
    out.push_back(uint8_t(v >> 8));
    out.push_back(uint8_t(v));
}

void putU32(FontBytes& out, uint32_t v) {
    putU16(out, uint16_t(v >> 16));
    putU16(out, uint16_t(v & 0xffff));
}

void setU16(FontBytes& out, size_t at, uint16_t v) {
    out[at] = uint8_t(v >> 8);
    out[at + 1] = uint8_t(v);
}

void setU32(FontBytes& out, size_t at, uint32_t v) {
    setU16(out, at, uint16_t(v >> 16));
    setU16(out, at + 2, uint16_t(v & 0xffff));
}

FontBytes packSfnt(std::span<const FontTable> tables) {
    FontBytes out(12 + tables.size() * 16, 0);
    setU32(out, 0, 0x00010000u);
    setU16(out, 4, uint16_t(tables.size()));
    for (size_t i = 0; i < tables.size(); ++i) {
        size_t rec = 12 + i * 16;
        std::copy(tables[i].first.begin(), tables[i].first.end(), out.begin() + rec);
        setU32(out, rec + 8, uint32_t(out.size()));
        setU32(out, rec + 12, uint32_t(tables[i].second.size()));
        out.insert(out.end(), tables[i].second.begin(), tables[i].second.end());
        while (out.size() % 4) out.push_back(0);
    }
    return out;
}

FontBytes makeCmap12(std::span<const char32_t> codepoints) {
    FontBytes out;
    for (uint16_t w : {uint16_t(0), uint16_t(1), uint16_t(3), uint16_t(10)}) putU16(out, w);
    putU32(out, 12);
    putU16(out, 12);
    putU16(out, 0);
    putU32(out, uint32_t(16 + codepoints.size() * 12));
    putU32(out, 0);
    putU32(out, uint32_t(codepoints.size()));
    for (char32_t cp : codepoints) {
        putU32(out, uint32_t(cp));
        putU32(out, uint32_t(cp));
        putU32(out, 1);
    }
    return out;
}

FontBytes makeNameTable(std::span<const std::pair<uint16_t, std::string_view>> entries) {
    FontBytes out;
    putU16(out, 0);
    putU16(out, uint16_t(entries.size()));
    putU16(out, uint16_t(6 + entries.size() * 12));
    FontBytes strings;
    for (auto [id, text] : entries) {
        uint16_t offset = uint16_t(strings.size());
        uint16_t length = uint16_t(text.size() * 2);
        for (uint16_t w : {uint16_t(3), uint16_t(1), uint16_t(0x0409), id, length, offset}) putU16(out, w);
        for (char ch : text) putU16(strings, uint8_t(ch));
    }
    out.insert(out.end(), strings.begin(), strings.end());
    return out;
}

struct SynthSpec {
    std::vector<char32_t> codepoints;
    uint16_t weight{400};
    bool italic{};
    bool useTypoMetrics{};
    int16_t typoAsc{900};
    int16_t typoDesc{-250};
    int16_t typoGap{50};
    uint16_t advance{1000};
    std::vector<std::pair<uint16_t, std::string_view>> names{};
};

struct MappedGlyph {
    char32_t cp{};
    uint16_t glyphId{};
};

struct KernPairSpec {
    uint16_t left{};
    uint16_t right{};
    int16_t value{};
};

FontBytes makeMappedCmap12(std::span<const MappedGlyph> entries) {
    FontBytes out;
    for (uint16_t w : {uint16_t(0), uint16_t(1), uint16_t(3), uint16_t(10)}) putU16(out, w);
    putU32(out, 12);
    putU16(out, 12);
    putU16(out, 0);
    putU32(out, uint32_t(16 + entries.size() * 12));
    putU32(out, 0);
    putU32(out, uint32_t(entries.size()));
    for (const auto& e : entries) {
        putU32(out, uint32_t(e.cp));
        putU32(out, uint32_t(e.cp));
        putU32(out, e.glyphId);
    }
    return out;
}

FontBytes makeKernPair(KernPairSpec spec) {
    FontBytes out;
    for (uint16_t w : {uint16_t(0), uint16_t(1), uint16_t(0), uint16_t(20), uint16_t(1),
                       uint16_t(1), uint16_t(6), uint16_t(0), uint16_t(0),
                       spec.left, spec.right, static_cast<uint16_t>(spec.value)})
        putU16(out, w);
    return out;
}

FontBytes makeSimpleGlyf() {
    FontBytes glyf;
    for (int w : {1, 0, 0, 500, 500, 3, 0}) putU16(glyf, uint16_t(w));
    glyf.insert(glyf.end(), {0x31, 0x21, 0x11, 0x21});
    for (int w : {500, -500, 500}) putU16(glyf, uint16_t(w));
    return glyf;
}

FontBytes makeOs2Table(const SynthSpec& spec) {
    FontBytes os2(74, 0);
    setU16(os2, 0, 4);
    setU16(os2, 4, spec.weight);
    uint16_t sel = (spec.italic ? 1u : 0u) | (spec.useTypoMetrics ? 0x0080u : 0u);
    setU16(os2, 62, sel);
    setU16(os2, 68, uint16_t(spec.typoAsc));
    setU16(os2, 70, uint16_t(spec.typoDesc));
    setU16(os2, 72, uint16_t(spec.typoGap));
    return os2;
}

gfx::FontFace makeSynthFace(const SynthSpec& spec) {
    FontBytes head(54, 0), hhea(36, 0), maxp, hmtx, loca;
    setU32(head, 12, 0x5f0f3cf5u);
    setU16(head, 18, 1000);
    setU16(head, 44, spec.italic ? 2 : 0);
    setU16(hhea, 4, 800);
    setU16(hhea, 6, uint16_t(-200));
    setU16(hhea, 34, 2);
    putU32(maxp, 0x00010000u);
    putU16(maxp, 2);
    for (uint16_t w : {uint16_t(600), uint16_t(0), spec.advance, uint16_t(0)}) putU16(hmtx, w);
    auto glyf = makeSimpleGlyf();
    for (uint16_t w : {uint16_t(0), uint16_t(0), uint16_t(glyf.size() / 2)}) putU16(loca, w);
    std::vector<FontTable> tables{
        {"head", head}, {"hhea", hhea}, {"maxp", maxp}, {"hmtx", hmtx},
        {"cmap", makeCmap12(spec.codepoints)}, {"loca", loca}, {"glyf", glyf}, {"OS/2", makeOs2Table(spec)},
    };
    if (!spec.names.empty()) tables.emplace_back("name", makeNameTable(spec.names));
    auto loaded = gfx::FontFace::load(packSfnt(tables));
    check(loaded.has_value());
    return std::move(*loaded);
}

gfx::FontFace makeMappedSynthFace(std::span<const MappedGlyph> entries, uint16_t glyphCount,
                                  uint16_t advance = 1000,
                                  std::optional<KernPairSpec> kern = std::nullopt) {
    FontBytes head(54, 0), hhea(36, 0), maxp, hmtx, loca, glyf;
    setU32(head, 12, 0x5f0f3cf5u);
    setU16(head, 18, 1000);
    setU16(hhea, 4, 800);
    setU16(hhea, 6, uint16_t(-200));
    setU16(hhea, 34, 2);
    putU32(maxp, 0x00010000u);
    putU16(maxp, glyphCount);
    for (uint16_t w : {uint16_t(600), uint16_t(0), advance, uint16_t(0)}) putU16(hmtx, w);
    for (uint16_t i = 2; i < glyphCount; ++i) putU16(hmtx, 0);
    auto rect = makeSimpleGlyf();
    uint16_t half = static_cast<uint16_t>(rect.size() / 2);
    uint16_t pos = 0;
    for (uint16_t i = 0; i < glyphCount; ++i) {
        putU16(loca, pos);
        if (i == 0) continue;
        bool mapped = std::any_of(entries.begin(), entries.end(),
                                  [i](const MappedGlyph& e) { return e.glyphId == i; });
        if (mapped) {
            glyf.insert(glyf.end(), rect.begin(), rect.end());
            pos = static_cast<uint16_t>(pos + half);
        }
    }
    putU16(loca, pos);
    std::vector<FontTable> tables{
        {"head", head}, {"hhea", hhea}, {"maxp", maxp}, {"hmtx", hmtx},
        {"cmap", makeMappedCmap12(entries)}, {"loca", loca}, {"glyf", glyf},
    };
    if (kern) tables.emplace_back("kern", makeKernPair(*kern));
    auto loaded = gfx::FontFace::load(packSfnt(tables));
    check(loaded.has_value());
    return std::move(*loaded);
}

void richTextFragmentWidths(gfx::FontFace face) {
    Scene s(face);
    TextSpan span;
    span.text = "one two";
    span.code = true;
    auto& rich = s.root.emplace<RichText>(std::vector<TextSpan>{span});
    const float padded = s.c.width(span.text, rich.fontSize) + 8.f;
    s.frame(std::ceil(padded), 120);
    check(rich.lineCount() == 1 && rich.spanBounds(0).width == padded);
    s.frame(std::floor(padded) - 1.f, 120);
    check(rich.lineCount() == 2);

    span.text = "a b";
    span.code = false;
    span.onClick = [] {};
    rich.setSpans({span});
    s.frame(24, 120);
    check(rich.lineCount() == 1 && rich.spanBounds(0).width == 24.f);

    span.text = "one\n\n";
    TextSpan tail;
    tail.text = "two";
    rich.setSpans({span, tail});
    s.frame(180, 120);
    check(rich.lineCount() == 3);
    const float y = rich.spanBounds(1).y;
    rich.lineSpacing += 6;
    rich.arrange(rich.bounds);
    check(rich.spanBounds(1).y == y + 12.f);
    rich.setSpans({});
    check(rich.lineCount() == 0 && rich.spanBounds(0).empty());
}

void richTextCodeFont(gfx::FontFace primary) {
    Scene s(primary);
    TextSpan plain;
    plain.text = "iiii";
    auto code = plain;
    code.code = true;
    auto& rich = s.root.emplace<RichText>(std::vector<TextSpan>{code, plain});
    rich.fontSize = 20;
    s.frame();
    const float plainWidth = rich.spanBounds(1).width;
    const float codePadding = rich.spanBounds(0).width - plainWidth;
    check(codePadding > 0.f);

    auto mono = makeSynthFace({{U'i'}});
    s.c.setMonospaceFont(mono);
    s.frame();
    const float monoWidth = float(gfx::TextLayout::shape(code.text, mono, rich.fontSize).width());
    check(monoWidth != plainWidth && rich.spanBounds(1).width == plainWidth);
    check(rich.spanBounds(0).width == monoWidth + codePadding);
    const auto prims = s.list.prims();
    const auto glyph = std::find_if(prims.begin(), prims.end(), [](const auto& p) {
        return p.kind == std::uint8_t(gfx::PrimKind::GlyphMask);
    });
    check(glyph != prims.end());
    check(glyph->x1 - glyph->x0 == mono.rasterize(mono.glyphId(U'i'), rich.fontSize).width);
}

void fontCollectionAndMetadata(gfx::FontFace primary) {
    check(primary.glyphId(0x4E00) == 0);
    auto metaFace = makeSynthFace({
        {0x4E00, 0x4E01, 0x4E02}, 400, false, true, 920, -240, 80, 1000,
        {{uint16_t{1}, "Legacy Family"}, {uint16_t{2}, "Regular"},
         {uint16_t{16}, "Typo Family"}, {uint16_t{17}, "Light"}},
    });
    check(metaFace.names().family == "Typo Family");
    check(metaFace.names().subfamily == "Light");
    check(metaFace.metrics().ascent == 920);
    check(metaFace.metrics().descent == -240);
    check(metaFace.metrics().line_gap == 80);

    auto boldFace = makeSynthFace({{U'A', U'B'}, 700, false});
    auto italicFace = makeSynthFace({{U'A', U'B'}, 400, true});
    gfx::FontCollection col(primary);
    auto idCjk = col.addFace(metaFace);
    auto idBold = col.addFace(boldFace);
    auto idItalic = col.addFace(italicFace);
    check(idCjk == 1 && idBold == 2 && idItalic == 3 && col.faceCount() == 4);
    check(col.hasGlyph(0x4E00) && !col.hasGlyph(0x4E99));
    check(col.resolve(U'A', 400, false) == 0);
    check(col.resolve(U'A', 650, false) == idBold);
    check(col.resolve(U'A', 700, true) == idItalic);
    check(col.resolve(0x4E00, 400, false) == idCjk);
    check(col.face(999).names().family == primary.names().family);

    auto run = gfx::TextLayout::shape("A\xe4\xb8\x80" "B", col, 16, 1.0);
    check(run.glyphs.size() == 3);
    check(run.glyphs[0].face_id == 0 && run.glyphs[1].face_id == idCjk && run.glyphs[2].face_id == 0);
    check(run.glyphs[1].glyph_id != 0);

    Scene s(primary);
    s.c.addFallbackFont(metaFace);
    auto& label = s.root.emplace<Label>("Hello \xe4\xb8\x80\xe4\xb8\x81!");
    s.frame(320, 60);
    check(s.c.glyphs.missingGlyphs == 0);
    check(!label.textTruncated);
}

size_t linearHitTest(const gfx::ShapedRun& run, double x) {
    if (run.carets.empty()) return 0;
    size_t bestByte = run.carets.front().byte;
    double bestDist = std::abs(x - run.carets.front().x_26_6 / 64.0);
    for (const auto& c : run.carets) {
        double d = std::abs(x - c.x_26_6 / 64.0);
        if (d <= bestDist) {
            bestByte = c.byte;
            bestDist = d;
        }
    }
    return bestByte;
}

void hitTestBinarySearch(gfx::FontFace face) {
    auto shortRun = gfx::TextLayout::shape("AVe\xcc\x81x", face, 16, 1.0);
    check(shortRun.hitTest(-50.0) == 0);
    check(shortRun.hitTest(shortRun.width() + 50.0) == 6);
    check(shortRun.hitTest(std::numeric_limits<double>::infinity()) == 6);
    check(shortRun.hitTest(-std::numeric_limits<double>::infinity()) == 0);
    check(shortRun.hitTest(std::numeric_limits<double>::quiet_NaN()) == 0);
    for (size_t i = 0; i + 1 < shortRun.carets.size(); ++i) {
        double a = shortRun.carets[i].x_26_6 / 64.0;
        double b = shortRun.carets[i + 1].x_26_6 / 64.0;
        double mid = (a + b) * 0.5;
        check(shortRun.hitTest(a) == linearHitTest(shortRun, a));
        check(shortRun.hitTest(mid) == linearHitTest(shortRun, mid));
        check(shortRun.hitTest(mid - 0.01) == linearHitTest(shortRun, mid - 0.01));
    }

    std::string longText;
    for (int i = 0; i < 40; ++i) longText += "The quick brown fox ";
    auto longRun = gfx::TextLayout::shape(longText, face, 14, 1.0);
    for (double x = -5.0; x <= longRun.width() + 5.0; x += 7.3) {
        check(longRun.hitTest(x) == linearHitTest(longRun, x));
    }

    check(shortRun.monotonic_carets);
    gfx::ShapedRun nonMono{{}, {{0, 0}, {1, 640}, {2, 320}, {3, 960}}, 960};
    check(!nonMono.monotonic_carets);
    check(nonMono.hitTest(10.0) == 1);
    check(nonMono.hitTest(5.0) == 2);
    check(nonMono.hitTest(0.0) == 0);
    check(nonMono.hitTest(15.0) == 3);
}

void paragraphWrapAndHitTest(gfx::FontFace face) {
    auto multiWord = gfx::TextLayout::wrap("alpha beta gamma delta", face, 14, 80.0, 1.0);
    check(multiWord.lines.size() >= 2);
    for (const auto& line : multiWord.lines) check(line.run.width() <= 80.5);

    auto hardBreak = gfx::TextLayout::wrap("first\nsecond\r\nthird", face, 14, 500.0, 1.0);
    check(hardBreak.lines.size() == 3);
    check(hardBreak.lines[0].beginByte == 0 && hardBreak.lines[0].endByte == 5);
    check(hardBreak.lines[1].beginByte == 6 && hardBreak.lines[1].endByte == 12);
    check(hardBreak.lines[2].beginByte == 14 && hardBreak.lines[2].endByte == 19);
    check(hardBreak.hitTest(0.0, 2.0) == 0);
    check(hardBreak.hitTest(0.0, hardBreak.lineHeight + 2.0) == 6);
    check(hardBreak.hitTest(500.0, hardBreak.lineHeight * 2.0 + 2.0) == 19);

    auto autoW = gfx::TextLayout::measure("auto-", face, 14, 1.0).width;
    auto hyphenWrap = gfx::TextLayout::wrap("auto-run", face, 14, autoW + 2.0, 1.0);
    check(hyphenWrap.lines.size() == 2);
    check(hyphenWrap.lines[0].endByte == 5 && hyphenWrap.lines[1].beginByte == 5);

    auto softFit = gfx::TextLayout::wrap("auto\xc2\xad" "run", face, 14, 300.0, 1.0);
    check(softFit.lines.size() == 1);
    auto softWrap = gfx::TextLayout::wrap("auto\xc2\xad" "run", face, 14, autoW + 2.0, 1.0);
    check(softWrap.lines.size() == 2);
    check(softWrap.lines[0].run.glyphs.back().glyph_id == face.glyphId(U'-'));

    auto cjkFace = makeSynthFace({{0x4E00, 0x4E01, 0x4E02, 0x4E03}, 400, false, false, 900, -250, 50, 1000, {}});
    gfx::FontCollection col(face);
    col.addFace(cjkFace);
    auto cjkWrap = gfx::TextLayout::wrap("\xe4\xb8\x80\xe4\xb8\x81\xe4\xb8\x82\xe4\xb8\x83", col, 14, 30.0, 1.0);
    check(cjkWrap.lines.size() == 2);
    check(cjkWrap.lines[0].endByte == 6 && cjkWrap.lines[1].beginByte == 6);

    auto emergency = gfx::TextLayout::wrap("supercalifragilistic", face, 14, 35.0, 1.0);
    check(emergency.lines.size() >= 3);
    check(emergency.lines.back().endByte == 20);
}

void labelWordWrapRender(gfx::FontFace face) {
    Scene s(face);
    auto cjkFace = makeSynthFace({{0x4E00, 0x4E01}, 400, false, false, 900, -250, 50, 1000, {}});
    s.c.addFallbackFont(cjkFace);
    auto& col = s.root.emplace<FlexBox>(Direction::Column, 6.f, 8.f);
    auto& single = col.emplace<Label>("One two three four five six seven eight");
    auto& wrapped = col.emplace<Label>("One two three four five six seven eight \xe4\xb8\x80\xe4\xb8\x81");
    wrapped.wordWrap = true;
    s.frame(140, 260);
    check(!single.wordWrap);
    check(single.bounds.height <= 24.f);
    check(wrapped.bounds.height > single.bounds.height * 1.4f);
    check(!wrapped.textTruncated);
    check(s.c.glyphs.missingGlyphs == 0);

    wrapped.preferred.height = 16.f;
    s.frame(140, 260);
    check(wrapped.textTruncated);
}

void asciiHighGlyphAndCrossFaceKerning(gfx::FontFace) {
    const std::array<MappedGlyph, 2> highAscii{{{U'A', 200}, {U'V', 201}}};
    auto highFace = makeMappedSynthFace(highAscii, 205, 1000, KernPairSpec{200, 201, -150});
    check(highFace.glyphId(U'A') == 200);
    check(highFace.glyphId(U'V') == 201);
    check(highFace.kerning(200, 201) == -150);
    check(highFace.pairAdjustment(200, 201).first_advance == -150);
    check(highFace.kerning(201, 200) == 0);
    double wAV = gfx::TextLayout::measure("AV", highFace, 20, 1.0).width;
    double wSep = gfx::TextLayout::measure("A", highFace, 20, 1.0).width +
                  gfx::TextLayout::measure("V", highFace, 20, 1.0).width;
    check(wAV < wSep);

    const std::array<MappedGlyph, 3> kernMap{{{U'A', 1}, {U'B', 3}, {U'V', 2}}};
    auto kernPrimary = makeMappedSynthFace(kernMap, 4, 1000, KernPairSpec{1, 2, -300});
    const std::array<MappedGlyph, 2> fbMap{{{0x2026, 1}, {0x4E00, 2}}};
    auto fbFace = makeMappedSynthFace(fbMap, 3, 500, KernPairSpec{1, 2, -300});
    check(fbFace.kerning(1, 2) == -300);
    gfx::FontCollection col(kernPrimary);
    col.addFace(fbFace);

    auto crossRun = gfx::TextLayout::shape("A\xe4\xb8\x80", col, 20, 1.0);
    check(crossRun.glyphs.size() == 2);
    check(crossRun.glyphs[0].face_id == 0);
    check(crossRun.glyphs[1].face_id == 1);
    check(crossRun.glyphs[1].glyph_id == 2);
    check(crossRun.glyphs[0].advance_26_6 ==
          gfx::TextLayout::shape("A", kernPrimary, 20, 1.0).glyphs[0].advance_26_6);

    auto revCrossRun = gfx::TextLayout::shape("\xe2\x80\xa6V", col, 20, 1.0);
    check(revCrossRun.glyphs.size() == 2);
    check(revCrossRun.glyphs[0].face_id == 1);
    check(revCrossRun.glyphs[1].face_id == 0);
    check(revCrossRun.glyphs[0].advance_26_6 ==
          gfx::TextLayout::shape("\xe2\x80\xa6", fbFace, 20, 1.0).glyphs[0].advance_26_6);

    auto ellTight = gfx::TextLayout::ellipsize("AVB", col, 20, 27.0, 1.0);
    check(ellTight == "\xe2\x80\xa6");
    check(gfx::TextLayout::measure(ellTight, col, 20, 1.0).width <= 27.0);
    auto ellFit = gfx::TextLayout::ellipsize("AVB", col, 20, 30.0, 1.0);
    check(ellFit == "A\xe2\x80\xa6");
    check(gfx::TextLayout::measure(ellFit, col, 20, 1.0).width <= 30.0);
}

void clusterFallbackCacheAndGlyphPrims(gfx::FontFace primary) {
    const std::array<MappedGlyph, 1> baseOnly{{{U'e', 1}}};
    const std::array<MappedGlyph, 2> baseAndMark{{{U'e', 1}, {0x0301, 2}}};
    auto baseFace = makeMappedSynthFace(baseOnly, 2, 1000);
    auto markFace = makeMappedSynthFace(baseAndMark, 3, 1000);
    gfx::FontCollection markCol(baseFace);
    markCol.addFace(markFace);
    auto markRun = gfx::TextLayout::shape("e\xcc\x81", markCol, 16, 1.0);
    check(markRun.glyphs.size() == 2);
    check(markRun.glyphs[0].face_id == 1);
    check(markRun.glyphs[1].face_id == 1);

    auto cjkFace = makeSynthFace({{0x4E00, 0x4E01}, 400, false, false, 900, -250, 50, 1000, {}});
    Scene s(primary);
    s.root.emplace<Label>("\xe4\xb8\x80\xe4\xb8\x81");
    s.frame(200, 60);
    check(s.c.glyphs.missingGlyphs >= 2);
    s.c.glyphs.missingGlyphs = 0;
    s.c.addFallbackFont(cjkFace);
    s.frame(200, 60);
    check(s.c.glyphs.missingGlyphs == 0);
    size_t glyphMasks = 0;
    for (const auto& prim : s.list.prims()) {
        if (prim.kind == static_cast<uint8_t>(gfx::PrimKind::GlyphMask)) ++glyphMasks;
    }
    check(glyphMasks == 2);
}

void wrapRegressions(gfx::FontFace face) {
    auto shRaw = gfx::TextLayout::shape("\xc2\xad", face, 20, 1.0);
    check(shRaw.glyphs.size() == 1);
    check(shRaw.glyphs[0].glyph_id == face.glyphId(0x00ad));
    auto softKern = gfx::TextLayout::wrap("T\xc2\xad" "AA", face, 32, 29.0, 1.0);
    check(softKern.lines.size() >= 2);
    check(softKern.lines[0].endByte == 3);
    check(softKern.lines[0].run.glyphs.size() == 2);
    check(softKern.lines[0].run.glyphs[1].glyph_id == face.glyphId(U'-'));
    check(softKern.lines[0].run.width() <= 29.0);

    double aW = gfx::TextLayout::measure("A", face, 14, 1.0).width;
    auto trailing = gfx::TextLayout::wrap("A     ", face, 14, aW, 1.0);
    check(trailing.lines.size() == 1);
    check(trailing.width <= aW + 1e-6);
    check(trailing.lines[0].run.width() <= aW + 1e-6);

    std::string huge(20000, 'a');
    auto hugeWrap = gfx::TextLayout::wrap(huge, face, 14, 120.0, 1.0);
    check(hugeWrap.lines.size() > 100);
    check(hugeWrap.lines.front().beginByte == 0);
    check(hugeWrap.lines.back().endByte == huge.size());
    check(hugeWrap.width <= 120.5);
    for (size_t i = 1; i < hugeWrap.lines.size(); ++i) {
        check(hugeWrap.lines[i].beginByte == hugeWrap.lines[i - 1].endByte);
    }
}

void labelWrapSanitizeAndTrailing(gfx::FontFace face) {
    check(face.glyphId(0x2713) == 0);
    Scene s(face);
    auto& col = s.root.emplace<FlexBox>(Direction::Column, 4.f, 4.f);
    auto& plain = col.emplace<Label>("Done \xe2\x9c\x93");
    auto& wrapped = col.emplace<Label>("Done \xe2\x9c\x93 wrapped check");
    wrapped.wordWrap = true;
    s.frame(140, 180);
    check(!plain.textTruncated);
    check(!wrapped.textTruncated);
    check(s.c.glyphs.missingGlyphs == 0);
    auto sanitizedWrap = s.c.wrapText("\xe2\x9c\x93", 14, 100.f);
    check(sanitizedWrap.lines.size() == 1);
    check(sanitizedWrap.lines[0].run.glyphs.size() == 1);
    check(sanitizedWrap.lines[0].run.glyphs[0].glyph_id == face.glyphId(U'*'));

    Scene s2(face);
    auto& trail = s2.root.emplace<Label>("A     ");
    trail.wordWrap = true;
    float aW = std::ceil(float(gfx::TextLayout::measure("A", face, 14, 1.0).width));
    s2.frame(aW, 60);
    check(!trail.textTruncated);
    check(s2.c.glyphs.missingGlyphs == 0);
}

void wrapSoftHyphenLinear(gfx::FontFace face) {
    // bench_nuski compares scaling for these same inputs in an optimized build.
    std::string softRun;
    softRun.reserve(40001);
    for (int i = 0; i < 20000; ++i) softRun.append("\xc2\xad");
    softRun.push_back('A');
    auto wrapped = gfx::TextLayout::wrap(softRun, face, 14, 4.0, 1.0);
    check(wrapped.lines.size() == 1);
    check(wrapped.lines[0].beginByte == 0);
    check(wrapped.lines[0].endByte == softRun.size());
    check(wrapped.lines[0].run.glyphs.size() == 1);
    check(wrapped.lines[0].run.glyphs[0].glyph_id == face.glyphId(U'A'));

    softRun.push_back('B');
    auto two = gfx::TextLayout::wrap(softRun, face, 14, 4.0, 1.0);
    check(two.lines.size() == 2);
    check(two.lines[0].run.glyphs.size() == 1 && two.lines[0].run.glyphs[0].glyph_id == face.glyphId(U'A'));
    check(two.lines[1].run.glyphs.size() == 1 && two.lines[1].run.glyphs[0].glyph_id == face.glyphId(U'B'));
}

void labelWrapMaxWidthClamp(gfx::FontFace face) {
    Scene s(face);
    auto& col = s.root.emplace<FlexBox>(Direction::Column, 0.f, 0.f);
    auto& label = col.emplace<Label>("AAAAAAAAAAAA");
    label.wordWrap = true;
    label.preferred.width = 200.f;
    label.maxSize.width = 50.f;
    s.frame(200, 200);
    auto expected = s.c.wrapText("AAAAAAAAAAAA", label.fontSize, 50.f);
    check(expected.lines.size() >= 2);
    check(label.bounds.width == 50.f);
    check(label.bounds.height >= float(expected.height));
    check(!label.textTruncated);
}

void directGlyphFallbackInvalidatesCache(gfx::FontFace primary) {
    check(primary.glyphId(0x4E00) == 0);
    auto cjkFace = makeSynthFace({{0x4E00}, 400, false, false, 900, -250, 50, 1200, {}});
    Scene s(primary);
    s.root.emplace<Label>("\xe4\xb8\x80");
    auto rev0 = s.c.glyphs.fonts.revision();
    check(rev0 > 0);
    float wBefore = s.c.width("\xe4\xb8\x80", 14);
    (void)wBefore;
    s.frame(200, 60);
    check(s.c.glyphs.missingGlyphs >= 1);

    s.c.glyphs.missingGlyphs = 0;
    s.c.glyphs.addFallback(cjkFace);
    check(s.c.glyphs.fonts.revision() > rev0);
    float wAfter = s.c.width("\xe4\xb8\x80", 14);
    check(std::abs(wAfter - 16.8f) < 0.25f);
    s.frame(200, 60);
    check(s.c.glyphs.missingGlyphs == 0);
    size_t glyphMasks = 0;
    for (const auto& prim : s.list.prims()) {
        if (prim.kind == static_cast<uint8_t>(gfx::PrimKind::GlyphMask)) ++glyphMasks;
    }
    check(glyphMasks == 1);
}

void fontCollectionMutationsAndReplacement(gfx::FontFace primary) {
    check(primary.glyphId(0x4E00) == 0);
    auto cjkNarrow = makeSynthFace({{0x4E00}, 400, false, false, 900, -250, 50, 700, {}});
    auto cjkWide = makeSynthFace({{0x4E00}, 400, false, false, 900, -250, 50, 1400, {}});

    gfx::FontCollection c1(primary);
    gfx::FontCollection c2(c1);
    check(c2.revision() != c1.revision());
    gfx::FontCollection c3(std::move(c2));
    check(c3.revision() != c1.revision());
    auto revBeforeMoveAssign = c1.revision();
    c1 = std::move(c3);
    check(c1.revision() != revBeforeMoveAssign);

    Scene s(primary);
    auto rev0 = s.c.glyphs.fonts.revision();
    std::uint16_t narrowId = s.c.glyphs.fonts.addFallback(cjkNarrow);
    check(narrowId == 1);
    check(s.c.glyphs.fonts.faceCount() == 2);
    check(s.c.glyphs.fonts.revision() > rev0);

    auto& label = s.root.emplace<Label>("\xe4\xb8\x80\xe4\xb8\x80\xe4\xb8\x80");
    check(std::abs(s.c.width("\xe4\xb8\x80", 14) - 9.8f) < 0.25f);
    s.frame(24, 60);
    check(label.textTruncated);
    check(s.c.ellipsizeMisses >= 1);
    check(s.c.glyphs.missingGlyphs == 0);
    check(s.c.glyphs.rasterizations >= 1);

    auto revBeforeClear = s.c.glyphs.fonts.revision();
    s.c.glyphs.fonts.clearFallbacks();
    check(s.c.glyphs.fonts.faceCount() == 1);
    check(s.c.glyphs.fonts.revision() > revBeforeClear);
    check(!s.c.glyphs.fonts.hasGlyph(0x4E00));
    s.frame(200, 60);
    check(s.c.glyphs.missingGlyphs >= 1);

    s.c.glyphs.missingGlyphs = 0;
    auto rastBeforeWide = s.c.glyphs.rasterizations;
    std::uint16_t wideId = s.c.glyphs.fonts.addFallback(cjkWide);
    check(wideId == 1);
    check(s.c.glyphs.fonts.faceCount() == 2);
    check(std::abs(s.c.width("\xe4\xb8\x80", 14) - 19.6f) < 0.25f);
    s.frame(40, 60);
    check(s.c.glyphs.missingGlyphs == 0);
    check(s.c.glyphs.rasterizations > rastBeforeWide);
    check(label.textTruncated);
    s.frame(24, 60);
    check(label.textTruncated);

    gfx::FontCollection replacement(primary);
    replacement.addFallback(cjkNarrow);
    auto revBeforeAssign = s.c.glyphs.fonts.revision();
    auto shapeBeforeAssign = s.c.shapeMisses;
    auto ellBeforeAssign = s.c.ellipsizeMisses;
    auto rastBeforeAssign = s.c.glyphs.rasterizations;
    s.c.glyphs.fonts = replacement;
    check(s.c.glyphs.fonts.revision() > revBeforeAssign);
    check(std::abs(s.c.width("\xe4\xb8\x80", 14) - 9.8f) < 0.25f);
    check(s.c.shapeMisses > shapeBeforeAssign);
    s.frame(24, 60);
    check(s.c.ellipsizeMisses > ellBeforeAssign);
    check(s.c.glyphs.rasterizations > rastBeforeAssign);
    check(s.c.glyphs.missingGlyphs == 0);
    s.frame(35, 60);
    check(!label.textTruncated);
}

void labelWrapAvailWidthClamp(gfx::FontFace face) {
    Scene s(face);
    auto& col = s.root.emplace<FlexBox>(Direction::Column, 0.f, 0.f);
    auto& label = col.emplace<Label>("AAAAAAAAAAAA");
    label.wordWrap = true;
    label.preferred.width = 200.f;
    label.maxSize.width = 150.f;
    s.frame(50, 200);
    auto expected = s.c.wrapText("AAAAAAAAAAAA", label.fontSize, 50.f);
    check(expected.lines.size() >= 2);
    check(label.bounds.width == 50.f);
    check(label.bounds.height >= float(expected.height));
    check(!label.textTruncated);

    auto unbounded = label.measure(std::numeric_limits<float>::infinity(), 200.f);
    auto expectedUnbounded = s.c.wrapText("AAAAAAAAAAAA", label.fontSize, 150.f);
    check(unbounded.height >= float(expectedUnbounded.height));
}

void wrapMixedInvisiblePrefixEmergency(gfx::FontFace face) {
    constexpr size_t repeats = 5000;
    std::string text;
    text.reserve(repeats * 6);
    for (size_t i = 0; i < repeats; ++i) text.append("\xc2\xad\xe2\x80\x8c" "A");
    auto wrapped = gfx::TextLayout::wrap(text, face, 14, 4.0, 1.0);
    check(wrapped.lines.size() == repeats);
    check(wrapped.lines.front().beginByte == 0);
    check(wrapped.lines.back().endByte == text.size());
    const uint16_t glyphA = face.glyphId(U'A');
    size_t prevEnd = 0;
    for (const auto& line : wrapped.lines) {
        check(line.beginByte == prevEnd);
        check(line.run.glyphs.size() == 1);
        check(line.run.glyphs[0].glyph_id == glyphA);
        prevEnd = line.endByte;
    }

    auto multiInvis = gfx::TextLayout::wrap("\xc2\xad\xe2\x80\x8c\xe2\x80\x8d" "A", face, 14, 4.0, 1.0);
    check(multiInvis.lines.size() == 1);
    check(multiInvis.lines[0].run.glyphs.size() == 1);
    check(multiInvis.lines[0].run.glyphs[0].glyph_id == glyphA);

    auto cjkFace = makeSynthFace({{0x4E00}, 400, false, false, 900, -250, 50, 1000, {}});
    gfx::FontCollection col(face);
    col.addFallback(cjkFace);
    auto cjkInvis = gfx::TextLayout::wrap("\xc2\xad\xe2\x80\x8c\xe4\xb8\x80", col, 14, 4.0, 1.0);
    check(cjkInvis.lines.size() == 1);
    check(cjkInvis.lines[0].run.glyphs.size() == 1);
}

template <class T> bool sameSpanBytes(std::span<const T> a, std::span<const T> b) {
    return a.size() == b.size() && (a.empty() || std::memcmp(a.data(), b.data(), a.size_bytes()) == 0);
}

bool sameDrawListBytes(const gfx::DrawList& a, const gfx::DrawList& b) {
    return sameSpanBytes(a.prims(), b.prims()) && sameSpanBytes(a.clips(), b.clips()) &&
           sameSpanBytes(a.clipParents(), b.clipParents());
}

std::size_t countGlyphMasks(const gfx::DrawList& list) {
    std::size_t count = 0;
    for (const auto& prim : list.prims()) {
        if (prim.kind == static_cast<std::uint8_t>(gfx::PrimKind::GlyphMask)) ++count;
    }
    return count;
}

gfx::DrawList forceRebuildList(UiContext& c, FlexBox& root, float w, float h, float scale = 1.f) {
    auto& marker = root.emplace<Widget>();
    marker.visible = false;
    gfx::DrawList forced;
    c.RenderFrame(root, forced, w, h, scale);
    root.take(marker);
    return forced;
}

template <class Mutate>
void assertMutationMatchesRebuild(UiContext& c, FlexBox& root, float w, float h, float scale,
                                  Mutate&& mutate, bool expectDiff = true) {
    gfx::DrawList baseline;
    c.RenderFrame(root, baseline, w, h, scale);
    const auto hitsBefore = c.retainedHits;
    mutate();
    gfx::DrawList after;
    c.RenderFrame(root, after, w, h, scale);
    check(c.retainedHits == hitsBefore);
    auto forced = forceRebuildList(c, root, w, h, scale);
    check(sameDrawListBytes(after, forced));
    if (expectDiff) check(!sameDrawListBytes(baseline, after));
}

template <class Mutate>
void assertRetainedInvalidatedBy(UiContext& c, FlexBox& root, float w, float h, float scale,
                                 Mutate&& mutate, bool expectDiff = true) {
    gfx::DrawList baseline;
    c.RenderFrame(root, baseline, w, h, scale);
    gfx::DrawList warm;
    c.RenderFrame(root, warm, w, h, scale);
    const auto hitsAfterWarm = c.retainedHits;
    check(hitsAfterWarm >= 1);
    mutate();
    gfx::DrawList after;
    c.RenderFrame(root, after, w, h, scale);
    check(c.retainedHits == hitsAfterWarm);
    auto forced = forceRebuildList(c, root, w, h, scale);
    check(sameDrawListBytes(after, forced));
    if (expectDiff) check(!sameDrawListBytes(baseline, after));
}

struct RetainedFixture {
    UiContext c;
    FlexBox root{Direction::Column, 4.f, 4.f};
    FlexBox* row{};
    Label* label{};
    Button* button{};

    explicit RetainedFixture(gfx::FontFace face) : c(std::move(face)) {
        root.semanticId = "ret/root";
        row = &root.emplace<FlexBox>(Direction::Row, 6.f, 0.f);
        row->semanticId = "ret/row";
        row->preferred.height = 80.f;
        label = &row->emplace<Label>("Item Alpha");
        label->semanticId = "ret/lbl";
        button = &row->emplace<Button>("Action");
        button->semanticId = "ret/btn";
    }
};

void transparentGlyphWarmsAtlasBeforePin() {
    auto synth = makeSynthFace({{U'A', U'B'}, 400, false, false, 900, -250, 50, 1000, {}});
    UiContext c(synth);
    c.glyphs.atlas = gfx::SkylineAtlas(gfx::AtlasFormat::R8, 1);
    c.theme.textSecondary = Color{255, 255, 255, 0};

    FlexBox root(Direction::Column, 4.f, 4.f);
    auto& small = root.emplace<Label>("A", 16.f, false);
    small.preferred = {40.f, 32.f};
    auto& large = root.emplace<Label>("B", 2400.f, true);
    large.preferred = {2440.f, 64.f};

    gfx::DrawList transparentList;
    c.RenderFrame(root, transparentList, 2460.f, 160.f, 1.f);
    check(c.glyphs.allocationFailures == 0);
    check(c.glyphs.atlas.pageCount() == 1);
    check(c.glyphs.atlas.pageSize(0) == gfx::SkylineAtlas::maxSize);
    check(countGlyphMasks(transparentList) == 1);

    auto saved = c.glyphs.atlas;
    c.glyphs.atlas = gfx::SkylineAtlas(gfx::AtlasFormat::R8);
    gfx::DrawList scratchList;
    Painter scratchPainter(scratchList);
    for (int i = 0; i < 127; ++i) {
        const float px = 17.f + float(i) * 0.25f;
        auto run = gfx::TextLayout::shape("A", c.glyphs.fonts, px, 1.0);
        c.glyphs.draw(scratchPainter, run, 0.f, 40.f, px, themeTokens().text);
    }
    check(c.glyphs.allocationFailures == 0);

    c.glyphs.atlas = saved;
    check(c.glyphs.atlas.pinPageForRead(0, 1));
    const auto rastBeforeOpaque = c.glyphs.rasterizations;
    c.theme.textSecondary = themeTokens().textSecondary;

    gfx::DrawList opaqueList;
    c.RenderFrame(root, opaqueList, 2460.f, 160.f, 1.f);
    check(c.glyphs.allocationFailures == 0);
    check(c.glyphs.rasterizations == rastBeforeOpaque);
    check(countGlyphMasks(opaqueList) == 2);
}

void glyphAtlasFlatTableAndFallback(gfx::FontFace face) {
    auto fb1 = makeSynthFace({{0x4E00, 0x4E01, 0x4E02, 0x4E03}, 400, false, false, 900, -250, 50, 1000, {}});
    auto fb2 = makeSynthFace({{0x4E10, 0x4E11, 0x4E12, 0x4E13}, 400, false, false, 900, -250, 50, 1000, {}});
    GlyphAtlasCache cache(face);
    cache.addFallback(fb1);
    cache.addFallback(fb2);
    std::string text = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789!@#$%^&*()"
                       "\xe4\xb8\x80\xe4\xb8\x81\xe4\xb8\x82\xe4\xb8\x83"
                       "\xe4\xb8\x90\xe4\xb8\x91\xe4\xb8\x92\xe4\xb8\x93";
    auto run14 = gfx::TextLayout::shape(text, cache.fonts, 14.0, 1.0);
    auto run18 = gfx::TextLayout::shape(text, cache.fonts, 18.0, 1.0);
    gfx::DrawList first;
    Painter p1(first);
    cache.draw(p1, run14, 4.25f, 20.f, 14.f, themeTokens().text);
    cache.draw(p1, run18, 4.50f, 44.f, 18.f, themeTokens().text);
    check(cache.missingGlyphs == 0);
    check(cache.rasterizations > 130);
    auto beforeWarm = cache.rasterizations;
    gfx::DrawList second;
    Painter p2(second);
    cache.draw(p2, run14, 4.25f, 20.f, 14.f, themeTokens().text);
    cache.draw(p2, run18, 4.50f, 44.f, 18.f, themeTokens().text);
    check(cache.rasterizations == beforeWarm);
    check(sameDrawListBytes(first, second));
    transparentGlyphWarmsAtlasBeforePin();
}

void sharedAtlasRetention(gfx::FontFace face) {
    auto resources = std::make_shared<TextResources>(face);
    UiContext idle(resources), active(resources);
    Label first("A"), second("New glyphs");
    gfx::DrawList list;
    idle.RenderFrame(first, list, 240, 80);
    check(countGlyphMasks(list) == 1);
    const auto layouts = idle.layoutPasses;
    const auto semantics = idle.semanticPasses;
    const auto generation = idle.glyphs.glyphMapGeneration();
    active.RenderFrame(second, list, 240, 80, 1.5f);
    check(active.glyphs.glyphMapGeneration() > generation);
    const gfx::MaskImage mask{1, 1, {255}};
    const auto slot = active.glyphs.mask("extra", mask).value();
    check(slot.page == 0);
    check(active.sprites.get("extra", {1, 1, {0, 0, 0, 255}}).has_value());
    idle.RenderFrame(first, list, 240, 80);
    check(idle.retainedHits == 1 && idle.layoutPasses == layouts && idle.semanticPasses == semantics);
    auto& atlas = active.glyphs.atlas;
    check(atlas.pinPage(0, 17));
    const auto unused = active.glyphs.mask("other", mask).value();
    atlas.releaseFrameFence(17);
    check(unused.page == 1 && atlas.write(unused, mask.pixels));
    idle.RenderFrame(first, list, 240, 80);
    check(idle.retainedHits == 2 && idle.layoutPasses == layouts);
    check(atlas.write(slot, mask.pixels));
    idle.RenderFrame(first, list, 240, 80);
    check(idle.retainedHits == 2 && idle.layoutPasses == layouts + 1);
}

void glyphHitEviction(gfx::FontFace face) {
    GlyphAtlasCache cache(face);
    cache.atlas = gfx::SkylineAtlas(gfx::AtlasFormat::R8, 2);
    gfx::DrawList list;
    Painter painter(list);
    const auto run = gfx::TextLayout::shape("Warm", cache.fonts, 16, 1.0);
    auto draw = [&] { cache.draw(painter, run, 0, 20, 16, themeTokens().text); };
    draw();
    const auto count = cache.rasterizations;
    check(count > 0);
    const auto cold = cache.atlas.allocate(2046, 2046).value();
    check(cold.page == 1);
    draw();
    const gfx::MaskImage large{2046, 2046, std::vector<std::uint8_t>(2046 * 2046, 255)};
    check(cache.mask("full", large).value().page == cold.page);
    check(!cache.atlas.valid(cold) && cache.pageEvictions == 1);
    draw();
    check(cache.rasterizations == count);
}

void cachePageEvictions(gfx::FontFace face) {
    GlyphAtlasCache glyphs(face);
    glyphs.atlas = gfx::SkylineAtlas(gfx::AtlasFormat::R8, 2);
    auto& masks = glyphs.atlas;
    const gfx::MaskImage mask{1, 1, {255}};
    const auto a = glyphs.mask("hot", mask).value();
    check(masks.allocate(2046, 2042).has_value());
    const gfx::MaskImage tall{1, 3, {255, 255, 255}};
    const auto b = glyphs.mask("cold", tall).value();
    check(masks.allocate(2046, 2038).has_value());
    check(glyphs.mask("hot", mask).value().epoch == a.epoch);
    const gfx::MaskImage replacement{1, 7, std::vector<std::uint8_t>(7, 255)};
    check(glyphs.mask("new", replacement).value().page == b.page);
    check(glyphs.pageEvictions == 1 && masks.valid(a) && !masks.valid(b));
    check(glyphs.mask("cold", tall).value().epoch != b.epoch);
}

void spriteCacheEvictions() {
    SpriteAtlasCache sprites;
    sprites.atlas = gfx::SkylineAtlas(gfx::AtlasFormat::RGBA8, 2);
    const auto x = sprites.get("hot", {1, 1, {0, 0, 0, 255}}).value();
    check(sprites.atlas.allocate(2046, 2042).has_value());
    const auto y = sprites.get("cold", {1, 3, std::vector<std::uint8_t>(12, 255)}).value();
    check(sprites.atlas.allocate(2046, 2038).has_value());
    check(sprites.find("hot").value().epoch == x.epoch);
    check(sprites.get("new", {1, 7, std::vector<std::uint8_t>(28, 255)}).value().page == y.page);
    check(!sprites.find("cold") && sprites.atlas.valid(x));
    check(sprites.get("hot", {}).value().epoch == x.epoch);
    check(sprites.atlas.allocate(2046, 2046).value().page == y.page);
}

void cacheRotation() {
    struct Counted {
        unsigned& destroyed;
        ~Counted() { ++destroyed; }
    };
    unsigned destroyed = 0;
    using Cache = nuski::ui::detail::TwoGenCache<unsigned, std::unique_ptr<Counted>,
                                               std::hash<unsigned>, std::equal_to<unsigned>>;
    Cache cache;
    for (unsigned i = 0; i < 3 * Cache::limit; ++i) {
        const auto before = destroyed;
        cache.insert(i, std::make_unique<Counted>(destroyed));
        check(destroyed - before <= 32);
        check(cache.find(i) != nullptr);
    }
    check(destroyed >= Cache::limit && cache.find(0u) == nullptr);
}

void mixedDrawTags(gfx::FontFace face) {
    UiContext context(face);
    Widget root;
    auto& first = root.emplace<Label>("First");
    auto& second = root.emplace<Label>("Second");
    first.semanticId = second.semanticId = "same";
    gfx::DrawList list;
    auto render = [&] { context.RenderFrame(root, list, 240, 80); };
    render();
    const auto old = semanticHash(second.semanticId);
    render();
    check(context.semanticPasses == 1 && semanticHash(second.semanticId) == old);
    second.semanticId = "renamed";
    render();
    check(!context.frameSemanticId(old));
    const auto tag = semanticHash(second.semanticId);
    const auto* current = context.frameSemanticId(tag);
    check(current && current->nodeId == second.nodeId() && current->semanticId == "renamed");
    second.visible = false;
    render();
    check(!context.frameSemanticId(tag));
}

void incrementalFrameChanges(gfx::FontFace face) {
    RetainedFixture f(face);
    auto& other = f.root.emplace<FlexBox>(Direction::Row);
    other.emplace<Label>("Sibling");
    gfx::DrawList list;
    auto render = [&] { f.c.RenderFrame(f.root, list, 480, 240, 1); };
    render();
    auto old = f.c.semanticSnapshot();
    f.button->hovered = true;
    render();
    f.c.theme.text = Color{9, 20, 30, 255};
    render();
    check(f.c.layoutPasses == 1 && f.c.semanticPasses == 1);
    check(old == f.c.semanticSnapshot());
    const auto replays = f.c.retainedSubtreeHits;
    f.label->tooltip = "Details";
    render();
    check(f.c.layoutPasses == 1 && f.c.semanticPasses == 2);
    check(f.c.retainedSubtreeHits == replays + 1);
    check(f.c.semanticSnapshot()->find(f.label->nodeId())->description == "Details");
    f.label->accessibleName = "Replacement";
    render();
    check(f.c.reusedMeasurements > 0 && f.c.reusedArrangements > 0);
    check(f.c.semanticPasses == 3);
    check(old->find(f.label->nodeId())->name == "Item Alpha");
    check(f.c.semanticSnapshot()->find(f.label->nodeId())->name == "Replacement");
    auto& custom = f.root.emplace<Widget>();
    render();
    const auto hits = f.c.retainedSubtreeHits;
    const auto mixedPasses = f.c.semanticPasses;
    render();
    check(f.c.semanticPasses == mixedPasses);
    custom.value = "Changed";
    render();
    check(f.c.retainedSubtreeHits > hits);
    check(f.c.semanticSnapshot()->find(custom.nodeId())->value == "Changed");
    check(old->find(f.label->nodeId())->name == "Item Alpha");
}

void retainedWarmReplayAndFlexScratch(gfx::FontFace face) {
    RetainedFixture f(face);
    auto& elided = f.root.emplace<Label>(
        "A very long retained label that must ellipsize inside a narrow viewport box");
    elided.semanticId = "ret/elided";
    elided.allowElide = true;
    auto& hidden = f.root.emplace<Label>("Hidden");
    hidden.visible = false;
    auto& hiddenBox = f.root.emplace<FlexBox>(Direction::Column, 0.f, 0.f);
    auto& hiddenChild = hiddenBox.emplace<Label>("HiddenChild");
    auto& clipped = f.root.emplace<Label>("Clipped");
    clipped.maxSize.height = 0.f;
    gfx::DrawList primed;
    f.c.RenderFrame(f.root, primed, 180.f, 160.f, 1.f);
    check(!hiddenChild.clippedBounds.empty());
    hiddenBox.visible = false;
    gfx::DrawList first;
    f.c.RenderFrame(f.root, first, 180.f, 160.f, 1.f);
    check(f.c.retainedHits == 0);
    check(elided.textTruncated);
    check(hiddenChild.visible && !hiddenChild.clippedBounds.empty());
    check(clipped.clippedBounds.empty());
    elided.textTruncated = false;
    hidden.textTruncated = true;
    hiddenChild.textTruncated = true;
    clipped.textTruncated = true;
    const auto rev = f.c.layoutRevision;
    f.c.shapeMisses = 0;
    f.c.ellipsizeMisses = 0;
    f.c.glyphs.rasterizations = 0;
    gfx::DrawList warm;
    f.c.RenderFrame(f.root, warm, 180.f, 160.f, 1.f);
    check(f.c.retainedHits == 1);
    check(sameDrawListBytes(first, warm));
    check(elided.textTruncated);
    check(hidden.textTruncated);
    check(hiddenChild.textTruncated);
    check(clipped.textTruncated);
    check(f.c.layoutRevision == rev);
    check(f.c.shapeMisses == 0);
    check(f.c.ellipsizeMisses == 0);
    check(f.c.glyphs.rasterizations == 0);

    FlexBox detached(Direction::Column, 4.f, 2.f);
    auto& inner = detached.emplace<FlexBox>(Direction::Row, 6.f, 0.f);
    inner.wrap = true;
    auto& a = inner.emplace<Widget>();
    auto& b = inner.emplace<Widget>();
    a.preferred = {60.f, 20.f};
    b.preferred = {60.f, 20.f};
    b.flexGrow = 1.f;
    auto measured = detached.measure(90.f, 100.f);
    check(measured.width >= 64.f && measured.height >= 48.f);
    detached.arrange({0.f, 0.f, 90.f, 100.f});
    check(b.bounds.y > a.bounds.y);
}

void retainedLayoutFieldMutations(gfx::FontFace face) {
    {
        RetainedFixture f(face);
        assertMutationMatchesRebuild(f.c, f.root, 360.f, 180.f, 1.f, [&] { f.label->visible = false; });
    }
    {
        RetainedFixture f(face);
        assertMutationMatchesRebuild(f.c, f.root, 360.f, 180.f, 1.f,
                                     [&] { f.button->preferred = {180.f, 44.f}; });
    }
    {
        RetainedFixture f(face);
        assertMutationMatchesRebuild(f.c, f.root, 360.f, 180.f, 1.f,
                                     [&] { f.button->minSize = {210.f, 52.f}; });
    }
    {
        RetainedFixture f(face);
        assertMutationMatchesRebuild(f.c, f.root, 360.f, 180.f, 1.f,
                                     [&] { f.button->maxSize = {48.f, 22.f}; });
    }
    {
        RetainedFixture f(face);
        assertMutationMatchesRebuild(f.c, f.root, 360.f, 180.f, 1.f, [&] { f.button->flexGrow = 1.f; });
    }
    {
        RetainedFixture f(face);
        assertMutationMatchesRebuild(f.c, f.root, 100.f, 180.f, 1.f,
                                     [&] { f.button->flexShrink = 0.f; });
    }
    {
        RetainedFixture f(face);
        assertMutationMatchesRebuild(f.c, f.root, 360.f, 180.f, 1.f, [&] { f.row->gap = 28.f; });
    }
    {
        RetainedFixture f(face);
        assertMutationMatchesRebuild(f.c, f.root, 360.f, 180.f, 1.f, [&] { f.root.padding = 20.f; });
    }
    {
        RetainedFixture f(face);
        assertMutationMatchesRebuild(f.c, f.root, 360.f, 180.f, 1.f,
                                     [&] { f.root.insets = {14.f, 10.f, 18.f, 6.f}; });
    }
    {
        RetainedFixture f(face);
        assertMutationMatchesRebuild(f.c, f.root, 360.f, 180.f, 1.f,
                                     [&] { f.row->direction = Direction::Column; });
    }
    {
        RetainedFixture f(face);
        assertMutationMatchesRebuild(f.c, f.root, 360.f, 180.f, 1.f,
                                     [&] { f.row->align = Align::Center; });
    }
    {
        RetainedFixture f(face);
        assertMutationMatchesRebuild(f.c, f.root, 360.f, 180.f, 1.f,
                                     [&] { f.row->justify = Justify::End; });
    }
    {
        RetainedFixture f(face);
        f.label->flexShrink = 0.f;
        f.button->flexShrink = 0.f;
        assertMutationMatchesRebuild(f.c, f.root, 110.f, 180.f, 1.f, [&] { f.row->wrap = true; });
    }
    {
        RetainedFixture f(face);
        assertMutationMatchesRebuild(f.c, f.root, 360.f, 180.f, 1.f,
                                     [&] { f.button->semanticId = "ret/btn/mutated"; });
    }
}

void retainedPaintAndStateMutations(gfx::FontFace face) {
    {
        RetainedFixture f(face);
        assertMutationMatchesRebuild(f.c, f.root, 360.f, 180.f, 1.f,
                                     [&] { f.label->accessibleName = "Beta Updated"; });
    }
    {
        RetainedFixture f(face);
        assertMutationMatchesRebuild(f.c, f.root, 360.f, 180.f, 1.f, [&] { f.button->hovered = true; });
    }
    {
        RetainedFixture f(face);
        assertMutationMatchesRebuild(f.c, f.root, 360.f, 180.f, 1.f,
                                     [&] { f.button->states.pressed = true; });
    }
    {
        RetainedFixture f(face);
        assertMutationMatchesRebuild(f.c, f.root, 360.f, 180.f, 1.f,
                                     [&] { f.button->states.enabled = false; });
    }
    {
        RetainedFixture f(face);
        f.c.setFocusVisible(true);
        assertMutationMatchesRebuild(f.c, f.root, 360.f, 180.f, 1.f,
                                     [&] { f.button->states.focused = true; });
    }
    {
        RetainedFixture f(face);
        assertMutationMatchesRebuild(f.c, f.root, 360.f, 180.f, 1.f,
                                     [&] { f.button->states.selected = true; });
    }
    {
        RetainedFixture f(face);
        assertMutationMatchesRebuild(f.c, f.root, 360.f, 180.f, 1.f,
                                     [&] { f.button->variant = ButtonVariant::Danger; });
    }
    {
        RetainedFixture f(face);
        f.button->preferred.width = 220.f;
        assertMutationMatchesRebuild(f.c, f.root, 360.f, 180.f, 1.f,
                                     [&] { f.button->centered = false; });
    }
    {
        RetainedFixture f(face);
        assertMutationMatchesRebuild(f.c, f.root, 360.f, 180.f, 1.f, [&] { f.label->fontSize = 22.f; });
    }
    {
        RetainedFixture f(face);
        assertMutationMatchesRebuild(f.c, f.root, 360.f, 180.f, 1.f, [&] { f.label->secondary = true; });
    }
    {
        RetainedFixture f(face);
        f.label->accessibleName = "One two three four five six seven eight";
        f.label->preferred.width = 90.f;
        assertMutationMatchesRebuild(f.c, f.root, 360.f, 180.f, 1.f, [&] { f.label->wordWrap = true; });
    }
}

void retainedContextAtlasAndSubclassSoundness(gfx::FontFace face) {
    {
        RetainedFixture f(face);
        assertRetainedInvalidatedBy(f.c, f.root, 360.f, 180.f, 1.f,
                                    [&] { f.c.setTransparentRoot(); });
        assertRetainedInvalidatedBy(f.c, f.root, 360.f, 180.f, 1.f,
                                    [&] { f.c.setTransparentRoot(false); });
    }
    {
        RetainedFixture f(face);
        assertMutationMatchesRebuild(f.c, f.root, 360.f, 180.f, 1.f,
                                     [&] { f.c.theme = themeTokens(Theme::Midnight); });
    }
    {
        RetainedFixture f(face);
        gfx::DrawList baseline;
        f.c.RenderFrame(f.root, baseline, 360.f, 180.f, 1.f);
        gfx::DrawList scaled;
        f.c.RenderFrame(f.root, scaled, 360.f, 180.f, 2.f);
        auto forced = forceRebuildList(f.c, f.root, 360.f, 180.f, 2.f);
        check(sameDrawListBytes(scaled, forced));
        check(!sameDrawListBytes(baseline, scaled));
    }
    {
        RetainedFixture f(face);
        auto cjkFace = makeSynthFace({{0x4E00}, 400, false, false, 900, -250, 50, 1000, {}});
        f.label->accessibleName = "\xe4\xb8\x80";
        assertMutationMatchesRebuild(f.c, f.root, 360.f, 180.f, 1.f, [&] {
            f.c.glyphs.missingGlyphs = 0;
            f.c.glyphs.fonts.addFallback(cjkFace);
        });
        check(f.c.glyphs.missingGlyphs == 0);
    }
    {
        RetainedFixture f(face);
        assertMutationMatchesRebuild(
            f.c, f.root, 360.f, 180.f, 1.f,
            [&] {
                f.c.glyphs.rasterizations = 0;
                f.c.glyphs.atlas = gfx::SkylineAtlas(gfx::AtlasFormat::R8);
            },
            false);
        check(f.c.glyphs.rasterizations > 0);
    }
    {
        RetainedFixture f(face);
        assertMutationMatchesRebuild(
            f.c, f.root, 360.f, 180.f, 1.f,
            [&] { f.c.sprites.atlas = gfx::SkylineAtlas(gfx::AtlasFormat::RGBA8); }, false);
    }
    {
        RetainedFixture f(face);
        auto& tool = f.row->emplace<ToolButton>("+", "Add item");
        assertMutationMatchesRebuild(f.c, f.root, 360.f, 180.f, 1.f, [&] {
            tool.setMask("plus", gfx::MaskImage{4, 4, std::vector<std::uint8_t>(16, 255)});
        });
        assertMutationMatchesRebuild(f.c, f.root, 360.f, 180.f, 1.f,
                                     [&] { tool.states.checked = true; });
    }
    {
        RetainedFixture f(face);
        f.button->tooltip = "Action tip";
        gfx::DrawList baseline;
        f.c.RenderFrame(f.root, baseline, 360.f, 180.f, 1.f);
        auto b = f.button->bounds;
        f.c.dispatch(f.root, PointerMoveEvent{b.x + 4.f, b.y + 4.f});
        gfx::DrawList withTip;
        f.c.RenderFrame(f.root, withTip, 360.f, 180.f, 1.f);
        auto forced = forceRebuildList(f.c, f.root, 360.f, 180.f, 1.f);
        check(sameDrawListBytes(withTip, forced));
        check(!sameDrawListBytes(baseline, withTip));
    }
}

void retainedAtlasExhaustionAndMissingGlyphReplay(gfx::FontFace face) {
    {
        RetainedFixture f(face);
        f.c.glyphs.atlas = gfx::SkylineAtlas(gfx::AtlasFormat::R8, 1);
        auto seed = f.c.glyphs.atlas.allocate(4, 4);
        check(seed.has_value());
        check(f.c.glyphs.atlas.pinPage(0, 1));
        gfx::DrawList exhausted;
        f.c.RenderFrame(f.root, exhausted, 360.f, 180.f, 1.f);
        check(f.c.glyphs.allocationFailures > 0);
        check(countGlyphMasks(exhausted) == 0);
        check(f.c.retainedHits == 0);
        const auto failuresAfterExhausted = f.c.glyphs.allocationFailures;

        f.c.glyphs.atlas.releaseFrameFence(1);
        gfx::DrawList recovered;
        f.c.RenderFrame(f.root, recovered, 360.f, 180.f, 1.f);
        check(f.c.retainedHits == 0);
        check(f.c.glyphs.allocationFailures == failuresAfterExhausted);
        check(countGlyphMasks(recovered) > 0);
        check(!sameDrawListBytes(exhausted, recovered));

        gfx::DrawList warm;
        f.c.RenderFrame(f.root, warm, 360.f, 180.f, 1.f);
        check(f.c.retainedHits == 1);
        check(sameDrawListBytes(recovered, warm));
        auto forced = forceRebuildList(f.c, f.root, 360.f, 180.f, 1.f);
        check(sameDrawListBytes(recovered, forced));
    }
    {
        check(face.glyphId(0xE000) == 0);
        RetainedFixture f(face);
        f.label->accessibleName = "Missing \xee\x80\x80\xee\x80\x80";
        f.c.glyphs.missingGlyphs = 0;
        gfx::DrawList first;
        f.c.RenderFrame(f.root, first, 360.f, 180.f, 1.f);
        const auto delta = f.c.glyphs.missingGlyphs;
        check(delta == 2);
        check(f.c.retainedHits == 0);

        gfx::DrawList warm;
        f.c.RenderFrame(f.root, warm, 360.f, 180.f, 1.f);
        check(f.c.retainedHits == 1);
        check(f.c.glyphs.missingGlyphs == delta * 2);
        check(sameDrawListBytes(first, warm));

        f.button->hovered = true;
        f.c.RenderFrame(f.root, warm, 360.f, 180.f, 1.f);
        check(f.c.retainedSubtreeHits > 0);
        check(f.c.glyphs.missingGlyphs == delta * 3);
    }
}

void retainedFocusBlurAndSameAtlasInvalidation(gfx::FontFace face) {
    struct FocusOutMutator : Widget {
        Button* target{};
        float nextWidth{};
        int blurCount{};
        void onFocus(bool gained) override {
            if (!gained && target) {
                ++blurCount;
                target->preferred.width = nextWidth;
            }
        }
    };
    {
        RetainedFixture f(face);
        gfx::DrawList initial;
        f.c.RenderFrame(f.root, initial, 420.f, 180.f, 1.f);
        check(f.button->bounds.width < 200.f);
        FocusOutMutator outside;
        outside.states.focusable = true;
        outside.target = f.button;
        outside.nextWidth = 220.f;
        f.c.focus(&outside);
        check(f.c.focused() == &outside);

        const auto hitsBeforeBlur = f.c.retainedHits;
        gfx::DrawList blurFrame;
        f.c.RenderFrame(f.root, blurFrame, 420.f, 180.f, 1.f);
        check(outside.blurCount == 1);
        check(f.c.focused() == nullptr);
        check(f.c.retainedHits == hitsBeforeBlur);
        check(f.button->preferred.width == 220.f);

        gfx::DrawList nextFrame;
        f.c.RenderFrame(f.root, nextFrame, 420.f, 180.f, 1.f);
        check(f.c.retainedHits == hitsBeforeBlur);
        check(f.button->bounds.width == 220.f);
        check(!sameDrawListBytes(blurFrame, nextFrame));

        gfx::DrawList warm;
        f.c.RenderFrame(f.root, warm, 420.f, 180.f, 1.f);
        check(f.c.retainedHits == hitsBeforeBlur + 1);
        check(sameDrawListBytes(nextFrame, warm));
        auto forced = forceRebuildList(f.c, f.root, 420.f, 180.f, 1.f);
        check(sameDrawListBytes(nextFrame, forced));
    }
    {
        RetainedFixture f(face);
        const auto atlasId = f.c.glyphs.atlas.identity();
        assertRetainedInvalidatedBy(
            f.c, f.root, 360.f, 180.f, 1.f,
            [&] {
                const auto serialBefore = f.c.glyphs.atlas.pageMutationSerial(0);
                const auto epochBefore = f.c.glyphs.atlas.pageEpoch(0);
                auto region = f.c.glyphs.atlas.allocate(4, 4);
                check(region.has_value());
                std::vector<std::uint8_t> pixels(16, 255);
                check(f.c.glyphs.atlas.write(*region, pixels));
                pixels.front() = 0;
                check(f.c.glyphs.atlas.write(*region, pixels));
                check(f.c.glyphs.atlas.identity() == atlasId);
                check(f.c.glyphs.atlas.pageMutationSerial(0) != serialBefore);
                check(f.c.glyphs.atlas.pageEpoch(0) == epochBefore);
            },
            false);
    }
    {
        RetainedFixture f(face);
        f.c.glyphs.atlas = gfx::SkylineAtlas(gfx::AtlasFormat::R8, 1);
        const auto atlasId = f.c.glyphs.atlas.identity();
        assertRetainedInvalidatedBy(
            f.c, f.root, 360.f, 180.f, 1.f,
            [&] {
                const auto epochBefore = f.c.glyphs.atlas.pageEpoch(0);
                auto evict = f.c.glyphs.atlas.allocate(2044, 2044);
                check(evict.has_value());
                check(f.c.glyphs.atlas.identity() == atlasId);
                check(f.c.glyphs.atlas.pageEpoch(0) != epochBefore);
                f.c.glyphs.rasterizations = 0;
            },
            false);
        check(f.c.glyphs.rasterizations > 0);
    }
    {
        RetainedFixture f(face);
        assertRetainedInvalidatedBy(
            f.c, f.root, 360.f, 180.f, 1.f,
            [&] {
                const auto genBefore = f.c.glyphs.glyphMapGeneration();
                f.c.glyphs.rasterizations = 0;
                f.c.glyphs.invalidateGlyphMap();
                check(f.c.glyphs.glyphMapGeneration() == genBefore + 1);
            },
            false);
        check(f.c.glyphs.rasterizations > 0);
    }
    {
        UiContext c(face);
        c.glyphs.atlas = gfx::SkylineAtlas(gfx::AtlasFormat::R8, 1);
        FlexBox root(Direction::Column, 0.f, 0.f);
        auto& label = root.emplace<Label>("A", 16.f, false);

        gfx::DrawList baseline;
        c.RenderFrame(root, baseline, 120.f, 60.f, 1.f);
        check(countGlyphMasks(baseline) == 1);
        check(c.glyphs.atlas.pageCount() == 1);
        const auto atlasId = c.glyphs.atlas.identity();
        const auto epochBefore = c.glyphs.atlas.pageEpoch(0);
        const auto serialBefore = c.glyphs.atlas.pageMutationSerial(0);

        gfx::DrawList warm;
        c.RenderFrame(root, warm, 120.f, 60.f, 1.f);
        check(c.retainedHits == 1);
        check(sameDrawListBytes(baseline, warm));

        auto savedAtlas = std::move(c.glyphs.atlas);
        c.glyphs.atlas = gfx::SkylineAtlas(gfx::AtlasFormat::R8, 1);
        gfx::DrawList scratch;
        Painter scratchPainter(scratch);
        auto run = gfx::TextLayout::shape("A", c.glyphs.fonts, label.fontSize, 1.0);
        c.glyphs.draw(scratchPainter, run, label.bounds.x, 20.f, label.fontSize, themeTokens().text);
        check(countGlyphMasks(scratch) == 1);

        c.glyphs.atlas = std::move(savedAtlas);
        check(c.glyphs.atlas.identity() == atlasId);
        check(c.glyphs.atlas.pageEpoch(0) == epochBefore);
        check(c.glyphs.atlas.pageMutationSerial(0) == serialBefore);
        check(c.glyphs.atlas.pinPage(0, 1));

        const auto hitsBefore = c.retainedHits;
        gfx::DrawList after;
        c.RenderFrame(root, after, 120.f, 60.f, 1.f);
        check(c.retainedHits == hitsBefore);
        check(countGlyphMasks(after) == 0);
        auto forced = forceRebuildList(c, root, 120.f, 60.f, 1.f);
        check(sameDrawListBytes(after, forced));
        check(!sameDrawListBytes(baseline, after));
    }
}

void retainedAuxiliaryFieldMutations(gfx::FontFace face) {
    {
        RetainedFixture f(face);
        assertRetainedInvalidatedBy(
            f.c, f.root, 360.f, 180.f, 1.f, [&] { f.label->value = "42"; }, false);
    }
    {
        RetainedFixture f(face);
        assertRetainedInvalidatedBy(
            f.c, f.root, 360.f, 180.f, 1.f, [&] { f.button->tooltip = "Action tip"; }, false);
    }
    {
        RetainedFixture f(face);
        assertRetainedInvalidatedBy(
            f.c, f.root, 360.f, 180.f, 1.f, [&] { f.label->allowElide = true; }, false);
    }
    {
        RetainedFixture f(face);
        assertRetainedInvalidatedBy(
            f.c, f.root, 360.f, 180.f, 1.f, [&] { f.button->states.checked = true; }, false);
    }
    {
        RetainedFixture f(face);
        assertRetainedInvalidatedBy(
            f.c, f.root, 360.f, 180.f, 1.f, [&] { f.button->states.expanded = true; }, false);
    }
}

void verifyRenderedMatchesForced(UiContext& c, FlexBox& root, const gfx::DrawList& actual,
                                 unsigned width, unsigned height) {
    gfx::SoftwareBackend actualSw;
    check(actualSw.resize(width, height));
    actualSw.render(actual, c.glyphs.atlas, c.sprites.atlas, UiContext::rgba(c.theme.window));

    auto forcedList = forceRebuildList(c, root, float(width), float(height), 1.f);
    gfx::SoftwareBackend forcedSw;
    check(forcedSw.resize(width, height));
    forcedSw.render(forcedList, c.glyphs.atlas, c.sprites.atlas, UiContext::rgba(c.theme.window));

    check(sameDrawListBytes(actual, forcedList));
    check(actualSw.frameDigest() == forcedSw.frameDigest());
    check(sameSpanBytes(actualSw.pixels(), forcedSw.pixels()));
}

void retainedMidFrameTwoPageSameFrameEviction() {
    auto synth = makeSynthFace({{U'A', U'B'}, 400, false, false, 900, -250, 50, 1000, {}});
    UiContext c(synth);
    c.glyphs.atlas = gfx::SkylineAtlas(gfx::AtlasFormat::R8, 2);
    auto prealloc = c.glyphs.atlas.allocate(16, 16);
    check(prealloc.has_value());
    check(prealloc->page == 0);
    check(c.glyphs.atlas.pageCount() == 1);
    check(c.glyphs.atlas.pinPage(0, 1));
    const auto page0EpochBefore = c.glyphs.atlas.pageEpoch(0);
    const auto evictionsBefore = c.glyphs.pageEvictions;

    FlexBox root(Direction::Column, 4.f, 4.f);
    auto& first = root.emplace<Label>("A");
    first.fontSize = 2400.f;
    first.preferred = {2440.f, 64.f};
    auto& second = root.emplace<Label>("B");
    second.fontSize = 1800.f;
    second.preferred = {1840.f, 64.f};

    constexpr unsigned kW = 2460u;
    constexpr unsigned kH = 160u;
    gfx::DrawList evictedList;
    c.RenderFrame(root, evictedList, float(kW), float(kH), 1.f);
    check(c.glyphs.atlas.pageCount() == 2);
    check(c.glyphs.atlas.pageEpoch(0) == page0EpochBefore);
    check(c.glyphs.pageEvictions > evictionsBefore);
    check(c.glyphs.allocationFailures == 0);
    check(countGlyphMasks(evictedList) == 2);
    check(c.retainedHits == 0);

    c.glyphs.atlas.releaseFrameFence(1);
    const auto evictionsAfterFrame1 = c.glyphs.pageEvictions;

    gfx::DrawList rebuiltList;
    c.RenderFrame(root, rebuiltList, float(kW), float(kH), 1.f);
    check(c.retainedHits == 0);
    check(c.glyphs.pageEvictions == evictionsAfterFrame1);
    check(c.glyphs.atlas.pageEpoch(0) == page0EpochBefore);
    check(countGlyphMasks(rebuiltList) == 2);
    check(!sameDrawListBytes(evictedList, rebuiltList));

    gfx::DrawList warmList;
    c.RenderFrame(root, warmList, float(kW), float(kH), 1.f);
    check(c.retainedHits == 1);
    check(sameDrawListBytes(rebuiltList, warmList));

    verifyRenderedMatchesForced(c, root, rebuiltList, kW, kH);
}

void retainedSiblingEviction() {
    auto synth = makeSynthFace({{U'A', U'B'}, 400, false, false, 900, -250, 50, 1000, {}});
    UiContext ctx(synth);
    ctx.glyphs.atlas = gfx::SkylineAtlas(gfx::AtlasFormat::R8, 1);
    check(ctx.glyphs.atlas.allocate(2046, 2014).has_value());
    FlexBox root(Direction::Column);
    root.emplace<Label>("A", 16.f);
    auto& changed = root.emplace<Label>("", 80.f);
    gfx::DrawList list;
    ctx.RenderFrame(root, list, 320, 180);
    ctx.RenderFrame(root, list, 320, 180);
    check(ctx.retainedHits == 1);
    const auto before = ctx.glyphs.pageEvictions;
    changed.accessibleName = "B";
    ctx.RenderFrame(root, list, 320, 180);
    check(ctx.glyphs.pageEvictions > before);
    check(ctx.retainedSubtreeHits == 0);
    verifyRenderedMatchesForced(ctx, root, list, 320, 180);
}

void retainedMidFrameAtlasEviction(gfx::FontFace) {
    auto synth = makeSynthFace({{U'A', U'B'}, 400, false, false, 900, -250, 50, 1000, {}});
    UiContext c(synth);
    c.glyphs.atlas = gfx::SkylineAtlas(gfx::AtlasFormat::R8, 1);
    auto prealloc = c.glyphs.atlas.allocate(2046, 2014);
    check(prealloc.has_value());
    const auto epochBefore = c.glyphs.atlas.pageEpoch(0);

    FlexBox root(Direction::Column, 4.f, 4.f);
    auto& small = root.emplace<Label>("A");
    small.fontSize = 16.f;
    auto& large = root.emplace<Label>("B");
    large.fontSize = 80.f;

    gfx::DrawList evictedList;
    c.RenderFrame(root, evictedList, 320.f, 180.f, 1.f);
    check(c.glyphs.atlas.pageEpoch(0) != epochBefore);
    check(c.retainedHits == 0);
    const auto epochAfterEvict = c.glyphs.atlas.pageEpoch(0);

    gfx::DrawList rebuiltList;
    c.RenderFrame(root, rebuiltList, 320.f, 180.f, 1.f);
    check(c.retainedHits == 0);
    check(c.glyphs.atlas.pageEpoch(0) == epochAfterEvict);
    check(!sameDrawListBytes(evictedList, rebuiltList));

    gfx::DrawList warmList;
    c.RenderFrame(root, warmList, 320.f, 180.f, 1.f);
    check(c.retainedHits == 1);
    check(sameDrawListBytes(rebuiltList, warmList));

    verifyRenderedMatchesForced(c, root, rebuiltList, 320u, 180u);
    retainedMidFrameTwoPageSameFrameEviction();
    retainedSiblingEviction();
}

void retainedBudgetBoundaries(gfx::FontFace face) {
    constexpr std::size_t kStringBudget = 2u * 1024u * 1024u;
    {
        UiContext c(face);
        FlexBox root(Direction::Column, 0.f, 0.f);
        for (int i = 0; i < 8191; ++i) {
            root.emplace<Label>("").visible = false;
        }
        gfx::DrawList first, second;
        c.RenderFrame(root, first, 200.f, 100.f, 1.f);
        c.RenderFrame(root, second, 200.f, 100.f, 1.f);
        check(c.retainedHits == 1);
        check(sameDrawListBytes(first, second));

        root.emplace<Label>("").visible = false;
        gfx::DrawList overFirst, overSecond;
        c.RenderFrame(root, overFirst, 200.f, 100.f, 1.f);
        c.RenderFrame(root, overSecond, 200.f, 100.f, 1.f);
        check(c.retainedHits == 1);
    }
    {
        UiContext c(face);
        FlexBox root(Direction::Column, 0.f, 0.f);
        auto& huge = root.emplace<Label>("");
        huge.visible = false;
        huge.tooltip.assign(kStringBudget, 'x');
        gfx::DrawList exactFirst, exactSecond;
        c.RenderFrame(root, exactFirst, 200.f, 100.f, 1.f);
        c.RenderFrame(root, exactSecond, 200.f, 100.f, 1.f);
        check(c.retainedHits == 1);
        check(sameDrawListBytes(exactFirst, exactSecond));

        huge.tooltip.push_back('y');
        gfx::DrawList overFirst, overSecond;
        c.RenderFrame(root, overFirst, 200.f, 100.f, 1.f);
        c.RenderFrame(root, overSecond, 200.f, 100.f, 1.f);
        check(c.retainedHits == 1);

        huge.tooltip = "ok";
        gfx::DrawList third, fourth;
        c.RenderFrame(root, third, 200.f, 100.f, 1.f);
        c.RenderFrame(root, fourth, 200.f, 100.f, 1.f);
        check(c.retainedHits == 2);
    }
    {
        UiContext c(face);
        FlexBox root(Direction::Column, 0.f, 0.f);
        auto& a = root.emplace<Label>("");
        a.visible = false;
        a.tooltip.assign(kStringBudget / 2u, 'a');
        auto& b = root.emplace<Label>("");
        b.visible = false;
        b.value.assign(kStringBudget / 2u, 'b');

        gfx::DrawList exactFirst, exactSecond;
        c.RenderFrame(root, exactFirst, 200.f, 100.f, 1.f);
        c.RenderFrame(root, exactSecond, 200.f, 100.f, 1.f);
        check(c.retainedHits == 1);
        check(sameDrawListBytes(exactFirst, exactSecond));

        auto& extra = root.emplace<Label>("");
        extra.visible = false;
        extra.semanticId = "z";
        gfx::DrawList overFirst, overSecond;
        c.RenderFrame(root, overFirst, 200.f, 100.f, 1.f);
        c.RenderFrame(root, overSecond, 200.f, 100.f, 1.f);
        check(c.retainedHits == 1);

        extra.semanticId.clear();
        gfx::DrawList recoveredFirst, recoveredSecond;
        c.RenderFrame(root, recoveredFirst, 200.f, 100.f, 1.f);
        c.RenderFrame(root, recoveredSecond, 200.f, 100.f, 1.f);
        check(c.retainedHits == 2);
    }
}

void retainedNoPrematureFocusScopeAndBudget(gfx::FontFace face) {
    struct ArrangedFocusRoot : Widget {
        bool arranged{};
        bool sawFocusScope{};
        bool prematureFocusScope{};
        void arrange(RectF b) override {
            arranged = true;
            Widget::arrange(b);
        }
        Widget* focusScope() override {
            sawFocusScope = true;
            if (!arranged) prematureFocusScope = true;
            check(arranged);
            return this;
        }
    };
    {
        RetainedFixture f(face);
        gfx::DrawList first;
        f.c.RenderFrame(f.root, first, 360.f, 180.f, 1.f);
        f.c.focus(f.button);
        check(f.c.focused() == f.button);
        gfx::DrawList focusedFrame;
        f.c.RenderFrame(f.root, focusedFrame, 360.f, 180.f, 1.f);
        gfx::DrawList warm;
        f.c.RenderFrame(f.root, warm, 360.f, 180.f, 1.f);
        check(f.c.retainedHits == 1);

        ArrangedFocusRoot customRoot;
        gfx::DrawList customFrame;
        f.c.RenderFrame(customRoot, customFrame, 360.f, 180.f, 1.f);
        check(customRoot.arranged);
        check(customRoot.sawFocusScope);
        check(!customRoot.prematureFocusScope);
        check(f.c.focused() == nullptr);
        check(f.c.retainedHits == 1);
    }
    retainedBudgetBoundaries(std::move(face));
}

void retainedEllipsizeWidthBitsAndTextCacheGeneration(gfx::FontFace) {
    auto synth = makeSynthFace({{U'A', 0x2026}, 400, false, false, 900, -250, 50, 1000, {}});
    UiContext c(synth);
    FlexBox root(Direction::Column, 0.f, 0.f);
    auto& label = root.emplace<Label>("AAA", 16.f, false);
    label.semanticId = "ret/ellipsize";

    gfx::DrawList narrow;
    c.RenderFrame(root, narrow, 15.9375f, 40.f, 1.f);
    check(label.textTruncated);
    check(countGlyphMasks(narrow) == 0);

    gfx::DrawList exact;
    c.RenderFrame(root, exact, 16.0f, 40.f, 1.f);
    check(label.textTruncated);
    check(countGlyphMasks(exact) == 1);
    check(!sameDrawListBytes(narrow, exact));

    gfx::DrawList warm;
    c.RenderFrame(root, warm, 16.0f, 40.f, 1.f);
    check(c.retainedHits == 1);
    check(sameDrawListBytes(exact, warm));

    const auto hitsBefore = c.retainedHits;
    c.scale = 2.f;
    check(c.width("A", 16.f) > 0.f);
    c.scale = 1.f;

    gfx::DrawList afterToggle;
    c.RenderFrame(root, afterToggle, 16.0f, 40.f, 1.f);
    check(c.retainedHits == hitsBefore);
    check(countGlyphMasks(afterToggle) == 1);

    gfx::DrawList warmAfterToggle;
    c.RenderFrame(root, warmAfterToggle, 16.0f, 40.f, 1.f);
    check(c.retainedHits == hitsBefore + 1);
    check(sameDrawListBytes(afterToggle, warmAfterToggle));

    auto forced = forceRebuildList(c, root, 16.0f, 40.f, 1.f);
    check(sameDrawListBytes(afterToggle, forced));
    check(sameDrawListBytes(exact, afterToggle));
}

bool isStroke(const gfx::DrawPrim& p) {
    return p.kind == uint8_t(gfx::PrimKind::RoundedRect) && !p.fill_rgba && p.param_8_8;
}

bool hasFocusRing(const gfx::DrawList& list) {
    for (const auto& p : list.prims())
        if (isStroke(p) && p.param_8_8 > 256) return true;
    return false;
}

bool hasEditingEdge(const Scene& s) {
    for (const auto& p : s.list.prims()) {
        if (p.kind == uint8_t(gfx::PrimKind::RoundedRect) && p.fill_rgba == s.c.theme.surfaceSunken.rgba8()
            && p.aux_rgba == s.c.theme.accent.rgba8() && p.param_8_8 == 384) return true;
    }
    return false;
}

Color editingAccent(const Scene& s, const LineEdit& field) {
    const auto b = field.bounds;
    return rectFillAt(s, {b.x + 5, b.bottom() - 2, b.width - 10, 2});
}

void pointerVsKeyboardFocusVisible(gfx::FontFace face) {
    Scene s(face);
    auto& col = s.root.emplace<FlexBox>(Direction::Column, 6.f, 8.f);
    auto& btn = col.emplace<Button>("Click Me");
    auto& editField = col.emplace<LineEdit>("hello");
    auto& roField = col.emplace<LineEdit>("readonly");
    check(editField.focusCornerRadius == 5);
    roField.readOnly = true;
    auto& panel = col.emplace<Widget>();
    panel.states.focusable = true;
    panel.preferred = {120, 32};
    s.frame(300, 220);

    // Pointer click on button focuses it logically without painting a focus ring.
    s.click(btn.bounds.x + 8.f, btn.bounds.y + 8.f);
    check(s.c.focused() == &btn);
    check(!s.c.focusVisible());
    s.frame(300, 220);
    check(!hasFocusRing(s.list));

    // Pointer click on a focusable container/info panel also suppresses the focus ring.
    s.click(panel.bounds.x + 8.f, panel.bounds.y + 8.f);
    check(s.c.focused() == &panel);
    check(!s.c.focusVisible());
    s.frame(300, 220);
    check(!hasFocusRing(s.list));

    // Pointer click on read-only LineEdit suppresses the focus ring.
    s.click(roField.bounds.x + 8.f, roField.bounds.y + 8.f);
    check(s.c.focused() == &roField);
    check(!s.c.focusVisible());
    s.frame(300, 220);
    check(!hasFocusRing(s.list));

    check(!hasEditingEdge(s));
    check(!editingAccent(s, roField).a);

    // Editable fields use an integrated border and editing accent.
    s.click(editField.bounds.x + 8.f, editField.bounds.y + 8.f);
    check(s.c.focused() == &editField);
    check(!s.c.focusVisible());
    s.frame(300, 220);
    check(!hasFocusRing(s.list));
    check(hasEditingEdge(s));
    check(editingAccent(s, editField) == s.c.theme.accent);

    // Read-only fields show the integrated edge on keyboard focus.
    s.key(Key::Tab);
    check(s.c.focused() == &roField);
    check(s.c.focusVisible());
    s.frame(300, 220);
    check(!hasFocusRing(s.list));
    check(hasEditingEdge(s));
    check(!editingAccent(s, roField).a);
}

void retainedFocusFields(gfx::FontFace face) {
    RetainedFixture f(face);
    assertRetainedInvalidatedBy(f.c, f.root, 360, 180, 1,
                                [&] { f.button->focusPolicy = FocusPolicy::KeyboardOnly; }, false);
    f.c.focus(f.button, FocusReason::Keyboard);
    assertRetainedInvalidatedBy(f.c, f.root, 360, 180, 1, [&] { f.button->focusCornerRadius = 3; });
    assertRetainedInvalidatedBy(f.c, f.root, 360, 180, 1, [&] { f.button->focusVisual = FocusVisual::Never; });
}

void retainedFocusVisibility(gfx::FontFace face) {
    RetainedFixture rf(face);
    rf.button->hovered = true;
    rf.c.traverse(rf.root);
    check(rf.c.focused() == rf.button && rf.c.focusVisible());
    gfx::DrawList withRing;
    rf.c.RenderFrame(rf.root, withRing, 360.f, 180.f, 1.f);
    check(hasFocusRing(withRing));
    rf.c.RenderFrame(rf.root, withRing, 360.f, 180.f);
    const auto hitsBefore = rf.c.retainedHits;
    check(hitsBefore > 0);
    rf.c.dispatch(rf.root, PointerButtonEvent{rf.button->bounds.x + 6.f, rf.button->bounds.y + 6.f,
                                              MouseButton::Left, true});
    rf.c.dispatch(rf.root, PointerButtonEvent{rf.button->bounds.x + 6.f, rf.button->bounds.y + 6.f,
                                              MouseButton::Left, false});
    check(rf.c.focused() == rf.button && !rf.c.focusVisible());
    gfx::DrawList withoutRing;
    rf.c.RenderFrame(rf.root, withoutRing, 360.f, 180.f, 1.f);
    check(rf.c.retainedHits == hitsBefore);
    check(!hasFocusRing(withoutRing));
}

void buttonFocusAndPolicies(gfx::FontFace face) {
    Scene s(face);
    auto& col = s.root.emplace<FlexBox>(Direction::Column);
    auto& tonal = col.emplace<Button>("Tonal");
    auto& primary = col.emplace<Button>("Primary", ButtonVariant::Primary);
    auto& ghost = col.emplace<Button>("Ghost", ButtonVariant::Ghost);
    s.frame();
    check(s.c.inputModality() == InputModality::Pointer);
    for (Button* b : {&tonal, &primary, &ghost}) {
        s.click(*b);
        s.frame();
        check(s.c.focused() == b && !hasFocusRing(s.list));
        check(s.c.lastFocusReason() == FocusReason::Pointer);
    }
    tonal.focusPolicy = FocusPolicy::KeyboardOnly;
    primary.focusPolicy = FocusPolicy::None;
    s.click(tonal);
    s.click(primary);
    check(s.c.focused() == &ghost);
    s.key(Key::Tab);
    check(s.c.focused() == &tonal);
    s.key(Key::Tab);
    check(s.c.focused() == &ghost);
    s.key(Key::Tab, window::ModShift);
    check(s.c.focused() == &tonal);
}

void containerFocusPolicy(gfx::FontFace face) {
    Scene s(face);
    auto& col = s.root.emplace<FlexBox>(Direction::Column);
    col.states.focusable = true;
    auto& edit = col.emplace<LineEdit>();
    auto& button = col.emplace<Button>("Apply");
    auto& label = button.emplace<Label>("Apply");
    s.frame();
    for (auto policy : {FocusPolicy::KeyboardOnly, FocusPolicy::None}) {
        col.focusPolicy = policy;
        button.focusPolicy = FocusPolicy::PointerAndKeyboard;
        s.click(edit);
        check(s.c.focused() == &edit);
        s.click(label);
        check(s.c.focused() == &button);
        s.click(edit);
        button.focusPolicy = policy;
        s.click(label);
        check(s.c.focused() == &edit);
        s.c.focus(nullptr);
    }

    col.states.focusable = false;
    col.focusPolicy = FocusPolicy::None;
    button.focusPolicy = FocusPolicy::PointerAndKeyboard;
    label.focusPolicy = FocusPolicy::None;
    s.click(label);
    check(s.c.focused() == &button);

    const float x = col.bounds.x + 8, y = col.bounds.bottom() - 8;
    check(s.root.hitTest(x, y) == &col);
    s.click(x, y);
    check(!s.c.focused());
}

void splitterDividerFocus(gfx::FontFace face) {
    Scene s(face);
    auto& splitter = s.root.emplace<Splitter>(Direction::Row, 0.4f);
    splitter.emplace<Widget>();
    splitter.emplace<Widget>();
    s.frame(321, 160, 1.25f);
    const auto div = splitter.dividerBounds();
    s.click(div.x + div.width / 2, 80);
    s.frame(321, 160, 1.25f);
    check(s.c.focused() == &splitter && !hasFocusRing(s.list));
    s.key(Key::Tab);
    s.frame(321, 160, 1.25f);
    const auto box = s.c.physical(div);
    const auto& t = s.c.theme;
    int strokes = 0;
    for (const auto& p : s.list.prims()) {
        if (!isStroke(p)) continue;
        ++strokes;
        check(p.x0 == std::round(box.x) && p.x1 == std::round(box.right()));
        check(p.y0 == std::round(box.y) && p.y1 == std::round(box.bottom()));
        check(p.param_8_8 == 512);
        for (auto surface : {t.window, t.surface, t.surfaceHover})
            check(contrast(Color::fromRgba8(p.aux_rgba), surface) >= 3.0);
    }
    check(strokes == 1);
}

void navigationModality(gfx::FontFace face) {
    Scene s(face);
    auto& tabs = s.root.emplace<TabBar>();
    auto& a = tabs.addTab("a", "A");
    auto& b = tabs.addTab("b", "B");
    s.frame();
    s.click(a);
    s.key(Key::Return);
    check(!s.c.focusVisible());
    for (auto mod : {window::ModCtrl, window::ModAlt, window::ModSuper}) {
        s.key(Key::End, mod);
        check(!s.c.focusVisible());
    }
    check(s.c.focused() == &b);
    s.key(Key::Left);
    check(s.c.focused() == &a && s.c.focusVisible());
    check(s.c.lastFocusReason() == FocusReason::Keyboard);
}

void barAndMenuFocus(gfx::FontFace face) {
    ActionRegistry registry;
    Action action;
    action.id = "open";
    action.label = "Open";
    registry.registerAction(std::move(action));
    Scene s(face);
    auto& col = s.root.emplace<FlexBox>(Direction::Column);
    auto& file = col.emplace<MenuBar>(&registry).addMenu("file", "File", {"open"});
    auto& tool = col.emplace<ToolBar>(&registry).addAction("open");
    auto& workspace = col.emplace<Button>("Workspace");
    s.frame();
    s.c.focus(&workspace, FocusReason::Keyboard);
    s.click(tool);
    s.frame();
    check(s.c.focused() == &workspace && !hasFocusRing(s.list));
    s.send(PointerButtonEvent{file.bounds.x + 4, file.bounds.y + 4, MouseButton::Left, true});
    check(file.states.expanded && file.focusPolicy == FocusPolicy::KeyboardOnly);
    check(s.c.focused() == s.root.top() && s.c.focused() != &file);
    s.send(PointerButtonEvent{file.bounds.x + 4, file.bounds.y + 4, MouseButton::Left, false});
    s.frame();
    check(dynamic_cast<PopupMenu*>(s.root.top()));
    check(s.c.focused() == s.root.top() && !hasFocusRing(s.list));
    check(s.c.lastFocusReason() == FocusReason::OverlayOpen);
    s.key(Key::Escape);
    s.frame();
    check(s.c.focused() == &workspace && !s.c.focusVisible());
    check(s.c.lastFocusReason() == FocusReason::Restore && !hasFocusRing(s.list));
}

void menuFocusOverrides(gfx::FontFace face) {
    Scene s(face);
    auto& col = s.root.emplace<FlexBox>(Direction::Column);
    auto& button = col.emplace<Button>("Always");
    button.focusVisual = FocusVisual::Always;
    auto& item = col.emplace<Widget>(SemanticRole::MenuItem);
    item.states.focusable = true;
    item.preferred.height = 32;
    s.frame();
    s.click(button);
    s.frame();
    check(!s.c.focusVisible() && hasFocusRing(s.list));
    s.click(item);
    check(item.focusable() && s.c.focused() == &button);
}

void menuScrubbing(gfx::FontFace face) {
    ActionRegistry registry;
    Action action;
    action.id = "item";
    action.label = "Item";
    registry.registerAction(action);
    Scene s(face);
    auto& col = s.root.emplace<FlexBox>(Direction::Column);
    auto& bar = col.emplace<MenuBar>(&registry);
    auto& file = bar.addMenu("file", "File", {"item"});
    auto& edit = bar.addMenu("edit", "Edit", {"item"});
    auto& tools = bar.addMenu("tools", "Tools", {"item"});
    auto& help = bar.addMenu("help", "Help", {"item"});
    auto& editor = col.emplace<LineEdit>("Active workspace");
    s.frame();
    s.c.focus(&editor, FocusReason::Keyboard);
    s.click(file);
    check(file.states.expanded);
    for (auto* b : {&edit, &tools, &help}) {
        check(s.send(PointerMoveEvent{b->bounds.x + 4, b->bounds.y + 4}));
        s.frame();
        check(dynamic_cast<PopupMenu*>(s.root.top()));
        check(s.root.top()->semanticId == b->semanticId + "/popup");
        check(b->states.expanded);
        check(!s.root.top()->children()[0]->states.selected);
        check(!s.c.focusVisible() && !hasFocusRing(s.list));
    }
    check(!file.states.expanded);
    check(!edit.states.expanded);
    check(!tools.states.expanded);
    s.key(Key::Right);
    check(file.states.expanded);
    check(!help.states.expanded);
    check(s.root.top()->children()[0]->states.selected);
    s.key(Key::Left);
    check(help.states.expanded);
    check(!file.states.expanded);
    check(s.root.top()->children()[0]->states.selected);
    s.send(PointerButtonEvent{help.bounds.x + 4, help.bounds.y + 4, MouseButton::Left, true});
    check(!s.root.top() && !help.states.expanded);
    check(s.c.focused() == &editor && !s.c.focusVisible());
    s.send(PointerButtonEvent{help.bounds.x + 4, help.bounds.y + 4, MouseButton::Left, false});
    file.activate(s.c);
    check(s.root.top()->children()[0]->states.selected);
    s.key(Key::Escape);
    check(s.c.focused() == &editor && !file.states.expanded);
}

struct MenuScene : Scene {
    ActionRegistry registry;
    FlexBox& col = root.emplace<FlexBox>(Direction::Column);
    MenuBar& bar = col.emplace<MenuBar>(&registry);
    Button& file = bar.addMenu("file", "File", {"item"});
    Button& edit = bar.addMenu("edit", "Edit", {"item"});
    Button& tools = bar.addMenu("tools", "Tools", {"item"});
    LineEdit& editor = col.emplace<LineEdit>("Active workspace");

    explicit MenuScene(gfx::FontFace face) : Scene(face) {
        Action action;
        action.id = "item";
        action.label = "Item";
        registry.registerAction(action);
        frame();
        c.focus(&editor);
        click(file);
        check(file.states.expanded);
    }

    void moveTo(const Widget& w) {
        send(PointerMoveEvent{w.bounds.x + 10, w.bounds.y + 10});
    }

    void enterSubmenu() {
        auto* menu = dynamic_cast<PopupMenu*>(root.top());
        check(menu);
        auto& more = menu->addSubmenu("more", "More", [](PopupMenu& child) {
            child.addItem("leaf", "Leaf");
        });
        frame();
        moveTo(more);
        check(root.top() && root.top() != menu);
        moveTo(*root.top()->children().front());
    }
};

void menuPressSwitch(gfx::FontFace face) {
    MenuScene s(face);
    const auto b = s.edit.bounds;
    s.send(PointerButtonEvent{b.x + 10, b.y + 10, MouseButton::Left, true});
    check(!s.file.states.expanded && s.edit.states.expanded);
    check(s.root.top()->semanticId == s.edit.semanticId + "/popup");
    s.send(PointerButtonEvent{b.x + 10, b.y + 10, MouseButton::Left, false});
    s.click(s.bar.bounds.right() - 10, b.y + 10);
    check(!s.root.top() && !s.edit.states.expanded);
    check(s.c.focused() == &s.editor);
}

void menuSkipDisabled(gfx::FontFace face) {
    MenuScene s(face);
    s.edit.states.enabled = false;
    s.moveTo(s.edit);
    check(s.file.states.expanded && !s.edit.states.expanded);
    s.moveTo(s.tools);
    check(!s.file.states.expanded && s.tools.states.expanded);
    s.key(Key::Left);
    check(s.file.states.expanded && !s.edit.states.expanded);
    s.key(Key::Right);
    check(s.tools.states.expanded && !s.edit.states.expanded);
}

void menuReplaceSubmenu(gfx::FontFace face) {
    for (bool keyboard : {false, true}) {
        MenuScene s(face);
        s.enterSubmenu();
        if (keyboard) s.key(Key::Right);
        else s.moveTo(s.edit);
        check(!s.file.states.expanded && s.edit.states.expanded);
        check(s.root.top()->semanticId == s.edit.semanticId + "/popup");
        check(s.root.top()->children().front()->states.selected == keyboard);
        s.key(Key::Escape);
        check(!s.root.top() && !s.edit.states.expanded);
        check(s.c.focused() == &s.editor);
    }
}

void menuToggleSubmenu(gfx::FontFace face) {
    MenuScene s(face);
    s.enterSubmenu();
    s.click(s.file);
    check(!s.root.top() && !s.file.states.expanded);
    check(s.c.focused() == &s.editor);
}

void menuOutsideClick(gfx::FontFace face) {
    MenuScene s(face);
    auto* fileMenu = s.root.top();
    s.enterSubmenu();
    s.key(Key::Escape);
    check(s.root.top() == fileMenu && s.file.states.expanded);
    s.moveTo(*fileMenu->children().back());
    check(s.root.top() != fileMenu);
    s.click(s.root.bounds.right() - 10, s.root.bounds.bottom() - 10);
    check(!s.root.top() && !s.file.states.expanded);
    check(s.c.focused() == &s.editor && !s.c.focusVisible());
}

void menuLateDismissal(gfx::FontFace face) {
    MenuScene s(face);
    auto* previous = dynamic_cast<PopupMenu*>(s.root.top());
    check(previous);
    s.moveTo(s.edit);
    check(!previous->visible && s.edit.states.expanded);
    previous->dismissed.emit();
    s.moveTo(s.tools);
    check(!s.edit.states.expanded && s.tools.states.expanded);
}

void menuModalBarrier(gfx::FontFace face) {
    MenuScene s(face);
    auto* fileMenu = s.root.top();
    auto& modal = s.root.push(std::make_unique<ModalDialog>("Settings"), s.c);
    auto popup = std::make_unique<PopupMenu>();
    popup->addItem("choice", "Choice");
    auto& nested = s.root.push(std::move(popup), s.c, RectF{100, 150, 0, 0}, WeakRef<Widget>(s.bar));
    check(s.root.top() == &nested && s.file.states.expanded);
    s.click(470, 310);
    check(s.root.top() == &modal);
    s.moveTo(s.edit);
    check(s.root.top() == &modal && !s.edit.states.expanded);
    check(s.root.close(s.c));
    check(s.root.top() == fileMenu && s.file.states.expanded);
}

void checkMenuRim(Scene& s, bool keyboard, size_t index = 0) {
    s.frame();
    auto accent = s.c.theme.accent;
    accent.a = 96;
    const auto rim = blend(accent, s.c.theme.border).rgba8();
    const auto row = s.root.top()->children()[index]->bounds;
    for (const auto& p : s.list.prims()) {
        if (p.kind != std::uint8_t(gfx::PrimKind::RoundedRect)) continue;
        if (p.x0 != row.x || p.y0 != row.y) continue;
        check(p.fill_rgba == s.c.theme.selection.rgba8());
        check(p.param_8_8 == (keyboard ? 256 : 0));
        check(p.aux_rgba == (keyboard ? rim : 0));
        return;
    }
    check(false);
}

void menuKeyboardCue(gfx::FontFace face) {
    MenuScene s(face);
    s.key(Key::Down);
    check(!s.c.focusVisible());
    checkMenuRim(s, true);
    s.moveTo(*s.root.top()->children().front());
    checkMenuRim(s, false);
    s.key(Key::Up);
    checkMenuRim(s, true);
    s.key(Key::Escape);
    check(s.c.focused() == &s.editor && !s.c.focusVisible());
}

void submenuReturnCue(gfx::FontFace face) {
    MenuScene s(face);
    auto* parent = s.root.top();
    s.enterSubmenu();
    s.key(Key::Left);
    check(s.root.top() == parent);
    // Isolate the menu's cue from the focus change caused by closing its child.
    s.c.setFocusVisible(false);
    checkMenuRim(s, true, 1);
    s.moveTo(*parent->children().front());
    checkMenuRim(s, false);
}

void comboPress(gfx::FontFace face) {
    Scene s(face);
    auto& col = s.root.emplace<FlexBox>(Direction::Column);
    auto& combo = col.emplace<ComboBox>(std::vector<std::string>{"First", "Second"}, 1);
    s.frame();
    const PointerButtonEvent down{10, 10, MouseButton::Left, true};
    const PointerButtonEvent up{10, 10, MouseButton::Left, false};
    check(s.send(down));
    check(combo.states.expanded && dynamic_cast<PopupMenu*>(s.root.top()));
    check(!s.root.top()->children()[0]->states.checked);
    check(s.root.top()->children()[1]->states.checked);
    for (auto& item : s.root.top()->children()) check(!item->states.selected);
    s.send(up);
    check(combo.states.expanded);
    s.send(down);
    check(!combo.states.expanded && !s.root.top());
    s.send(up);
    check(s.c.focused() == &combo);
    combo.activate(s.c);
    check(s.root.top()->children()[1]->states.selected);
    checkMenuRim(s, true, 1);
    s.key(Key::Escape);
    check(!combo.states.expanded && combo.currentIndex() == 1);
    s.key(Key::F4);
    check(!s.c.focusVisible());
    checkMenuRim(s, true, 1);
    s.key(Key::Escape);
}

void framedDialog(gfx::FontFace face) {
    Scene s(face);
    auto& opener = s.root.emplace<Button>("Open");
    bool rejected = false;
    opener.keep(opener.clicked.connect([&] {
        auto dialog = std::make_unique<ConfirmDialog>("Title", "Message");
        dialog->semanticId = "confirm";
        dialog->keep(dialog->finished.connect([&](bool result) { rejected = !result; }));
        s.root.push(std::move(dialog), s.c);
    }));
    s.frame();
    s.click(opener);
    s.frame();
    auto& dialog = dynamic_cast<ModalDialog&>(*s.root.top());
    check(dialog.heading.fontSize == 16);
    check(dialog.heading.allowElide);
    check(dialog.heading.parent()->bounds.height == 44);
    check(s.c.focused() == dialog.buttonBar.children().back().get());
    check(!s.c.focusVisible() && !hasFocusRing(s.list));
    auto* close = dynamic_cast<ToolButton*>(dialog.find("confirm/close"));
    check(close);
    check(close->accessibleName == "Close");
    check(close->bounds.width == 28);
    check(close->bounds.height == 28);
    s.click(*close);
    s.frame();
    check(rejected && !s.root.top());
    check(s.c.focused() == &opener && !hasFocusRing(s.list));
    s.click(opener);
    s.key(Key::Escape);
    check(!s.c.focusVisible() && s.c.focused() == &opener);
}

void dialogArrangeChrome(gfx::FontFace) {
    ModalDialog dialog("Edit");
    dialog.measure(400, 240);
    check(!dialog.buttonBar.visible);

    dialog.semanticId = "edit";
    auto& save = dialog.buttonBar.emplace<Button>("Save");
    dialog.arrange({0, 0, 400, 240});
    auto* close = dialog.find("edit/close");
    check(close && close->visible);
    check(dialog.buttonBar.visible && !save.bounds.empty());

    dialog.semanticId.clear();
    dialog.closable = false;
    save.visible = false;
    dialog.arrange(dialog.bounds);
    check(close->semanticId.empty());
    check(!close->visible);
    check(!dialog.buttonBar.visible);
}

void dialogInitialFocus(gfx::FontFace face) {
    Scene s(face);
    s.frame();
    auto dialog = std::make_unique<ModalDialog>("Edit");
    auto& first = dialog->body.emplace<LineEdit>();
    auto& second = dialog->body.emplace<LineEdit>();
    dialog->initialFocus = WeakRef<Widget>(second);
    s.root.push(std::move(dialog), s.c);
    check(s.c.focused() == &second);
    s.key(Key::Tab, window::ModShift);
    check(s.c.focused() == &first);
    auto next = std::make_unique<ModalDialog>("Name");
    next->body.emplace<LineEdit>().readOnly = true;
    auto& edit = next->body.emplace<TextEdit>();
    next->buttonBar.emplace<Button>("OK", ButtonVariant::Primary);
    next->initialFocus = WeakRef<Widget>(first);
    s.root.push(std::move(next), s.c);
    check(s.c.focused() == &edit && s.c.focusVisible());
    auto empty = std::make_unique<ModalDialog>("Wait");
    empty->closable = false;
    auto& modal = static_cast<ModalDialog&>(s.root.push(std::move(empty), s.c));
    check(!modal.buttonBar.visible && !s.c.focused());
    s.key(Key::Escape);
    check(s.c.focused() == &edit && s.c.focusVisible());
}

void darkDialogBands(gfx::FontFace face) {
    Scene s(face);
    s.frame();
    auto modal = std::make_unique<ModalDialog>("Title");
    modal->body.emplace<Widget>().preferred.height = 180;
    auto& action = modal->buttonBar.emplace<Button>("Save", ButtonVariant::Ghost);
    action.states.enabled = false;
    auto& dialog = static_cast<ModalDialog&>(s.root.push(std::move(modal), s.c));
    const auto footerHeight = dialog.buttonBar.bounds.height;
    for (auto theme : {Theme::Midnight, Theme::Graphite, Theme::Nord, Theme::SolarizedDark}) {
        s.c.theme = themeTokens(theme);
        s.frame(440, 144);
        check(dialog.buttonBar.bounds.height == footerHeight);
        check(action.clippedBounds.height == action.bounds.height);
        check(rectFillAt(s, dialog.heading.parent()->bounds).a == 0);
        const auto footer = rectFillAt(s, dialog.buttonBar.bounds);
        check(footer.a == 255);
        check(relativeLuminance(footer) < relativeLuminance(s.c.theme.surfaceRaised));
        check(contrast(s.c.theme.textDisabled, footer) >= 4.5);
        check(contrast(s.c.theme.textMuted, footer) >= 4.5);
    }
}

void verifyFilledButton(const gfx::DrawList& list, const ThemeTokens& t) {
    auto prims = list.prims();
    check(prims.size() >= 6);
    const auto& base = prims[1];
    const auto& gradient = prims[2];
    const auto& ring = prims[prims.size() - 2];
    const auto& inner = prims.back();
    check(base.param_8_8 && base.fill_rgba);
    check(gradient.flags & gfx::VerticalGradient);
    check(isStroke(ring) && isStroke(inner));
    check(ring.p0 == 9 && ring.param_8_8 == 512);
    check(prims[3].kind == uint8_t(gfx::PrimKind::GlyphMask));
    const auto ink = Color::fromRgba8(prims[3].fill_rgba);
    const auto outer = Color::fromRgba8(ring.aux_rgba);
    const auto separator = Color::fromRgba8(inner.aux_rgba);
    check(inner.param_8_8 == 512 && inner.x0 == ring.x0 + 2);
    for (auto surface : {t.window, t.surface, t.surfaceRaised})
        check(contrast(outer, surface) >= 3.0);
    for (auto color : {base.fill_rgba, gradient.fill_rgba, gradient.aux_rgba}) {
        check(contrast(ink, Color::fromRgba8(color)) >= 4.5);
        check(contrast(separator, Color::fromRgba8(color)) >= 3.0);
    }
    check(contrast(outer, separator) >= 3.0);
}

void paletteFocusContrast(gfx::FontFace face) {
    Scene s(face);
    auto& b = s.root.emplace<Button>("Action");
    s.frame();
    s.key(Key::Tab);
    for (auto theme : {Theme::Midnight, Theme::Graphite, Theme::Nord, Theme::SolarizedDark,
                       Theme::Daylight, Theme::Paper, Theme::Sage, Theme::Amber}) {
        s.c.theme = themeTokens(theme);
        for (auto variant : {ButtonVariant::Danger, ButtonVariant::Primary}) {
            b.variant = variant;
            for (int state = 0; state < 3; ++state) {
                b.hovered = state > 0;
                b.states.pressed = state == 2;
                s.frame(160, 36, 1.5f);
                verifyFilledButton(s.list, s.c.theme);
            }
        }
    }
}

void overlayShadowAndScrim(gfx::FontFace face) {
    Scene s(face);
    s.c.theme = themeTokens(Theme::Daylight);
    gfx::SoftwareBackend backend;
    check(backend.resize(640, 480, gfx::FramebufferFormat::RGBA8));
    auto render = [&] {
        s.frame(640, 480);
        backend.render(s.list, s.c.glyphs.atlas, s.c.sprites.atlas);
    };
    auto red = [&](int x, int y) { return backend.pixels()[4 * (640 * y + x)]; };
    render();
    const auto background = red(4, 4);
    auto dialog = std::make_unique<ModalDialog>("Settings");
    auto& combo = dialog->body.emplace<ComboBox>(std::vector<std::string>{"A", "B"});
    auto& card = s.root.push(std::move(dialog), s.c);
    render();
    const auto dimmed = red(4, 4);
    check(dimmed < background);
    check(red(320, int(card.bounds.bottom()) + 4) < dimmed);
    s.click(combo);
    render();
    check(dynamic_cast<PopupMenu*>(s.root.top()));
    check(red(4, 4) == dimmed);
    const int y = int(s.root.top()->bounds.bottom()) + 3;
    const auto shadow = red(320, y);
    s.key(Key::Escape);
    render();
    check(shadow < red(320, y));
    check(s.c.focused() == &combo && !s.c.focusVisible());
}

void dialogWrappedBodyHeight(gfx::FontFace face) {
    Scene s(face);
    auto dialog = std::make_unique<ModalDialog>("About");
    dialog->preferred.width = 360;
    auto& text = dialog->body.emplace<Label>(
        "Paragraph one describes a long domain investigation workflow across registration, "
        "DNS, infrastructure, diagnostics, and monitoring.\n\n"
        "Paragraph two carries required third-party licensing notices that must stay fully visible "
        "without clipping inside a narrow framed modal dialog.");
    text.wordWrap = true;
    dialog->buttonBar.emplace<Button>("OK", ButtonVariant::Primary);
    auto& card = s.root.push(std::move(dialog), s.c);
    s.frame(960, 640);
    check(card.bounds.width == 360.f);
    check(!text.textTruncated);
    check(text.bounds.height >= 90.f);
    check(card.bounds.height > 200.f);
}

void modalKeyClampAndEscape(gfx::FontFace face) {
    struct SpyStack final : OverlayStack {
        int leakedKeys{};
        bool onKey(const KeyEvent& e, UiContext& c) override {
            if (e.key != Key::Escape) ++leakedKeys;
            return OverlayStack::onKey(e, c);
        }
    };
    struct DismissingChild final : Widget {
        explicit DismissingChild(OverlayStack& s) : stack(s) { states.focusable = true; }
        OverlayStack& stack;
        bool onKey(const KeyEvent& e, UiContext& c) override {
            if (e.key == Key::S) stack.close(c);
            return false;
        }
    };
    UiContext c(face);
    SpyStack root;
    gfx::DrawList list;
    auto& bgBtn = root.emplace<Button>("Background");
    int shortcutHits = 0;
    c.shortcut(Key::S, window::ModCtrl, [&] { ++shortcutHits; });
    c.RenderFrame(root, list, 480, 320);
    c.focus(&bgBtn);

    auto modal = std::make_unique<Widget>(SemanticRole::Dialog);
    auto& child = modal->emplace<DismissingChild>(root);
    root.push(std::move(modal), c);
    c.RenderFrame(root, list, 480, 320);
    c.focus(&child);
    check(!c.dispatch(root, KeyEvent{Key::F3, 0, true, false, 0, {}}));
    check(root.leakedKeys == 0);
    check(root.top() != nullptr);
    check(c.dispatch(root, KeyEvent{Key::Escape, 0, true, false, 0, {}}));
    check(root.top() == nullptr);
    check(c.focused() == &bgBtn);

    auto menu = std::make_unique<PopupMenu>();
    menu->addItem("one", "One");
    root.push(std::move(menu), c, RectF{10, 10, 0, 0});
    c.RenderFrame(root, list, 480, 320);
    check(c.dispatch(root, KeyEvent{Key::Escape, 0, true, false, 0, {}}));
    check(root.top() == nullptr);
    check(c.focused() == &bgBtn);

    auto modal2 = std::make_unique<Widget>(SemanticRole::Dialog);
    auto& closer = modal2->emplace<DismissingChild>(root);
    root.push(std::move(modal2), c);
    c.RenderFrame(root, list, 480, 320);
    c.focus(&closer);
    check(c.dispatch(root, KeyEvent{Key::S, 0, true, false, window::ModCtrl, {}}));
    check(root.top() == nullptr);
    check(shortcutHits == 0);
}

void submenuPopulateAndBindIdempotency(gfx::FontFace face) {
    Scene s(face);
    ActionRegistry reg;
    int toggleHits = 0, copyHits = 0;
    reg.registerAction({"fmt.wrap", "Wrap", {}, {}, Key::Unknown, window::ModNone,
                        true, true, false, [&] { ++toggleHits; }});
    reg.registerAction({"fmt.copy", "Copy", {}, {}, Key::Unknown, window::ModNone,
                        true, false, false, [&] { ++copyHits; }});

    auto& btn = s.root.emplace<Button>("Wrap");
    reg.bind(btn, "fmt.wrap");
    reg.bind(btn, "fmt.wrap");
    btn.activate(s.c);
    check(toggleHits == 1);
    check(reg.find("fmt.wrap")->checked);
    reg.bind(btn, "fmt.copy");
    btn.activate(s.c);
    check(toggleHits == 1);
    check(copyHits == 1);

    auto popup = std::make_unique<PopupMenu>();
    reg.populate(*popup, {"fmt.copy"});
    reg.populate(*popup, {""});
    popup->addSubmenu("more", "More", [&](PopupMenu& sub) { reg.populate(sub, {"fmt.wrap"}); });
    std::string manualBubbled;
    auto manualConn = popup->triggered.connect([&](const std::string& id) { manualBubbled = id; });
    s.root.push(std::move(popup), s.c, RectF{12, 12, 0, 0});
    s.frame();
    s.key(Key::Down);
    s.key(Key::Down);
    s.key(Key::Right);
    s.key(Key::Return);
    check(toggleHits == 2);
    check(!reg.find("fmt.wrap")->checked);
    check(manualBubbled == "fmt.wrap");
}

void toolbarResetAndGlyphSync(gfx::FontFace face) {
    HeadlessEventLoop loop;
    auto win = window::Window::createHeadless({}, loop);
    int frameRequests = 0;
    win->setEventCallback([&](const window::InputEvent& ev) {
        if (std::holds_alternative<window::PaintEvent>(ev)) ++frameRequests;
    });
    UiContext c(face, themeTokens(), &loop);
    c.window = win.get();
    OverlayStack root;
    ActionRegistry reg1, reg2;
    reg1.registerAction({"zoom", "Zoom", {}, std::string(icons::search), Key::Unknown,
                         window::ModNone, true, true, true, {}});
    auto& bar = root.emplace<ToolBar>(&reg1);
    auto& btn = bar.addAction("zoom");
    gfx::DrawList list;
    c.RenderFrame(root, list, 320, 60);
    check(btn.states.enabled);
    check(btn.states.checked);
    check(btn.accessibleName == "Zoom");
    check(btn.tooltip == "Zoom");
    check(btn.hasMask());

    reg1.registerAction({"zoom", "Alpha", {}, {}, Key::Unknown, window::ModNone,
                         false, false, false, {}});
    check(!btn.hasMask());
    check(btn.accessibleName == "Alpha");
    gfx::SoftwareBackend backend;
    check(backend.resize(320, 60, gfx::FramebufferFormat::RGBA8));
    auto raster = [&](Widget& tree) {
        c.RenderFrame(tree, list, 320, 60);
        backend.render(list, c.glyphs.atlas, c.sprites.atlas);
        return std::vector<uint8_t>(backend.pixels().begin(), backend.pixels().end());
    };
    const auto alphaPixels = raster(root);

    loop.run();
    frameRequests = 0;
    bar.setRegistry(&reg2);
    loop.run();
    check(frameRequests > 0);
    check(!btn.states.enabled);
    check(!btn.states.checked);
    check(btn.accessibleName == "zoom");
    check(btn.tooltip == "zoom");
    check(!btn.hasMask());
    const auto resetPixels = raster(root);

    OverlayStack refRoot;
    auto& refBar = refRoot.emplace<ToolBar>(nullptr);
    auto& refBtn = refBar.addAction("zoom");
    check(!refBtn.states.enabled);
    const auto refPixels = raster(refRoot);
    check(resetPixels == refPixels);
    check(resetPixels != alphaPixels);

    ActionRegistry alphaRefReg;
    alphaRefReg.registerAction({"zoom", "Alpha", {}, {}, Key::Unknown, window::ModNone,
                                false, false, false, {}});
    OverlayStack alphaRefRoot;
    auto& alphaRefBar = alphaRefRoot.emplace<ToolBar>(&alphaRefReg);
    auto& alphaRefBtn = alphaRefBar.addAction("zoom");
    check(!alphaRefBtn.states.enabled);
    const auto alphaRefPixels = raster(alphaRefRoot);
    check(alphaPixels == alphaRefPixels);

    bar.setRegistry(&reg1);
    check(!btn.states.enabled);
    reg1.setEnabled("zoom", true);
    check(btn.states.enabled);
    bar.setRegistry(nullptr);
    check(!btn.states.enabled);
    check(!btn.states.checked);
    check(btn.accessibleName == "zoom");
    check(btn.tooltip == "zoom");
    check(!btn.hasMask());
}

void modalReparentDoesNotLeakKey(gfx::FontFace face) {
    struct SpyParent final : Widget {
        int keys{};
        bool onKey(const KeyEvent&, UiContext&) override {
            ++keys;
            return false;
        }
    };
    struct ReparentChild final : Widget {
        ReparentChild(Widget& m, Widget& p, Widget& b) : modal(m), panel(p), bg(b) {
            states.focusable = true;
        }
        Widget& modal;
        Widget& panel;
        Widget& bg;
        bool onKey(const KeyEvent&, UiContext&) override {
            bg.add(modal.take(panel));
            return false;
        }
    };
    UiContext c(face);
    OverlayStack root;
    auto& bgParent = root.emplace<SpyParent>();
    auto modal = std::make_unique<Widget>(SemanticRole::Dialog);
    auto& modalRef = *modal;
    auto& panel = modalRef.emplace<SpyParent>();
    auto& child = panel.emplace<ReparentChild>(modalRef, panel, bgParent);
    root.push(std::move(modal), c);
    gfx::DrawList list;
    c.RenderFrame(root, list, 480, 320);
    c.focus(&child);
    check(!c.dispatch(root, KeyEvent{Key::F4, 0, true, false, 0, {}}));
    check(panel.parent() == &bgParent);
    check(panel.keys == 0);
    check(bgParent.keys == 0);
}

void crossRegistryBindAndDirectMenuPopulate(gfx::FontFace face) {
    Scene s(face);
    ActionRegistry regA, regB;
    int aHits = 0, bHits = 0;
    regA.registerAction({"act.a", "Alpha", {}, {}, Key::Unknown, window::ModNone,
                         true, false, false, [&] { ++aHits; }});
    regA.registerAction({"shared", "SharedA", {}, {}, Key::Unknown, window::ModNone,
                         true, false, false, [&] { ++aHits; }});
    regB.registerAction({"act.b", "Beta", {}, {}, Key::Unknown, window::ModNone,
                         true, false, false, [&] { ++bHits; }});
    regB.registerAction({"shared", "SharedB", {}, {}, Key::Unknown, window::ModNone,
                         true, false, false, [&] { ++bHits; }});

    auto& btn = s.root.emplace<Button>("Init");
    regA.bind(btn, "act.a");
    regB.bind(btn, "act.b");
    check(btn.accessibleName == "Beta");
    check(btn.states.enabled);
    regA.setEnabled("act.a", false);
    check(btn.states.enabled);
    btn.activate(s.c);
    check(aHits == 0);
    check(bHits == 1);

    auto crossMenu = std::make_unique<PopupMenu>();
    regA.populate(*crossMenu, {"shared"});
    check(crossMenu->children().size() == 1);
    regB.populate(*crossMenu, {"shared"});
    check(crossMenu->children().size() == 1);
    check(crossMenu->children()[0]->accessibleName == "SharedB");
    check(crossMenu->children()[0]->states.enabled);
    regA.setEnabled("shared", false);
    check(crossMenu->children()[0]->states.enabled);
    check(crossMenu->children()[0]->accessibleName == "SharedB");
    s.root.push(std::move(crossMenu), s.c, RectF{12, 12, 0, 0});
    s.frame();
    s.key(Key::Down);
    s.key(Key::Return);
    check(aHits == 0);
    check(bHits == 2);

    auto directMenu = std::make_unique<PopupMenu>();
    regB.populate(*directMenu, {"act.b", "", "shared"});
    check(directMenu->children().size() == 3);
    const NodeId betaId = directMenu->children()[0]->nodeId();
    directMenu->addSubmenu("more", "More", [&](PopupMenu& sub) { regB.populate(sub, {"shared"}); });
    check(directMenu->children().size() == 4);
    regB.populate(*directMenu, {"act.b", "", "shared"});
    check(directMenu->children().size() == 4);
    check(directMenu->children()[0]->nodeId() == betaId);
    check(directMenu->children()[0]->accessibleName == "Beta");
    check(directMenu->children()[3]->accessibleName == "More");
    s.root.push(std::move(directMenu), s.c, RectF{12, 12, 0, 0});
    s.frame();
    s.key(Key::Down);
    s.key(Key::Return);
    check(bHits == 3);
}

void crossRegistryMenuSwap(gfx::FontFace face) {
    Scene s(face);
    ActionRegistry regA, regB;
    int saveHits = 0, copyHits = 0;
    regA.registerAction({"save", "Save", {}, {}, Key::Unknown, window::ModNone,
                         true, false, false, [&] { ++saveHits; }});
    regB.registerAction({"copy", "Copy", {}, {}, Key::Unknown, window::ModNone,
                         true, false, false, [&] { ++copyHits; }});

    auto menu = std::make_unique<PopupMenu>();
    regA.populate(*menu, {"save", ""});
    menu->addSubmenu("more", "More", [&](PopupMenu& sub) { regB.populate(sub, {"copy"}); });
    check(menu->children().size() == 3);
    regB.populate(*menu, {"copy"});
    check(menu->children().size() == 2);
    check(menu->children()[0]->accessibleName == "More");
    check(menu->children()[1]->accessibleName == "Copy");
    regA.setEnabled("save", false);
    check(menu->children()[1]->states.enabled);
    s.root.push(std::move(menu), s.c, RectF{12, 12, 0, 0});
    s.frame();
    s.key(Key::Down);
    s.key(Key::Down);
    s.key(Key::Return);
    check(saveHits == 0);
    check(copyHits == 1);

    auto menu2 = std::make_unique<PopupMenu>();
    regA.populate(*menu2, {"save"});
    menu2->addSubmenu("more", "More", [&](PopupMenu& sub) { regB.populate(sub, {"copy"}); });
    regB.populate(*menu2, {"copy"});
    check(menu2->children().size() == 2);
    s.root.push(std::move(menu2), s.c, RectF{12, 12, 0, 0});
    s.frame();
    s.key(Key::Down);
    s.key(Key::Right);
    s.key(Key::Return);
    check(saveHits == 0);
    check(copyHits == 2);
}

void verifyPopulateSyncPaintReset(gfx::FontFace face, bool prePopulate,
                                  const std::vector<std::string>& nextIds) {
    auto win = window::Window::createHeadless({});
    UiContext c(face);
    c.window = win.get();
    OverlayStack root;
    auto& menu = root.emplace<PopupMenu>();
    ActionRegistry seed;
    seed.registerAction({"copy", "Copy", {}, {}, Key::Unknown, window::ModNone,
                         true, false, false, {}});
    seed.registerAction({"save", "SaveSeed", {}, {}, Key::Unknown, window::ModNone,
                         true, false, false, {}});
    if (prePopulate) seed.populate(menu, {"save"});
    gfx::DrawList list;
    c.RenderFrame(root, list, 320, 180);

    auto heapReg = std::make_unique<ActionRegistry>();
    heapReg->registerAction({"save", "Save", {}, {}, Key::Unknown, window::ModNone,
                             true, false, false, {}});
    heapReg->registerAction({"copy", "Copy", {}, {}, Key::Unknown, window::ModNone,
                             true, false, false, {}});
    win->setEventCallback([&](const window::InputEvent& ev) {
        if (std::holds_alternative<window::PaintEvent>(ev)) heapReg.reset();
    });
    heapReg->populate(menu, nextIds);
    check(!heapReg);
    win->setEventCallback({});
}

void popupMenuDismissalAndLifetimeGuards(gfx::FontFace face) {
    {
        Scene s(face);
        auto heapReg = std::make_unique<ActionRegistry>();
        heapReg->registerAction({"save", "Save", {}, {}, Key::Unknown, window::ModNone,
                                 true, false, false, {}});
        auto menu = std::make_unique<PopupMenu>();
        auto& menuRef = *menu;
        heapReg->populate(menuRef, {"save"});
        ScopedConnection subDismissConn;
        menuRef.addSubmenu("more", "More", [&](PopupMenu& sub) {
            sub.addItem("leaf", "Leaf");
            subDismissConn = sub.dismissed.connect([&] { heapReg.reset(); });
        });
        s.root.push(std::move(menu), s.c, RectF{12, 12, 0, 0});
        s.frame();
        s.key(Key::Down);
        s.key(Key::Down);
        s.key(Key::Right);
        check(s.root.top() != &menuRef);
        heapReg->populate(menuRef, {"save"});
        check(!heapReg);
    }

    {
        Scene s(face);
        ActionRegistry regA, regB;
        int aHits = 0, bHits = 0;
        regA.registerAction({"save", "SaveA", {}, {}, Key::Unknown, window::ModNone,
                             true, false, false, [&] { ++aHits; }});
        regB.registerAction({"save", "SaveB", {}, {}, Key::Unknown, window::ModNone,
                             true, false, false, [&] { ++bHits; }});
        auto menu = std::make_unique<PopupMenu>();
        auto& menuRef = *menu;
        regA.populate(menuRef, {"save"});
        auto dismissConn = menuRef.dismissed.connect([&] { regB.populate(menuRef, {"save"}); });
        s.root.push(std::move(menu), s.c, RectF{12, 12, 0, 0});
        s.frame();
        s.key(Key::Down);
        s.key(Key::Return);
        check(aHits == 1);
        check(bHits == 0);
    }

    {
        Scene s(face);
        ActionRegistry regA, regB;
        int aHits = 0, bHits = 0;
        regA.registerAction({"save", "SaveA", {}, {}, Key::Unknown, window::ModNone,
                             true, false, false, [&] { ++aHits; }});
        regB.registerAction({"save", "SaveB", {}, {}, Key::Unknown, window::ModNone,
                             true, false, false, [&] { ++bHits; }});
        auto menu = std::make_unique<PopupMenu>();
        auto& parentRef = *menu;
        ScopedConnection subDismissConn;
        parentRef.addSubmenu("more", "More", [&](PopupMenu& sub) {
            sub.addItem("leaf", "Leaf");
            subDismissConn = sub.dismissed.connect([&] { regB.populate(parentRef, {"save"}); });
        });
        regA.populate(parentRef, {"save"});
        s.root.push(std::move(menu), s.c, RectF{12, 12, 0, 0});
        s.frame();
        s.key(Key::Down);
        s.key(Key::Right);
        s.frame();
        check(s.root.top() != &parentRef);
        const auto saveBounds = parentRef.children()[1]->bounds;
        check(s.send(PointerButtonEvent{saveBounds.x + saveBounds.width * 0.5f,
                                        saveBounds.y + saveBounds.height * 0.5f,
                                        MouseButton::Left, true}));
        check(aHits == 1);
        check(bHits == 0);
    }

    verifyPopulateSyncPaintReset(face, false, {"save"});
    verifyPopulateSyncPaintReset(face, true, {"save"});
    verifyPopulateSyncPaintReset(face, true, {"copy"});
}

void buttonBindSyncPaintReset(gfx::FontFace face) {
    auto win = window::Window::createHeadless({});
    UiContext c(face);
    c.window = win.get();
    OverlayStack root;
    auto& button = root.emplace<Button>("Init");
    gfx::DrawList list;
    c.RenderFrame(root, list, 320, 180);

    auto heapReg = std::make_unique<ActionRegistry>();
    heapReg->registerAction({"save", "Save", {}, {}, Key::Unknown, window::ModNone,
                             true, false, false, {}});
    win->setEventCallback([&](const window::InputEvent& ev) {
        if (std::holds_alternative<window::PaintEvent>(ev)) heapReg.reset();
    });
    heapReg->bind(button, "save");
    check(!heapReg);
    check(button.accessibleName == "Save");
    check(button.states.enabled);
    win->setEventCallback({});
}

void popupMenuDisabledRowClickWhileSubmenuOpen(gfx::FontFace face) {
    Scene s(face);
    ActionRegistry regA, regB;
    int bHits = 0;
    regA.registerAction({"save", "SaveA", {}, {}, Key::Unknown, window::ModNone,
                         false, false, false, {}});
    regB.registerAction({"copy", "CopyB", {}, {}, Key::Unknown, window::ModNone,
                         true, false, false, [&] { ++bHits; }});

    auto menu = std::make_unique<PopupMenu>();
    auto& parentRef = *menu;
    ScopedConnection subDismissConn;
    parentRef.addSubmenu("more", "More", [&](PopupMenu& sub) {
        sub.addItem("leaf", "Leaf");
        subDismissConn = sub.dismissed.connect([&] { regB.populate(parentRef, {"copy"}); });
    });
    regA.populate(parentRef, {"save"});
    s.root.push(std::move(menu), s.c, RectF{12, 12, 0, 0});
    s.frame();
    s.key(Key::Down);
    s.key(Key::Right);
    s.frame();
    check(s.root.top() != &parentRef);

    const auto disabledBounds = parentRef.children()[1]->bounds;
    check(s.send(PointerButtonEvent{disabledBounds.x + disabledBounds.width * 0.5f,
                                    disabledBounds.y + disabledBounds.height * 0.5f,
                                    MouseButton::Left, true}));
    check(s.root.top() == &parentRef);
    check(parentRef.children()[1]->accessibleName == "CopyB");
    check(bHits == 0);
}

void toolbarReentrantSetRegistryPreservesIcon(gfx::FontFace face) {
    auto win = window::Window::createHeadless({});
    UiContext c(face);
    c.window = win.get();
    OverlayStack root;
    ActionRegistry regA, regB;
    regA.registerAction({"zoom", "ZoomA", {}, std::string(icons::search), Key::Unknown,
                         window::ModNone, true, false, false, {}});
    regB.registerAction({"zoom", "ZoomB", {}, std::string(icons::close), Key::Unknown,
                         window::ModNone, true, false, false, {}});
    auto& bar = root.emplace<ToolBar>(&regA);
    auto& btn = bar.addAction("zoom");
    gfx::DrawList list;
    c.RenderFrame(root, list, 320, 60);
    check(btn.hasMask());
    check(btn.accessibleName == "ZoomA");

    bool switched = false;
    win->setEventCallback([&](const window::InputEvent& ev) {
        if (!switched && std::holds_alternative<window::PaintEvent>(ev)) {
            switched = true;
            bar.setRegistry(&regB);
        }
    });
    bar.setRegistry(nullptr);
    check(switched);
    check(btn.hasMask());
    check(btn.accessibleName == "ZoomB");
    check(btn.states.enabled);
    win->setEventCallback({});
}

void checkableSubmenuSyncRenderDeliversTriggered(gfx::FontFace face) {
    auto win = window::Window::createHeadless({});
    UiContext c(face);
    c.window = win.get();
    OverlayStack root;
    gfx::DrawList list;
    ActionRegistry reg;
    int hits = 0;
    reg.registerAction({"fmt.wrap", "Word Wrap", {}, {}, Key::Unknown, window::ModNone,
                        true, true, false, [&] { ++hits; }});

    auto popup = std::make_unique<PopupMenu>();
    popup->addSubmenu("more", "More", [&](PopupMenu& sub) { reg.populate(sub, {"fmt.wrap"}); });
    std::string manualBubbled;
    int manualCount = 0;
    auto manualConn = popup->triggered.connect([&](const std::string& id) {
        manualBubbled = id;
        ++manualCount;
    });
    root.push(std::move(popup), c, RectF{12, 12, 0, 0});
    c.RenderFrame(root, list, 320, 240);

    bool painting = false;
    win->setEventCallback([&](const window::InputEvent& ev) {
        if (!painting && std::holds_alternative<window::PaintEvent>(ev)) {
            painting = true;
            c.RenderFrame(root, list, 320, 240);
            painting = false;
        }
    });
    c.dispatch(root, KeyEvent{Key::Down, 0, true, false, 0, {}});
    c.dispatch(root, KeyEvent{Key::Right, 0, true, false, 0, {}});
    c.RenderFrame(root, list, 320, 240);
    c.dispatch(root, KeyEvent{Key::Return, 0, true, false, 0, {}});
    win->setEventCallback({});

    check(hits == 1);
    check(reg.find("fmt.wrap")->checked);
    check(manualBubbled == "fmt.wrap");
    check(manualCount == 1);
}

void popupMenuPopulateSnapshotsIds(gfx::FontFace face) {
    Scene s(face);
    ActionRegistry reg;
    int copyHits = 0;
    reg.registerAction({"save", "Save", {}, {}, Key::Unknown, window::ModNone,
                        true, false, false, {}});
    reg.registerAction({"copy", "Copy", {}, {}, Key::Unknown, window::ModNone,
                        true, false, false, [&] { ++copyHits; }});

    auto menu = std::make_unique<PopupMenu>();
    auto& menuRef = *menu;
    auto heapIds = std::make_unique<std::vector<std::string>>(std::vector<std::string>{"copy"});
    ScopedConnection subDismissConn;
    menuRef.addSubmenu("more", "More", [&](PopupMenu& sub) {
        sub.addItem("leaf", "Leaf");
        subDismissConn = sub.dismissed.connect([&] { heapIds.reset(); });
    });
    reg.populate(menuRef, {"save"});
    s.root.push(std::move(menu), s.c, RectF{12, 12, 0, 0});
    s.frame();
    s.key(Key::Down);
    s.key(Key::Right);
    check(s.root.top() != &menuRef);

    reg.populate(menuRef, *heapIds);
    check(!heapIds);
    check(menuRef.children().size() == 2);
    check(menuRef.children()[0]->accessibleName == "More");
    check(menuRef.children()[1]->accessibleName == "Copy");
    s.frame();
    s.key(Key::Down);
    s.key(Key::Down);
    s.key(Key::Return);
    check(copyHits == 1);
}

void submenuDismissSyncDestroyDeliversParentTriggered(gfx::FontFace face) {
    auto win = window::Window::createHeadless({});
    UiContext c(face);
    c.window = win.get();
    OverlayStack root;
    gfx::DrawList list;
    ActionRegistry reg;
    int hits = 0;
    reg.registerAction({"fmt.wrap", "Word Wrap", {}, {}, Key::Unknown, window::ModNone,
                        true, true, false, [&] { ++hits; }});
    reg.registerAction({"file.save", "Save", {}, {}, Key::Unknown, window::ModNone,
                        true, false, false, {}});

    auto popup = std::make_unique<PopupMenu>();
    auto& parentRef = *popup;
    ScopedConnection subDismissConn;
    WeakRef<PopupMenu> leafRef;
    parentRef.addSubmenu("more", "More", [&](PopupMenu& sub) {
        leafRef = WeakRef<PopupMenu>(sub);
        reg.populate(sub, {"fmt.wrap"});
        subDismissConn = sub.dismissed.connect([&] { reg.populate(parentRef, {"file.save"}); });
    });
    std::string manualBubbled;
    int parentTriggeredCount = 0;
    auto parentConn = parentRef.triggered.connect([&](const std::string& id) {
        manualBubbled = id;
        ++parentTriggeredCount;
    });
    root.push(std::move(popup), c, RectF{12, 12, 0, 0});
    c.RenderFrame(root, list, 320, 240);

    bool painting = false;
    win->setEventCallback([&](const window::InputEvent& ev) {
        if (!painting && std::holds_alternative<window::PaintEvent>(ev)) {
            painting = true;
            c.RenderFrame(root, list, 320, 240);
            painting = false;
        }
    });
    c.dispatch(root, KeyEvent{Key::Down, 0, true, false, 0, {}});
    c.dispatch(root, KeyEvent{Key::Right, 0, true, false, 0, {}});
    c.RenderFrame(root, list, 320, 240);
    check(leafRef.alive());
    c.dispatch(root, KeyEvent{Key::Return, 0, true, false, 0, {}});
    win->setEventCallback({});

    check(!leafRef.alive());
    check(hits == 1);
    check(reg.find("fmt.wrap")->checked);
    check(parentTriggeredCount == 1);
    check(manualBubbled == "fmt.wrap");
}

void popupMenuAtomicSyncBeforeSyncPaint(gfx::FontFace face) {
    auto win = window::Window::createHeadless({});
    UiContext c(face);
    c.window = win.get();
    OverlayStack root;
    gfx::DrawList list;
    ActionRegistry reg;
    reg.registerAction({"save", "Save", "Ctrl+S", {}, Key::S, window::ModCtrl,
                        true, false, false, {}});
    auto& menu = root.emplace<PopupMenu>();
    reg.populate(menu, {"save"});
    c.RenderFrame(root, list, 320, 180);
    check(menu.children().size() == 1);
    check(menu.children()[0]->semanticDescription() == "Ctrl+S");

    std::vector<std::string> paintedHints;
    std::vector<std::string> paintedLabels;
    std::vector<bool> paintedChecked;
    bool painting = false;
    win->setEventCallback([&](const window::InputEvent& ev) {
        if (!painting && std::holds_alternative<window::PaintEvent>(ev)) {
            painting = true;
            c.RenderFrame(root, list, 320, 180);
            paintedHints.push_back(menu.children()[0]->semanticDescription());
            paintedLabels.push_back(menu.children()[0]->accessibleName);
            paintedChecked.push_back(menu.children()[0]->states.checked);
            painting = false;
        }
    });

    check(reg.setShortcut("save", Key::K, window::ModCtrl, "Ctrl+K"));
    check(paintedHints.size() == 1);
    check(paintedHints[0] == "Ctrl+K");

    reg.registerAction({"save", "Save As", "Ctrl+Shift+S", {}, Key::S,
                        window::ModCtrl | window::ModShift, true, true, true, {}});
    check(paintedHints.size() == 2);
    check(paintedHints[1] == "Ctrl+Shift+S");
    check(paintedLabels[1] == "Save As");
    check(paintedChecked[1]);

    check(reg.setShortcut("save", Key::K, window::ModCtrl));
    check(paintedHints.size() == 3);
    check(paintedHints[2].empty());
    win->setEventCallback({});
}

void sharedButtonAndPopupMenuSyncBeforePaint(gfx::FontFace face) {
    auto win = window::Window::createHeadless({});
    UiContext c(face);
    c.window = win.get();
    OverlayStack root;
    gfx::DrawList list;
    ActionRegistry reg;
    reg.registerAction({"save", "Save", "Ctrl+S", {}, Key::S, window::ModCtrl,
                        true, false, false, {}});
    auto& btn = root.emplace<Button>("Init");
    auto& menu = root.emplace<PopupMenu>();
    reg.bind(btn, "save");
    reg.populate(menu, {"save"});
    c.RenderFrame(root, list, 320, 180);
    check(menu.children().size() == 1);
    check(menu.children()[0]->semanticDescription() == "Ctrl+S");

    std::vector<std::string> paintedHints;
    std::vector<std::string> paintedButtonLabels;
    bool painting = false;
    win->setEventCallback([&](const window::InputEvent& ev) {
        if (!painting && std::holds_alternative<window::PaintEvent>(ev)) {
            painting = true;
            c.RenderFrame(root, list, 320, 180);
            paintedHints.push_back(menu.children()[0]->semanticDescription());
            paintedButtonLabels.push_back(btn.accessibleName);
            painting = false;
        }
    });

    check(reg.setShortcut("save", Key::K, window::ModCtrl, "Ctrl+K"));
    check(!paintedHints.empty());
    check(paintedHints.front() == "Ctrl+K");
    for (const auto& hint : paintedHints) check(hint == "Ctrl+K");

    const std::size_t before = paintedHints.size();
    reg.registerAction({"save", "Save As", "Ctrl+Shift+S", {}, Key::S,
                        window::ModCtrl | window::ModShift, true, true, true, {}});
    check(paintedHints.size() > before);
    check(paintedHints[before] == "Ctrl+Shift+S");
    check(paintedButtonLabels[before] == "Save As");
    win->setEventCallback({});
}

void modalConsumedEscapeSelfDestroyKeepsModalOpen(gfx::FontFace face) {
    struct SelfDestroyingEscapeChild final : Widget {
        SelfDestroyingEscapeChild(OverlayStack& r, gfx::DrawList& l) : root(r), list(l) {
            states.focusable = true;
        }
        OverlayStack& root;
        gfx::DrawList& list;
        bool onKey(const KeyEvent& e, UiContext& c) override {
            if (e.key != Key::Escape) return false;
            c.destroyLater(*this);
            c.RenderFrame(root, list, 480, 320);
            return true;
        }
    };
    UiContext c(face);
    OverlayStack root;
    gfx::DrawList list;
    auto& bgBtn = root.emplace<Button>("Background");
    c.RenderFrame(root, list, 480, 320);
    c.focus(&bgBtn);

    auto modal = std::make_unique<Widget>(SemanticRole::Dialog);
    auto& child = modal->emplace<SelfDestroyingEscapeChild>(root, list);
    WeakRef<Widget> childRef(child);
    root.push(std::move(modal), c);
    c.RenderFrame(root, list, 480, 320);
    c.focus(&child);

    check(c.dispatch(root, KeyEvent{Key::Escape, 0, true, false, 0, {}}));
    check(!childRef.alive());
    check(root.top() != nullptr);

    check(c.dispatch(root, KeyEvent{Key::Escape, 0, true, false, 0, {}}));
    check(root.top() == nullptr);
    check(c.focused() == &bgBtn);
}

void undoStackReentrantTriggerDuringBindDoesNotRunOldRedo(gfx::FontFace) {
    ActionRegistry reg;
    UndoStack stackA(4), stackB(4);
    int aVal = 0;
    check(stackA.push([&] { ++aVal; }, [&] { --aVal; }));
    check(stackA.undo());
    stackA.bind(reg);
    auto staleRedo = reg.find("edit.redo")->trigger;
    check(reg.find("edit.redo")->enabled);

    bool fired = false;
    bool redoTriggered = false;
    auto conn = reg.actionChanged.connect([&](const std::string& id) {
        if (!fired && id == "edit.undo") {
            fired = true;
            redoTriggered = reg.trigger("edit.redo");
        }
    });
    stackB.bind(reg);
    check(fired);
    check(!redoTriggered);
    check(aVal == 0);
    if (staleRedo) staleRedo();
    check(aVal == 0);

    ActionRegistry reg2;
    UndoStack stackC(4), stackD(4);
    int cVal = 0, dVal = 0;
    check(stackC.push([&] { ++cVal; }, [&] { --cVal; }));
    check(stackC.undo());
    check(stackD.push([&] { ++dVal; }, [&] { --dVal; }));
    check(stackD.undo());
    stackC.bind(reg2);

    bool fired2 = false;
    bool redoTriggered2 = false;
    auto conn2 = reg2.actionChanged.connect([&](const std::string& id) {
        if (!fired2 && id == "edit.undo") {
            fired2 = true;
            redoTriggered2 = reg2.trigger("edit.redo");
        }
    });
    stackD.bind(reg2);
    check(fired2);
    check(redoTriggered2);
    check(cVal == 0);
    check(dVal == 1);
    check(reg2.find("edit.undo")->enabled);
    check(!reg2.find("edit.redo")->enabled);
}

void coveredSubmenuPreservedAcrossModalAndRepopulate(gfx::FontFace face) {
    Scene s(face);
    ActionRegistry reg;
    int pasteHits = 0;
    reg.registerAction({"save", "Save", {}, {}, Key::Unknown, window::ModNone,
                        true, false, false, {}});
    reg.registerAction({"paste", "Paste", {}, {}, Key::Unknown, window::ModNone,
                        true, false, false, [&] { ++pasteHits; }});

    auto menu = std::make_unique<PopupMenu>();
    auto& parentRef = *menu;
    reg.populate(parentRef, {"save"});
    WeakRef<PopupMenu> subRef;
    parentRef.addSubmenu("more", "More", [&](PopupMenu& sub) {
        subRef = WeakRef<PopupMenu>(sub);
        sub.addItem("leaf", "Leaf");
    });
    s.root.push(std::move(menu), s.c, RectF{12, 12, 0, 0});
    s.frame();
    s.key(Key::Down);
    s.key(Key::Down);
    s.key(Key::Right);
    s.frame();
    check(subRef.alive());
    check(s.root.top() != &parentRef);

    auto dialog = std::make_unique<ModalDialog>("Cover");
    auto& dialogRef = *dialog;
    s.root.push(std::move(dialog), s.c);
    s.frame();
    check(s.root.top() == &dialogRef);

    reg.populate(parentRef, {"paste"});
    check(parentRef.children().size() == 2);
    check(parentRef.children()[0]->accessibleName == "More");
    check(parentRef.children()[1]->accessibleName == "Paste");
    check(subRef.alive());

    s.key(Key::Escape);
    s.frame();
    check(s.root.top() != &dialogRef);
    check(subRef.alive());
    check(s.root.top() != &parentRef);

    const auto moreBounds = parentRef.children()[0]->bounds;
    s.send(PointerMoveEvent{moreBounds.x + moreBounds.width * 0.5f,
                            moreBounds.y + moreBounds.height * 0.5f});
    s.frame();
    check(subRef.alive());
    check(s.root.top() != &parentRef);

    const auto pasteBounds = parentRef.children()[1]->bounds;
    check(s.send(PointerButtonEvent{pasteBounds.x + pasteBounds.width * 0.5f,
                                    pasteBounds.y + pasteBounds.height * 0.5f,
                                    MouseButton::Left, true}));
    s.frame();
    check(!subRef.alive());
    check(s.root.top() == nullptr);
    check(pasteHits == 1);
}

void popupMenuReusePreservesNodeIds(gfx::FontFace face) {
    Scene s(face);
    ActionRegistry regA, regB;
    int saveA = 0, copyA = 0, saveB = 0, copyB = 0;
    regA.registerAction({"save", "SaveA", "Ctrl+S", {}, Key::Unknown, window::ModNone,
                         true, false, false, [&] { ++saveA; }});
    regA.registerAction({"copy", "CopyA", "Ctrl+C", {}, Key::Unknown, window::ModNone,
                         true, false, false, [&] { ++copyA; }});
    regB.registerAction({"save", "SaveB", "Ctrl+Shift+S", {}, Key::Unknown, window::ModNone,
                         true, false, false, [&] { ++saveB; }});
    regB.registerAction({"copy", "CopyB", "Ctrl+Shift+C", {}, Key::Unknown, window::ModNone,
                         true, false, false, [&] { ++copyB; }});

    auto menu = std::make_unique<PopupMenu>();
    auto& menuRef = *menu;
    regA.populate(menuRef, {"save", "", "copy"});
    check(menuRef.children().size() == 3);
    const NodeId saveId = menuRef.children()[0]->nodeId();
    const NodeId copyId = menuRef.children()[2]->nodeId();

    regA.populate(menuRef, {"save", "", "copy"});
    check(menuRef.children().size() == 3);
    check(menuRef.children()[0]->nodeId() == saveId);
    check(menuRef.children()[2]->nodeId() == copyId);

    regB.populate(menuRef, {"save", "", "copy"});
    check(menuRef.children().size() == 3);
    check(menuRef.children()[0]->nodeId() == saveId);
    check(menuRef.children()[2]->nodeId() == copyId);
    check(menuRef.children()[0]->accessibleName == "SaveB");
    check(menuRef.children()[2]->accessibleName == "CopyB");
    check(menuRef.children()[0]->semanticDescription() == "Ctrl+Shift+S");
    check(menuRef.children()[2]->semanticDescription() == "Ctrl+Shift+C");
    regA.setEnabled("save", false);
    check(menuRef.children()[0]->states.enabled);

    auto* saveBtn = dynamic_cast<Button*>(menuRef.children()[0].get());
    check(saveBtn != nullptr);
    saveBtn->activate(s.c);
    check(saveA == 0);
    check(saveB == 1);

    regB.populate(menuRef, {"copy"});
    check(menuRef.children().size() == 1);
    check(menuRef.children()[0]->accessibleName == "CopyB");
    s.root.push(std::move(menu), s.c, RectF{12, 12, 0, 0});
    s.frame();
    s.key(Key::Down);
    s.key(Key::Return);
    check(copyA == 0);
    check(copyB == 1);
}

void undoStackMultiRegistryOwnership(gfx::FontFace) {
    ActionRegistry reg1, reg2;
    UndoStack stackA(4), stackB(4);
    int aVal = 0, bVal = 0, enableSyncs = 0;
    bool flipBack = false;
    auto watch = reg1.actionChanged.connect([&](const std::string& id) {
        if (flipBack && id == "edit.undo" && reg1.find("edit.undo")->enabled) {
            ++enableSyncs;
            reg1.setEnabled("edit.undo", false);
        }
    });
    stackA.bind(reg1);
    stackA.bind(reg1);
    stackA.bind(reg1);
    flipBack = true;
    check(stackA.push([&] { ++aVal; }, [&] { --aVal; }));
    flipBack = false;
    check(enableSyncs == 1);
    reg1.setEnabled("edit.undo", true);
    check(reg1.trigger("edit.undo"));
    check(aVal == 0);
    check(reg1.trigger("edit.redo"));
    check(aVal == 1);
    check(reg1.find("edit.undo")->enabled);

    stackB.bind(reg1);
    check(!reg1.find("edit.undo")->enabled);
    check(stackA.push([&] { ++aVal; }, [&] { --aVal; }));
    check(!reg1.find("edit.undo")->enabled);
    check(stackB.push([&] { ++bVal; }, [&] { --bVal; }));
    check(reg1.find("edit.undo")->enabled);
    check(reg1.trigger("edit.undo"));
    check(bVal == 0);
    check(aVal == 2);

    stackA.bind(reg1);
    stackA.bind(reg2);
    check(reg1.find("edit.undo")->enabled);
    check(reg2.find("edit.undo")->enabled);
    check(reg1.trigger("edit.undo"));
    check(aVal == 1);
    check(reg1.find("edit.redo")->enabled);
    check(reg2.find("edit.redo")->enabled);
}

void verifyUndoStackReentrantBind(std::string_view hijackId) {
    ActionRegistry reg;
    UndoStack stackA(4), stackB(4);
    int aVal = 0, bVal = 0;
    check(stackA.push([&] { ++aVal; }, [&] { --aVal; }));
    check(stackA.push([&] { ++aVal; }, [&] { --aVal; }));
    check(stackA.undo());
    check(stackB.push([&] { ++bVal; }, [&] { --bVal; }));
    check(stackB.push([&] { ++bVal; }, [&] { --bVal; }));
    check(stackB.undo());

    bool reentered = false;
    auto hijack = reg.actionChanged.connect([&](const std::string& id) {
        if (!reentered && id == hijackId) {
            reentered = true;
            stackB.bind(reg);
        }
    });
    stackA.bind(reg);
    check(reentered);
    check(reg.trigger("edit.undo"));
    check(bVal == 0);
    check(aVal == 1);
    check(reg.trigger("edit.redo"));
    check(bVal == 1);
    check(aVal == 1);
    check(reg.trigger("edit.redo"));
    check(bVal == 2);
    check(!reg.find("edit.redo")->enabled);
    check(stackA.undo());
    check(!reg.find("edit.redo")->enabled);
}

void undoStackReentrantBind(gfx::FontFace) {
    verifyUndoStackReentrantBind("edit.undo");
    verifyUndoStackReentrantBind("edit.redo");
}

void undoStackReentrantPushAndDestroy(gfx::FontFace) {
    ActionRegistry reg;
    UndoStack stack(4);
    int val = 0;
    stack.bind(reg);
    check(!reg.find("edit.undo")->enabled);

    bool pushed = false;
    auto pushOnUndo = reg.actionChanged.connect([&](const std::string& id) {
        if (!pushed && id == "edit.undo") {
            pushed = true;
            check(stack.push([&] { ++val; }, [&] { --val; }));
        }
    });
    stack.bind(reg);
    check(pushed);
    check(val == 1);
    check(reg.find("edit.undo")->enabled);
    check(reg.trigger("edit.undo"));
    check(val == 0);

    ActionRegistry regStackDestroy;
    auto heapStack = std::make_unique<UndoStack>(4);
    heapStack->bind(regStackDestroy);
    auto destroyStack = regStackDestroy.actionChanged.connect([&](const std::string& id) {
        if (id == "edit.undo") heapStack.reset();
    });
    check(heapStack->push([&] { ++val; }, [&] { --val; }));
    check(!heapStack);
    check(val == 1);

    auto heapReg = std::make_unique<ActionRegistry>();
    UndoStack liveStack(4);
    liveStack.bind(*heapReg);
    auto destroyReg = heapReg->actionChanged.connect([&](const std::string& id) {
        if (id == "edit.undo") heapReg.reset();
    });
    check(liveStack.push([&] { ++val; }, [&] { --val; }));
    check(!heapReg);
    check(val == 2);
}

void undoStackReentrantUndoAndOverlap(gfx::FontFace) {
    ActionRegistry reg;
    UndoStack stack(4);
    int val = 0;
    stack.bind(reg);
    bool undid = false;
    auto onUndo = reg.actionChanged.connect([&](const std::string& id) {
        if (!undid && id == "edit.undo" && reg.find("edit.undo")->enabled) {
            undid = true;
            check(stack.undo());
        }
    });
    check(stack.push([&] { ++val; }, [&] { --val; }));
    check(undid);
    check(val == 0);
    check(!stack.canUndo());
    check(stack.canRedo());
    check(!reg.find("edit.undo")->enabled);
    check(reg.find("edit.redo")->enabled);
    check(reg.trigger("edit.redo"));
    check(val == 1);
    check(reg.find("edit.undo")->enabled);
    check(!reg.find("edit.redo")->enabled);

    ActionRegistry overlapReg;
    UndoStack stackA(4), stackB(4);
    int aVal = 0, bVal = 0;
    check(stackB.push([&] { ++bVal; }, [&] { --bVal; }));
    bool hijacked = false;
    auto hijackRedo = overlapReg.actionChanged.connect([&](const std::string& id) {
        if (!hijacked && id == "edit.undo") {
            hijacked = true;
            stackB.bind(overlapReg, "other.undo", "edit.redo");
        }
    });
    stackA.bind(overlapReg, "edit.undo", "edit.redo");
    check(hijacked);
    check(!overlapReg.find("edit.undo")->enabled);
    check(overlapReg.find("other.undo")->enabled);
    check(!overlapReg.find("edit.redo")->enabled);
    check(stackA.push([&] { ++aVal; }, [&] { --aVal; }));
    check(overlapReg.find("edit.undo")->enabled);
    check(overlapReg.trigger("edit.undo"));
    check(aVal == 0);
    check(!overlapReg.find("edit.undo")->enabled);
    check(!overlapReg.find("edit.redo")->enabled);
    check(overlapReg.trigger("other.undo"));
    check(bVal == 0);
    check(overlapReg.find("edit.redo")->enabled);
    check(overlapReg.trigger("edit.redo"));
    check(bVal == 1);

    ActionRegistry overlapReg2;
    UndoStack stackC(4), stackD(4);
    int cVal = 0;
    bool hijacked2 = false;
    auto hijackUndo = overlapReg2.actionChanged.connect([&](const std::string& id) {
        if (!hijacked2 && id == "edit.undo") {
            hijacked2 = true;
            stackD.bind(overlapReg2, "edit.undo", "other.redo");
        }
    });
    stackC.bind(overlapReg2, "edit.undo", "edit.redo");
    check(hijacked2);
    check(stackC.push([&] { ++cVal; }, [&] { --cVal; }));
    check(stackC.undo());
    check(!overlapReg2.find("edit.undo")->enabled);
    check(overlapReg2.find("edit.redo")->enabled);
    check(overlapReg2.trigger("edit.redo"));
    check(cVal == 1);
    check(!overlapReg2.find("edit.redo")->enabled);
}

void popupMenuRepopulateCancelsPressedManagedRow(gfx::FontFace face) {
    Scene s(face);
    ActionRegistry regA, regB;
    int aHits = 0, bHits = 0;
    regA.registerAction({"save", "SaveA", {}, {}, Key::Unknown, window::ModNone,
                         true, false, false, [&] { ++aHits; }});
    regB.registerAction({"save", "SaveB", {}, {}, Key::Unknown, window::ModNone,
                         true, false, false, [&] { ++bHits; }});

    auto menu = std::make_unique<PopupMenu>();
    auto& menuRef = *menu;
    regA.populate(menuRef, {"save"});
    s.root.push(std::move(menu), s.c, RectF{12, 12, 0, 0});
    s.frame();

    const auto rowBounds = menuRef.children()[0]->bounds;
    const float cx = rowBounds.x + rowBounds.width * 0.5f;
    const float cy = rowBounds.y + rowBounds.height * 0.5f;
    check(s.send(PointerButtonEvent{cx, cy, MouseButton::Left, true}));
    check(s.c.captured() == menuRef.children()[0].get());
    check(menuRef.children()[0]->states.pressed);

    regB.populate(menuRef, {"save"});
    check(s.c.captured() == nullptr);
    check(!menuRef.children()[0]->states.pressed);
    check(menuRef.children()[0]->accessibleName == "SaveB");

    s.send(PointerMoveEvent{cx, cy});
    s.send(PointerButtonEvent{cx, cy, MouseButton::Left, false});
    check(aHits == 0);
    check(bHits == 0);

    check(s.send(PointerButtonEvent{cx, cy, MouseButton::Left, true}));
    check(s.send(PointerButtonEvent{cx, cy, MouseButton::Left, false}));
    check(aHits == 0);
    check(bHits == 1);
}

void popupMenuSyncRenderInSubmenuTriggeredKeepsParentAlive(gfx::FontFace face) {
    Scene s(face);
    auto popup = std::make_unique<PopupMenu>();
    auto& parentRef = *popup;
    WeakRef<PopupMenu> parentWeak(parentRef);
    int subHits = 0, parentHits = 0;
    ScopedConnection subConn;
    parentRef.addSubmenu("more", "More", [&](PopupMenu& sub) {
        sub.addItem("leaf", "Leaf");
        subConn = sub.triggered.connect([&](const std::string& id) {
            check(id == "leaf");
            ++subHits;
            s.c.RenderFrame(s.root, s.list, 320, 240);
            check(parentWeak.alive());
        });
    });
    auto parentConn = parentRef.triggered.connect([&](const std::string& id) {
        check(id == "leaf");
        ++parentHits;
    });

    s.root.push(std::move(popup), s.c, RectF{12, 12, 0, 0});
    s.frame(320, 240);
    s.key(Key::Down);
    s.key(Key::Right);
    s.frame(320, 240);
    s.key(Key::Return);

    check(subHits == 1);
    check(parentHits == 1);
    check(parentWeak.alive());
    check(s.root.top() == nullptr);
    s.frame(320, 240);
    check(!parentWeak.alive());
}

void popupMenuExternalTakeDropsStaleMetadata(gfx::FontFace face) {
    Scene s(face);
    ActionRegistry regA;
    int saveHits = 0, copyHits = 0;
    regA.registerAction({"save", "Save", {}, {}, Key::Unknown, window::ModNone,
                         true, false, false, [&] { ++saveHits; }});
    regA.registerAction({"copy", "Copy", {}, {}, Key::Unknown, window::ModNone,
                         true, false, false, [&] { ++copyHits; }});

    auto menu = std::make_unique<PopupMenu>();
    auto& menuRef = *menu;
    regA.populate(menuRef, {"save"});
    check(menuRef.children().size() == 1);
    (void)menuRef.take(*menuRef.children()[0]);
    check(menuRef.children().empty());

    regA.populate(menuRef, {"copy"});
    check(menuRef.children().size() == 1);
    check(menuRef.children()[0]->accessibleName == "Copy");
    s.root.push(std::move(menu), s.c, RectF{12, 12, 0, 0});
    s.frame();

    const auto rowBounds = menuRef.children()[0]->bounds;
    const float cx = rowBounds.x + rowBounds.width * 0.5f;
    const float cy = rowBounds.y + rowBounds.height * 0.5f;
    check(s.send(PointerButtonEvent{cx, cy, MouseButton::Left, true}));
    check(s.send(PointerButtonEvent{cx, cy, MouseButton::Left, false}));
    check(saveHits == 0);
    check(copyHits == 1);
}

void popupMenuExternalTakeRemapsHighlight(gfx::FontFace face) {
    Scene s(face);
    ActionRegistry reg;
    int saveHits = 0, copyHits = 0, deleteHits = 0;
    reg.registerAction({"save", "Save", {}, {}, Key::Unknown, window::ModNone,
                        true, false, false, [&] { ++saveHits; }});
    reg.registerAction({"copy", "Copy", {}, {}, Key::Unknown, window::ModNone,
                        true, false, false, [&] { ++copyHits; }});
    reg.registerAction({"delete", "Delete", {}, {}, Key::Unknown, window::ModNone,
                        true, false, false, [&] { ++deleteHits; }});

    auto menu = std::make_unique<PopupMenu>();
    auto& menuRef = *menu;
    reg.populate(menuRef, {"save", "copy", "delete"});
    s.root.push(std::move(menu), s.c, RectF{12, 12, 0, 0});
    s.frame();
    s.key(Key::Down);
    s.key(Key::Down);
    check(menuRef.children()[1]->states.selected);

    (void)menuRef.take(*menuRef.children()[0]);
    check(menuRef.children().size() == 2);
    reg.populate(menuRef, {"copy", "delete"});
    s.key(Key::Return);
    check(copyHits == 1);
    check(deleteHits == 0);
    check(saveHits == 0);

    auto menu2 = std::make_unique<PopupMenu>();
    auto& menu2Ref = *menu2;
    reg.populate(menu2Ref, {"save", "copy", "delete"});
    s.root.push(std::move(menu2), s.c, RectF{12, 12, 0, 0});
    s.frame();
    s.key(Key::Down);
    check(menu2Ref.children()[0]->states.selected);

    (void)menu2Ref.take(*menu2Ref.children()[0]);
    reg.populate(menu2Ref, {"copy", "delete"});
    s.key(Key::Return);
    check(copyHits == 1);
    check(deleteHits == 0);
    check(saveHits == 0);
    check(s.root.top() == &menu2Ref);
}

void popupMenuHighlightAfterExternalTake(gfx::FontFace face) {
    Scene s(face);
    ActionRegistry reg;
    int saveHits = 0, copyHits = 0, deleteHits = 0;
    reg.registerAction({"save", "Save", {}, {}, Key::Unknown, window::ModNone,
                        true, false, false, [&] { ++saveHits; }});
    reg.registerAction({"copy", "Copy", {}, {}, Key::Unknown, window::ModNone,
                        true, false, false, [&] { ++copyHits; }});
    reg.registerAction({"delete", "Delete", {}, {}, Key::Unknown, window::ModNone,
                        true, false, false, [&] { ++deleteHits; }});

    auto menu = std::make_unique<PopupMenu>();
    auto& menuRef = *menu;
    reg.populate(menuRef, {"save", "copy", "delete"});
    s.root.push(std::move(menu), s.c, RectF{12, 12, 0, 0});
    s.frame();

    (void)menuRef.take(*menuRef.children()[0]);
    check(menuRef.children().size() == 2);
    menuRef.highlight(1);
    check(menuRef.children()[1]->states.selected);
    s.key(Key::Return);
    check(deleteHits == 1);
    check(copyHits == 0);
    check(saveHits == 0);
}

void popupMenuExternalTakeAddReorder(gfx::FontFace face) {
    Scene s(face);
    ActionRegistry reg;
    int saveHits = 0, deleteHits = 0;
    reg.registerAction({"save", "Save", {}, {}, Key::Unknown, window::ModNone,
                        true, false, false, [&] { ++saveHits; }});
    reg.registerAction({"delete", "Delete", {}, {}, Key::Unknown, window::ModNone,
                        true, false, false, [&] { ++deleteHits; }});

    auto menu = std::make_unique<PopupMenu>();
    auto& menuRef = *menu;
    reg.populate(menuRef, {"save", "delete"});
    s.root.push(std::move(menu), s.c, RectF{12, 12, 0, 0});
    s.frame();

    auto saved = menuRef.take(*menuRef.children()[0]);
    menuRef.add(std::move(saved));
    check(menuRef.children().size() == 2);
    check(menuRef.children()[0]->accessibleName == "Delete");
    check(menuRef.children()[1]->accessibleName == "Save");

    menuRef.highlight(1);
    check(menuRef.children()[1]->states.selected);
    s.key(Key::Return);
    check(saveHits == 1);
    check(deleteHits == 0);
}

void popupMenuThrowingTriggeredStillDefersRetirement(gfx::FontFace face) {
    Scene s(face);
    auto popup = std::make_unique<PopupMenu>();
    auto& menuRef = *popup;
    WeakRef<PopupMenu> menuWeak(menuRef);
    menuRef.addItem("boom", "Boom");
    auto conn = menuRef.triggered.connect([](const std::string&) {
        throw std::runtime_error("boom");
    });

    s.root.push(std::move(popup), s.c, RectF{12, 12, 0, 0});
    s.frame(320, 240);
    s.key(Key::Down);

    bool caught = false;
    try {
        s.key(Key::Return);
    } catch (const std::runtime_error& e) {
        caught = std::string_view(e.what()) == "boom";
    }
    check(caught);
    check(menuWeak.alive());
    check(s.root.top() == nullptr);
    s.frame(320, 240);
    check(!menuWeak.alive());
}

void popupMenuParentDismissFlushKeepsTriggeredAlive(gfx::FontFace face) {
    Scene s(face);
    auto popup = std::make_unique<PopupMenu>();
    auto& parentRef = *popup;
    WeakRef<PopupMenu> parentWeak(parentRef);
    WeakRef<PopupMenu> subWeak;
    int subHits = 0, parentHits = 0, dismissHits = 0;
    ScopedConnection subConn;
    parentRef.addSubmenu("more", "More", [&](PopupMenu& sub) {
        subWeak = WeakRef<PopupMenu>(sub);
        sub.addItem("leaf", "Leaf");
        subConn = sub.triggered.connect([&](const std::string& id) {
            check(id == "leaf");
            ++subHits;
        });
    });
    auto parentDismissConn = parentRef.dismissed.connect([&] {
        ++dismissHits;
        s.c.flushDeferred();
        s.c.RenderFrame(s.root, s.list, 320, 240);
        check(parentWeak.alive());
        check(subWeak.alive());
    });
    auto parentTrigConn = parentRef.triggered.connect([&](const std::string& id) {
        check(id == "leaf");
        ++parentHits;
    });

    s.root.push(std::move(popup), s.c, RectF{12, 12, 0, 0});
    s.frame(320, 240);
    s.key(Key::Down);
    s.key(Key::Right);
    s.frame(320, 240);
    check(subWeak.alive());
    s.key(Key::Return);

    check(dismissHits == 1);
    check(subHits == 1);
    check(parentHits == 1);
    check(parentWeak.alive());
    check(subWeak.alive());
    check(s.root.top() == nullptr);
    s.frame(320, 240);
    check(!parentWeak.alive());
    check(!subWeak.alive());
}

void popupMenuRepopulateInTriggeredDefersRowRetirement(gfx::FontFace face) {
    Scene s(face);
    ActionRegistry reg;
    int saveHits = 0, copyHits = 0;
    reg.registerAction({"save", "Save", {}, {}, Key::Unknown, window::ModNone,
                        true, false, false, [&] { ++saveHits; }});
    reg.registerAction({"copy", "Copy", {}, {}, Key::Unknown, window::ModNone,
                        true, false, false, [&] { ++copyHits; }});

    auto& menu = s.root.emplace<PopupMenu>();
    reg.populate(menu, {"save"});
    auto trigConn = menu.triggered.connect([&](const std::string& id) {
        check(id == "save");
        reg.populate(menu, {"copy"});
    });
    s.frame(320, 240);

    const WeakRef<Widget> oldRow(*menu.children()[0]);
    const auto rowBounds = menu.children()[0]->bounds;
    const float cx = rowBounds.x + rowBounds.width * 0.5f;
    const float cy = rowBounds.y + rowBounds.height * 0.5f;
    check(s.send(PointerButtonEvent{cx, cy, MouseButton::Left, true}));
    check(s.c.captured() == menu.children()[0].get());
    check(s.send(PointerButtonEvent{cx, cy, MouseButton::Left, false}));

    check(saveHits == 1);
    check(copyHits == 0);
    check(oldRow.alive());
    s.frame(320, 240);
    check(!oldRow.alive());
    check(menu.children().size() == 1);
    check(menu.children()[0]->accessibleName == "Copy");

    auto overlay = std::make_unique<PopupMenu>();
    auto& overlayRef = *overlay;
    reg.populate(overlayRef, {"save"});
    auto overlayTrig = overlayRef.triggered.connect([&](const std::string& id) {
        check(id == "save");
        reg.populate(overlayRef, {"copy"});
    });
    s.root.push(std::move(overlay), s.c, RectF{12, 12, 0, 0});
    s.frame(320, 240);

    const WeakRef<Widget> overlayOldRow(*overlayRef.children()[0]);
    const auto ob = overlayRef.children()[0]->bounds;
    const float ox = ob.x + ob.width * 0.5f;
    const float oy = ob.y + ob.height * 0.5f;
    check(s.send(PointerButtonEvent{ox, oy, MouseButton::Left, true}));
    check(s.send(PointerButtonEvent{ox, oy, MouseButton::Left, false}));
    check(saveHits == 2);
    check(overlayOldRow.alive());
    check(overlayRef.children().size() == 1);
    check(overlayRef.children()[0]->accessibleName == "Copy");
    s.frame(320, 240);
    check(!overlayOldRow.alive());
}

void popupMenuSubmenuPopulateTakeDoesNotMisattribute(gfx::FontFace face) {
    Scene s(face);
    auto popup = std::make_unique<PopupMenu>();
    auto& parent = *popup;
    int subAPopulated = 0, subBPopulated = 0;
    parent.addSubmenu("subA", "Sub A", [&](PopupMenu& sub) {
        ++subAPopulated;
        sub.addItem("leafA", "Leaf A");
        (void)parent.take(*parent.children()[0]);
    });
    parent.addSubmenu("subB", "Sub B", [&](PopupMenu& sub) {
        ++subBPopulated;
        sub.addItem("leafB", "Leaf B");
    });

    s.root.push(std::move(popup), s.c, RectF{12, 12, 0, 0});
    s.frame(320, 240);
    s.key(Key::Down);
    s.key(Key::Right);

    check(subAPopulated == 1);
    check(subBPopulated == 0);
    check(parent.children().size() == 1);
    check(parent.children()[0]->accessibleName == "Sub B");
    check(s.root.top() == &parent);

    s.key(Key::Home);
    s.key(Key::Right);
    check(subBPopulated == 1);
    check(s.root.top() != &parent);

    Scene s2(face);
    auto popup2 = std::make_unique<PopupMenu>();
    auto& p2 = *popup2;
    int xPop = 0, aPop = 0, bPop = 0;
    ScopedConnection xDismiss;
    p2.addSubmenu("subX", "Sub X", [&](PopupMenu& sub) {
        ++xPop;
        sub.addItem("leafX", "Leaf X");
        xDismiss = sub.dismissed.connect([&] {
            if (p2.children().size() > 1) (void)p2.take(*p2.children()[1]);
        });
    });
    p2.addSubmenu("subA", "Sub A", [&](PopupMenu& sub) {
        ++aPop;
        sub.addItem("leafA", "Leaf A");
    });
    p2.addSubmenu("subB", "Sub B", [&](PopupMenu& sub) {
        ++bPop;
        sub.addItem("leafB", "Leaf B");
    });
    s2.root.push(std::move(popup2), s2.c, RectF{12, 12, 0, 0});
    s2.frame(320, 240);
    s2.key(Key::Down);
    s2.key(Key::Right);
    s2.frame(320, 240);
    check(xPop == 1);
    check(s2.root.top() != &p2);

    const auto subABounds = p2.children()[1]->bounds;
    check(s2.send(PointerMoveEvent{subABounds.x + subABounds.width * 0.5f,
                                   subABounds.y + subABounds.height * 0.5f}));
    check(aPop == 0);
    check(bPop == 0);
    check(s2.root.top() == &p2);
}

void popupMenuDetachedRepopulateReattachCancelsCapture(gfx::FontFace face) {
    Scene s(face);
    ActionRegistry regA, regB;
    int aHits = 0, bHits = 0;
    regA.registerAction({"save", "SaveA", {}, {}, Key::Unknown, window::ModNone,
                         true, false, false, [&] { ++aHits; }});
    regB.registerAction({"save", "SaveB", {}, {}, Key::Unknown, window::ModNone,
                         true, false, false, [&] { ++bHits; }});

    auto& menu = s.root.emplace<PopupMenu>();
    regA.populate(menu, {"save"});
    s.frame();

    const auto rowBounds = menu.children()[0]->bounds;
    const float cx = rowBounds.x + rowBounds.width * 0.5f;
    const float cy = rowBounds.y + rowBounds.height * 0.5f;
    check(s.send(PointerButtonEvent{cx, cy, MouseButton::Left, true}));
    check(s.c.captured() == menu.children()[0].get());
    check(menu.children()[0]->states.pressed);

    auto detached = s.root.take(menu);
    check(detached != nullptr);
    check(menu.parent() == nullptr);
    regB.populate(menu, {"save"});
    check(menu.children()[0]->accessibleName == "SaveB");
    check(!menu.children()[0]->states.pressed);

    s.root.add(std::move(detached));
    check(s.c.captured() == menu.children()[0].get());

    s.send(PointerMoveEvent{cx, cy});
    check(!menu.children()[0]->states.pressed);
    check(s.send(PointerButtonEvent{cx, cy, MouseButton::Left, false}));
    check(aHits == 0);
    check(bHits == 0);

    s.frame();
    check(s.send(PointerButtonEvent{cx, cy, MouseButton::Left, true}));
    check(s.send(PointerButtonEvent{cx, cy, MouseButton::Left, false}));
    check(aHits == 0);
    check(bHits == 1);
}

void popupMenuTakeOpenSubmenuRowStillClosesSubmenu(gfx::FontFace face) {
    Scene s(face);
    ActionRegistry reg;
    reg.registerAction({"save", "Save", {}, {}, Key::Unknown, window::ModNone,
                        true, false, false, {}});
    auto popup = std::make_unique<PopupMenu>();
    auto& parent = *popup;
    reg.populate(parent, {"save"});
    WeakRef<PopupMenu> subAWeak;
    parent.addSubmenu("subA", "Sub A", [&](PopupMenu& sub) {
        subAWeak = WeakRef<PopupMenu>(sub);
        sub.addItem("leafA", "Leaf A");
    });
    s.root.push(std::move(popup), s.c, RectF{12, 12, 0, 0});
    s.frame(320, 240);
    s.key(Key::Down);
    s.key(Key::Down);
    s.key(Key::Right);
    s.frame(320, 240);
    check(subAWeak.alive());
    check(s.root.top() != &parent);

    (void)parent.take(*parent.children()[1]);
    s.frame(320, 240);
    check(subAWeak.alive());
    check(s.root.top() != &parent);

    reg.populate(parent, {"save"});
    check(s.root.top() == &parent);
    s.frame(320, 240);
    check(!subAWeak.alive());

    Scene s2(face);
    auto popup2 = std::make_unique<PopupMenu>();
    auto& p2 = *popup2;
    WeakRef<PopupMenu> subA2Weak;
    WeakRef<PopupMenu> subB2Weak;
    p2.addSubmenu("subA", "Sub A", [&](PopupMenu& sub) {
        subA2Weak = WeakRef<PopupMenu>(sub);
        sub.addItem("leafA", "Leaf A");
    });
    p2.addSubmenu("subB", "Sub B", [&](PopupMenu& sub) {
        subB2Weak = WeakRef<PopupMenu>(sub);
        sub.addItem("leafB", "Leaf B");
    });
    s2.root.push(std::move(popup2), s2.c, RectF{12, 12, 0, 0});
    s2.frame(320, 240);
    s2.key(Key::Down);
    s2.key(Key::Right);
    s2.frame(320, 240);
    check(subA2Weak.alive());
    check(s2.root.top() != &p2);

    (void)p2.take(*p2.children()[0]);
    s2.frame(320, 240);
    check(subA2Weak.alive());
    check(p2.children().size() == 1);

    const auto bBounds = p2.children()[0]->bounds;
    check(s2.send(PointerMoveEvent{bBounds.x + bBounds.width * 0.5f,
                                   bBounds.y + bBounds.height * 0.5f}));
    s2.frame(320, 240);
    check(!subA2Weak.alive());
    check(subB2Weak.alive());
    check(s2.root.top() != &p2);
}

void popupMenuDeferredHoverTracksRowNodeId(gfx::FontFace face) {
    HeadlessEventLoop loop;
    Scene s(face);
    s.c.loop = &loop;
    auto popup = std::make_unique<PopupMenu>();
    auto& parent = *popup;
    WeakRef<PopupMenu> subXWeak;
    int xPop = 0, aPop = 0, bPop = 0;
    parent.addSubmenu("subX", "Sub X", [&](PopupMenu& sub) {
        ++xPop;
        subXWeak = WeakRef<PopupMenu>(sub);
        sub.addItem("x1", "X One");
        sub.addItem("x2", "X Two");
        sub.addItem("x3", "X Three");
        sub.addItem("x4", "X Four");
    });
    parent.addSubmenu("subA", "Sub A", [&](PopupMenu& sub) {
        ++aPop;
        sub.addItem("a1", "A One");
    });
    parent.addSubmenu("subB", "Sub B", [&](PopupMenu& sub) {
        ++bPop;
        sub.addItem("b1", "B One");
    });

    s.root.push(std::move(popup), s.c, RectF{12, 12, 0, 0});
    s.frame(480, 320);

    const auto xb = parent.children()[0]->bounds;
    check(s.send(PointerMoveEvent{xb.x + 10.f, xb.y + xb.height * 0.5f}));
    s.frame(480, 320);
    check(xPop == 1);
    check(subXWeak.alive());
    check(s.root.top() != &parent);

    const auto ab = parent.children()[1]->bounds;
    check(s.send(PointerMoveEvent{ab.right() - 6.f, ab.y + ab.height * 0.5f}));
    check(loop.activeTimerCount() == 1);
    check(aPop == 0);
    check(bPop == 0);

    (void)parent.take(*parent.children()[1]);
    check(parent.children().size() == 2);
    check(parent.children()[1]->accessibleName == "Sub B");

    loop.advance(Clock::Time(250));
    loop.run();
    check(loop.activeTimerCount() == 0);
    check(aPop == 0);
    check(bPop == 0);
    check(subXWeak.alive());
    check(s.root.top() != &parent);
}

void popupMenuNestedBucketScopeRestoresOuterBucket(gfx::FontFace face) {
    Scene s(face);
    ActionRegistry reg;
    int aHits = 0;
    reg.registerAction({"a", "A", {}, {}, Key::Unknown, window::ModNone,
                        true, false, false, [&] { ++aHits; }});
    reg.registerAction({"b", "B", {}, {}, Key::Unknown, window::ModNone,
                        true, false, false, {}});

    auto popup = std::make_unique<PopupMenu>();
    auto& parent = *popup;
    reg.populate(parent, {"a"});
    const WeakRef<Widget> oldRow(*parent.children()[0]);
    ScopedConnection subConn;
    int leafHits = 0;
    parent.addSubmenu("more", "More", [&](PopupMenu& sub) {
        sub.addItem("leaf", "Leaf");
        subConn = sub.triggered.connect([&](const std::string& id) {
            check(id == "leaf");
            ++leafHits;
            parent.visible = true;
            static_cast<Button*>(parent.children()[0].get())->activate(s.c);
            parent.visible = false;
            reg.populate(parent, {"b"});
            check(oldRow.alive());
        });
    });

    s.root.push(std::move(popup), s.c, RectF{12, 12, 0, 0});
    s.frame(320, 240);
    s.key(Key::Down);
    s.key(Key::Down);
    s.key(Key::Right);
    s.frame(320, 240);
    s.key(Key::Return);

    check(leafHits == 1);
    check(aHits == 1);
    check(oldRow.alive());
    s.frame(320, 240);
    check(!oldRow.alive());
}

void popupMenuOutermostBucketSurvivesNestedDismissFlush(gfx::FontFace face) {
    Scene s(face);
    auto popup = std::make_unique<PopupMenu>();
    auto& parent = *popup;
    const WeakRef<PopupMenu> parentWeak(parent);
    parent.addItem("leaf", "Leaf");
    int parentLeafTriggered = 0;
    int parentSubTriggered = 0;
    auto parentConn = parent.triggered.connect([&](const std::string& id) {
        if (id == "leaf") ++parentLeafTriggered;
        else if (id == "subLeaf") ++parentSubTriggered;
    });
    ScopedConnection dismissConn;
    bool nestedRan = false;
    parent.addSubmenu("more", "More", [&](PopupMenu& sub) {
        sub.addItem("subLeaf", "Sub Leaf");
        dismissConn = sub.dismissed.connect([&] {
            if (nestedRan) return;
            nestedRan = true;
            static_cast<Button*>(parent.children()[0].get())->activate(s.c);
            s.c.flushDeferred();
            check(parentWeak.alive());
        });
    });

    s.root.push(std::move(popup), s.c, RectF{12, 12, 0, 0});
    s.frame(320, 240);
    s.key(Key::Down);
    s.key(Key::Down);
    s.key(Key::Right);
    s.frame(320, 240);
    s.key(Key::Return);

    check(nestedRan);
    check(parentLeafTriggered == 1);
    check(parentSubTriggered == 1);
    check(parentWeak.alive());
    s.frame(320, 240);
    check(!parentWeak.alive());
}

void popupMenuManagedRepopulateDoesNotCancelManualItemPress(gfx::FontFace face) {
    Scene s(face);
    ActionRegistry reg;
    int saveHits = 0, manualHits = 0;
    reg.registerAction({"save", "Save", {}, {}, Key::Unknown, window::ModNone,
                        true, false, false, [&] { ++saveHits; }});

    auto menu = std::make_unique<PopupMenu>();
    auto& menuRef = *menu;
    menuRef.addItem("manual", "Manual");
    reg.populate(menuRef, {"save"});
    auto conn = menuRef.triggered.connect([&](const std::string& id) {
        if (id == "manual") ++manualHits;
    });
    s.root.push(std::move(menu), s.c, RectF{12, 12, 0, 0});
    s.frame();

    const auto manualBounds = menuRef.children()[0]->bounds;
    const float cx = manualBounds.x + manualBounds.width * 0.5f;
    const float cy = manualBounds.y + manualBounds.height * 0.5f;
    check(s.send(PointerButtonEvent{cx, cy, MouseButton::Left, true}));
    check(s.c.captured() == menuRef.children()[0].get());
    check(menuRef.children()[0]->states.pressed);

    reg.populate(menuRef, {"save"});
    check(s.c.captured() == menuRef.children()[0].get());
    check(menuRef.children()[0]->states.pressed);

    check(s.send(PointerMoveEvent{cx, cy}));
    check(s.send(PointerButtonEvent{cx, cy, MouseButton::Left, false}));
    check(manualHits == 1);
    check(saveHits == 0);
}

void verifyUndoStackAtomicBind(ActionRegistry& reg, Button& undoBtn, Button& redoBtn, PopupMenu& menu) {
    UndoStack stackA(4);
    int aVal = 0;
    check(stackA.push([&] { ++aVal; }, [&] { --aVal; }));
    check(stackA.undo());
    stackA.bind(reg);
    reg.bind(undoBtn, "edit.undo");
    reg.bind(redoBtn, "edit.redo");
    reg.populate(menu, {"edit.undo", "edit.redo"});
    check(!undoBtn.states.enabled);
    check(redoBtn.states.enabled);
    check(!menu.children()[0]->states.enabled);
    check(menu.children()[1]->states.enabled);

    auto heapStackB = std::make_unique<UndoStack>(4);
    int undoCallbacks = 0;
    int redoCallbacks = 0;
    bool sawAtomicBind = false;
    auto watchBind = reg.actionChanged.connect([&](const std::string& id) {
        if (id == "edit.undo") {
            ++undoCallbacks;
            sawAtomicBind = !undoBtn.states.enabled && !redoBtn.states.enabled &&
                            !menu.children()[0]->states.enabled &&
                            !menu.children()[1]->states.enabled;
            heapStackB.reset();
        } else if (id == "edit.redo") {
            ++redoCallbacks;
        }
    });
    heapStackB->bind(reg);
    check(!heapStackB);
    check(undoCallbacks == 1);
    check(redoCallbacks == 1);
    check(sawAtomicBind);
    check(!undoBtn.states.enabled);
    check(!redoBtn.states.enabled);
    check(!menu.children()[0]->states.enabled);
    check(!menu.children()[1]->states.enabled);
}

void verifyUndoStackDestructiveSyncPair(ActionRegistry& reg, Button& undoBtn, Button& redoBtn,
                                        PopupMenu& menu) {
    auto heapStack = std::make_unique<UndoStack>(4);
    int value = 0;
    heapStack->bind(reg);
    check(heapStack->push([&] { ++value; }, [&] { --value; }));
    check(undoBtn.states.enabled);
    check(!redoBtn.states.enabled);
    check(menu.children()[0]->states.enabled);
    check(!menu.children()[1]->states.enabled);

    int undoEvents = 0;
    int redoEvents = 0;
    auto watchDestroy = reg.actionChanged.connect([&](const std::string& id) {
        if (id == "edit.undo") {
            ++undoEvents;
            check(!undoBtn.states.enabled);
            check(redoBtn.states.enabled);
            check(!menu.children()[0]->states.enabled);
            check(menu.children()[1]->states.enabled);
            heapStack.reset();
        } else if (id == "edit.redo") {
            ++redoEvents;
        }
    });
    check(heapStack->undo());
    check(!heapStack);
    check(undoEvents == 1);
    check(redoEvents == 1);
    check(!undoBtn.states.enabled);
    check(redoBtn.states.enabled);
    check(!menu.children()[0]->states.enabled);
    check(menu.children()[1]->states.enabled);
}

void verifyUndoStackAtomicSyncPair(ActionRegistry& reg, Button& undoBtn, Button& redoBtn, PopupMenu& menu) {
    UndoStack stackC(4);
    int cVal = 0;
    stackC.bind(reg);
    check(stackC.push([&] { ++cVal; }, [&] { --cVal; }));
    check(undoBtn.states.enabled);
    check(!redoBtn.states.enabled);

    bool expectedUndo = false;
    bool expectedRedo = true;
    int atomicSyncs = 0;
    auto watchSync = reg.actionChanged.connect([&](const std::string& id) {
        if (id != "edit.undo") return;
        check(undoBtn.states.enabled == expectedUndo);
        check(redoBtn.states.enabled == expectedRedo);
        check(menu.children()[0]->states.enabled == expectedUndo);
        check(menu.children()[1]->states.enabled == expectedRedo);
        ++atomicSyncs;
    });
    check(stackC.undo());
    check(atomicSyncs == 1);
    expectedUndo = true;
    expectedRedo = false;
    check(stackC.redo());
    check(atomicSyncs == 2);
    check(undoBtn.states.enabled);
    check(!redoBtn.states.enabled);
    watchSync.disconnect();
    verifyUndoStackDestructiveSyncPair(reg, undoBtn, redoBtn, menu);
}

void undoStackBindAndSyncPairAreAtomic(gfx::FontFace) {
    ActionRegistry reg;
    Button undoBtn("Undo"), redoBtn("Redo");
    PopupMenu menu;
    verifyUndoStackAtomicBind(reg, undoBtn, redoBtn, menu);
    verifyUndoStackAtomicSyncPair(reg, undoBtn, redoBtn, menu);
}

void undoStackSupersededRedoSkipsStaleNotification(gfx::FontFace) {
    ActionRegistry reg;
    UndoStack stackA(4), stackB(4);
    int aVal = 0, bVal = 0;
    check(stackA.push([&] { ++aVal; }, [&] { --aVal; }));
    check(stackB.push([&] { ++bVal; }, [&] { --bVal; }));

    int redoNotifies = 0;
    bool claimedInBind = false;
    auto watchBind = reg.actionChanged.connect([&](const std::string& id) {
        if (id == "edit.undo" && !claimedInBind) {
            claimedInBind = true;
            stackB.bind(reg, "other.undo", "edit.redo");
        } else if (id == "edit.redo") {
            ++redoNotifies;
        }
    });
    stackA.bind(reg, "edit.undo", "edit.redo");
    check(claimedInBind);
    check(redoNotifies == 1);
    watchBind.disconnect();

    ActionRegistry regSync;
    UndoStack syncA(4), syncB(4);
    int sa = 0, sb = 0;
    syncA.bind(regSync, "edit.undo", "edit.redo");
    check(syncA.push([&] { ++sa; }, [&] { --sa; }));
    check(syncB.push([&] { ++sb; }, [&] { --sb; }));

    int syncRedoNotifies = 0;
    bool claimedInSync = false;
    auto watchSync = regSync.actionChanged.connect([&](const std::string& id) {
        if (id == "edit.undo" && !claimedInSync) {
            claimedInSync = true;
            syncB.bind(regSync, "other.undo", "edit.redo");
        } else if (id == "edit.redo") {
            ++syncRedoNotifies;
        }
    });
    check(syncA.undo());
    check(claimedInSync);
    check(syncRedoNotifies == 1);
    check(!regSync.find("edit.redo")->enabled);
}

void lineEditReadOnlyAndPasswordHistory(gfx::FontFace face) {
    Scene s(face);
    auto& col = s.root.emplace<FlexBox>(Direction::Column);
    auto& roLine = col.emplace<LineEdit>("readonly");
    roLine.readOnly = true;
    auto& roText = col.emplace<TextEdit>("multiline");
    roText.readOnly = true;
    auto& pwLine = col.emplace<LineEdit>("secret");
    pwLine.passwordMode = true;
    auto& edLine = col.emplace<LineEdit>();
    ActionRegistry reg;
    int docUndo = 0, docRedo = 0;
    reg.registerAction({"undo", "Undo", {}, {}, Key::Z, window::ModCtrl, true, false, false,
                        [&] { ++docUndo; }});
    reg.registerAction({"redo", "Redo", {}, {}, Key::Z, window::ModCtrl | window::ModShift,
                        true, false, false, [&] { ++docRedo; }});
    reg.registerAction({"redoY", "RedoY", {}, {}, Key::Y, window::ModCtrl, true, false, false,
                        [&] { ++docRedo; }});
    reg.bindShortcuts(s.c, s.root);
    s.frame();

    s.c.focus(&roLine);
    s.key(Key::Z, window::ModCtrl);
    s.key(Key::Z, window::ModCtrl | window::ModShift);
    s.key(Key::Y, window::ModCtrl);
    check(docUndo == 1);
    check(docRedo == 2);

    s.c.focus(&roText);
    s.key(Key::Z, window::ModCtrl);
    s.key(Key::Z, window::ModCtrl | window::ModShift);
    s.key(Key::Y, window::ModCtrl);
    check(docUndo == 2);
    check(docRedo == 4);

    s.c.focus(&pwLine);
    s.key(Key::Z, window::ModCtrl);
    s.key(Key::Z, window::ModCtrl | window::ModShift);
    s.key(Key::Y, window::ModCtrl);
    pwLine.readOnly = true;
    s.key(Key::Z, window::ModCtrl);
    s.key(Key::Y, window::ModCtrl);
    check(docUndo == 2);
    check(docRedo == 4);

    s.c.focus(&edLine);
    edLine.insert("ab");
    s.key(Key::Z, window::ModCtrl);
    check(edLine.text().empty());
    s.key(Key::Z, window::ModCtrl | window::ModShift);
    check(edLine.text() == "ab");
    s.key(Key::Z, window::ModSuper);
    check(edLine.text().empty());
    s.key(Key::Y, window::ModSuper);
    check(edLine.text() == "ab");
    check(s.send(window::ImePreeditEvent{"xy", 0, 2}));
    s.key(Key::Z, window::ModCtrl);
    check(edLine.text() == "ab");
    s.key(Key::Escape);
    check(s.send(KeyEvent{Key::Z, 0, true, false, window::ModCtrl | window::ModAlt, "z"}));
    check(edLine.text() == "abz");
    check(docUndo == 2);
    check(docRedo == 4);
}

template <class Edit>
void verifyEditUndoRedoQueries(gfx::FontFace face) {
    static_assert(noexcept(std::declval<const Edit&>().canUndo()));
    static_assert(noexcept(std::declval<const Edit&>().canRedo()));
    Scene s(face);
    auto& empty = s.root.emplace<Edit>();
    check(!empty.canUndo());
    check(!empty.canRedo());

    auto& ed = s.root.emplace<Edit>("init");
    s.frame(260, 80);
    check(!ed.canUndo());
    check(!ed.canRedo());

    s.c.focus(&ed);
    check(s.send(window::TextInputEvent{"a"}));
    check(ed.text() == "inita");
    check(ed.canUndo());
    check(!ed.canRedo());

    ed.insert("b");
    check(ed.text() == "initab");
    check(ed.canUndo());
    check(!ed.canRedo());

    ed.undo();
    check(ed.text() == "inita");
    check(ed.canUndo());
    check(ed.canRedo());

    ed.undo();
    check(ed.text() == "init");
    check(!ed.canUndo());
    check(ed.canRedo());

    ed.redo();
    check(ed.text() == "inita");
    check(ed.canUndo());
    check(ed.canRedo());

    ed.readOnly = true;
    check(!ed.canUndo());
    check(!ed.canRedo());
    ed.readOnly = false;
    check(ed.canUndo());
    check(ed.canRedo());

    ed.redo();
    check(ed.text() == "initab");
    check(ed.canUndo());
    check(!ed.canRedo());

    ed.undo();
    check(ed.text() == "inita");
    check(ed.canUndo());
    check(ed.canRedo());

    ed.passwordMode = true;
    check(!ed.canUndo());
    check(!ed.canRedo());
    ed.insert("x");
    check(!ed.canUndo());
    check(!ed.canRedo());
    ed.passwordMode = false;
    check(!ed.canUndo());
    check(!ed.canRedo());

    ed.insert("1");
    ed.insert("2");
    ed.undo();
    check(ed.canUndo());
    check(ed.canRedo());
    ed.setText("reset");
    check(!ed.canUndo());
    check(!ed.canRedo());

    ed.insert("1");
    ed.insert("2");
    ed.undo();
    check(ed.text() == "reset1");
    check(ed.canUndo());
    check(ed.canRedo());
    ed.value = "external";
    check(!ed.canUndo());
    check(!ed.canRedo());

    ed.setText("abcd");
    ed.insert("e");
    ed.insert("f");
    ed.undo();
    check(ed.text() == "abcde");
    check(ed.canUndo());
    check(ed.canRedo());
    ed.value = "ABCDE";
    check(!ed.canUndo());
    check(!ed.canRedo());
    ed.undo();
    check(ed.text() == "ABCDE");
    check(!ed.canUndo());
    check(!ed.canRedo());
}

void lineEditAndTextEditCanUndoRedo(gfx::FontFace face) {
    verifyEditUndoRedoQueries<LineEdit>(face);
    verifyEditUndoRedoQueries<TextEdit>(face);
}

void cursorOverrideHonorsHideAndRestore(gfx::FontFace face) {
    Scene s(face);
    ImeSpyWindow win;
    s.c.window = &win;
    auto& btn = s.root.emplace<Button>("OK");
    s.frame(200, 80);
    s.send(PointerMoveEvent{btn.bounds.x + 4.f, btn.bounds.y + 4.f});
    check(win.lastCursor == window::CursorShape::Pointer);
    s.c.setCursorOverride(window::CursorShape::Hidden);
    check(s.c.cursorOverride() == window::CursorShape::Hidden);
    check(win.lastCursor == window::CursorShape::Hidden);
    s.send(PointerMoveEvent{btn.bounds.x + 8.f, btn.bounds.y + 4.f});
    check(win.lastCursor == window::CursorShape::Hidden);
    s.c.setCursorOverride(std::nullopt);
    check(!s.c.cursorOverride().has_value());
    check(win.lastCursor == window::CursorShape::Pointer);
    s.c.window = nullptr;
}
} // namespace

int main() {
    try {
        auto face = gfx::FontFace::loadFile(NUSKI_TEST_FONT);
        check(face.has_value());
        cacheRotation();
        spriteCacheEvictions();
        for (auto test : {flex, gridAndStack, focusAndLifetime, choices, edit, multiline, scroll, listModes,
                          drag, overlays, kit, render, tooltipRegressions, overlayAndSaveBar, buttonFeedback,
                          selectionContrast, segmentFeedback, clearableEdit, railFeedback, listFeedback,
                          listMetrics, noMissingGlyphTofu, reversedDestruction, saveBarAccessors,
                          steadyStateCaches, layoutConstraintsAndInsets, gridAndOverlayCaching,
                          animatorStepInvariance, animatorSpringAndLifecycle, scrollHorizontalAndKeys,
                          virtualListRangeAndOverlay, editRedoKerningAndIme, editWordsClicksAndPages,
                          editCoalesceReadOnlyPassword, fontCollectionAndMetadata, richTextCodeFont,
                          richTextFragmentWidths, hitTestBinarySearch,
                          paragraphWrapAndHitTest, labelWordWrapRender, asciiHighGlyphAndCrossFaceKerning,
                          clusterFallbackCacheAndGlyphPrims, wrapRegressions,
                          labelWrapSanitizeAndTrailing, wrapSoftHyphenLinear, labelWrapMaxWidthClamp,
                          directGlyphFallbackInvalidatesCache, fontCollectionMutationsAndReplacement,
                          labelWrapAvailWidthClamp, wrapMixedInvisiblePrefixEmergency,
                          sharedAtlasRetention, glyphHitEviction, cachePageEvictions, mixedDrawTags,
                          glyphAtlasFlatTableAndFallback, incrementalFrameChanges, retainedWarmReplayAndFlexScratch,
                          retainedLayoutFieldMutations, retainedPaintAndStateMutations,
                          retainedContextAtlasAndSubclassSoundness,
                          retainedAtlasExhaustionAndMissingGlyphReplay,
                          retainedFocusBlurAndSameAtlasInvalidation, retainedAuxiliaryFieldMutations,
                          retainedMidFrameAtlasEviction, retainedNoPrematureFocusScopeAndBudget,
                          retainedEllipsizeWidthBitsAndTextCacheGeneration,
                          pointerVsKeyboardFocusVisible, retainedFocusVisibility, buttonFocusAndPolicies,
                          navigationModality, barAndMenuFocus, menuFocusOverrides, menuScrubbing,
                          menuPressSwitch, menuSkipDisabled, menuReplaceSubmenu, menuToggleSubmenu,
                          menuOutsideClick, menuLateDismissal, menuModalBarrier, menuKeyboardCue,
                          submenuReturnCue, comboPress,
                          framedDialog, dialogArrangeChrome, dialogInitialFocus,
                          containerFocusPolicy, splitterDividerFocus, retainedFocusFields,
                          selectedGhostFeedback, darkDialogBands, paletteFocusContrast, overlayShadowAndScrim,
                          dialogWrappedBodyHeight, modalKeyClampAndEscape, modalReparentDoesNotLeakKey,
                          submenuPopulateAndBindIdempotency, crossRegistryBindAndDirectMenuPopulate,
                          crossRegistryMenuSwap, popupMenuDismissalAndLifetimeGuards,
                          buttonBindSyncPaintReset, popupMenuDisabledRowClickWhileSubmenuOpen,
                          toolbarReentrantSetRegistryPreservesIcon,
                          checkableSubmenuSyncRenderDeliversTriggered,
                          popupMenuPopulateSnapshotsIds,
                          submenuDismissSyncDestroyDeliversParentTriggered,
                          popupMenuAtomicSyncBeforeSyncPaint,
                          sharedButtonAndPopupMenuSyncBeforePaint,
                          modalConsumedEscapeSelfDestroyKeepsModalOpen,
                          undoStackReentrantTriggerDuringBindDoesNotRunOldRedo,
                          coveredSubmenuPreservedAcrossModalAndRepopulate,
                          popupMenuReusePreservesNodeIds, toolbarResetAndGlyphSync,
                          undoStackMultiRegistryOwnership, undoStackReentrantBind,
                          undoStackReentrantPushAndDestroy, undoStackReentrantUndoAndOverlap,
                          popupMenuRepopulateCancelsPressedManagedRow,
                          popupMenuSyncRenderInSubmenuTriggeredKeepsParentAlive,
                          popupMenuExternalTakeDropsStaleMetadata,
                          popupMenuExternalTakeRemapsHighlight,
                          popupMenuHighlightAfterExternalTake,
                          popupMenuExternalTakeAddReorder,
                          popupMenuThrowingTriggeredStillDefersRetirement,
                          popupMenuParentDismissFlushKeepsTriggeredAlive,
                          popupMenuRepopulateInTriggeredDefersRowRetirement,
                          popupMenuSubmenuPopulateTakeDoesNotMisattribute,
                          popupMenuDetachedRepopulateReattachCancelsCapture,
                          popupMenuTakeOpenSubmenuRowStillClosesSubmenu,
                          popupMenuDeferredHoverTracksRowNodeId,
                          popupMenuNestedBucketScopeRestoresOuterBucket,
                          popupMenuOutermostBucketSurvivesNestedDismissFlush,
                          popupMenuManagedRepopulateDoesNotCancelManualItemPress,
                          undoStackBindAndSyncPairAreAtomic,
                          undoStackSupersededRedoSkipsStaleNotification,
                          lineEditReadOnlyAndPasswordHistory,
                          lineEditAndTextEditCanUndoRedo,
                          cursorOverrideHonorsHideAndRestore})
            test(*face);
    } catch (const std::exception& e) {
        std::cerr << "test_ui failed at " << e.what() << '\n';
        return 1;
    }
    return 0;
}
