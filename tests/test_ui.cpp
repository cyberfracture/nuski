#include <nuski/ui/kit.h>
#include <nuski/ui/overlays.h>
#include <nuski/ui/text_controls.h>
#include <nuski/ui/virtual_list.h>
#include <nuski/gfx/software_backend.h>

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
    auto& box = s.root.emplace<FlexBox>(Direction::Row, 10, 5);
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
                                         5);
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
    auto& col = s.root.emplace<FlexBox>(Direction::Column, 4);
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
    auto& col = row.emplace<FlexBox>(Direction::Column, 10, 8);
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
    for (float width : {1200, 900, 600, 590})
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
    auto& col = s.root.emplace<FlexBox>(Direction::Column, 4, 6);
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
    column.emplace<ToolButton>("+", "Add").states.checked = true;
    for (auto theme : {Theme::Daylight, Theme::Midnight, Theme::SolarizedDark}) {
        s.c.theme = themeTokens(theme);
        s.frame();
        check(hasColorRect(s.list, s.c.theme.selection));
        size_t glyphs = 0;
        for (const auto& p : s.list.prims()) {
            if (p.kind != uint8_t(gfx::PrimKind::GlyphMask)) continue;
            ++glyphs;
            auto ink = Color::fromPremultipliedRgba8(p.fill_rgba);
            check(contrast(ink, s.c.theme.selection) >= 4.5);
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
    auto& col = s.root.emplace<FlexBox>(Direction::Column, 0, 0);
    auto& sc = col.emplace<ScrollArea>();
    sc.flexGrow = 1;
    sc.overlayScrollbar = true;
    auto& box = sc.emplace<FlexBox>(Direction::Column, 4, 4);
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
    auto& col = s.root.emplace<FlexBox>(Direction::Column, 6, 6);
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
} // namespace

int main() {
    try {
        auto face = gfx::FontFace::loadFile(NUSKI_TEST_FONT);
        check(face.has_value());
        for (auto test : {flex, gridAndStack, focusAndLifetime, choices, edit, multiline, scroll, listModes,
                          drag, overlays, kit, render, tooltipRegressions, overlayAndSaveBar, buttonFeedback,
                          selectionContrast, segmentFeedback, clearableEdit, railFeedback, listFeedback,
                          listMetrics, noMissingGlyphTofu})
            test(*face);
    } catch (const std::exception& e) {
        std::cerr << "test_ui failed at " << e.what() << '\n';
        return 1;
    }
    return 0;
}
