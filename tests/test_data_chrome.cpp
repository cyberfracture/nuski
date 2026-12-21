// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/agent/agent_bridge.h>
#include <nuski/agent/audits.h>
#include <nuski/core/event_loop.h>
#include <nuski/ui/a11y_observer.h>
#include <nuski/ui/app_chrome.h>
#include <nuski/ui/data_views.h>
#include <nuski/ui/desktop_controls.h>
#include <nuski/ui/rich_controls.h>
#include <nuski/ui/scroll_area.h>
#include <nuski/ui/text_controls.h>

#include <array>
#include <cmath>
#include <iostream>
#include <source_location>
#include <string>
#include <vector>

using namespace nuski;
using namespace nuski::ui;

namespace {

void check(bool ok, std::source_location at = std::source_location::current()) {
    if (!ok) {
        throw std::runtime_error(std::string(at.file_name()) + ":" + std::to_string(at.line()));
    }
}

struct Scene {
    HeadlessEventLoop loop;
    gfx::DrawList list;
    UiContext c;
    OverlayStack root;

    explicit Scene(gfx::FontFace face, Theme theme = Theme::Daylight)
        : c(std::move(face), themeTokens(theme), &loop) {
        root.role = SemanticRole::Window;
        root.semanticId = "root";
    }

    void frame(float w = 800.f, float h = 600.f, float scale = 1.f) {
        c.RenderFrame(root, list, w, h, scale);
    }

    bool send(const window::InputEvent& e) { return c.dispatch(root, e); }
    bool sendPlatform(const window::PlatformEvent& e) { return c.dispatch(root, e); }

    void key(Key k, std::uint8_t mods = window::ModNone) {
        KeyEvent e;
        e.key = k;
        e.mods = mods;
        e.pressed = true;
        check(send(e));
    }

    void click(float x, float y, std::uint8_t count = 1) {
        send(PointerButtonEvent{x, y, MouseButton::Left, true, window::ModNone, count});
        send(PointerButtonEvent{x, y, MouseButton::Left, false, window::ModNone, count});
    }

    void click(const Widget& w, std::uint8_t count = 1) {
        auto b = w.bounds;
        click(b.x + b.width * 0.5f, b.y + b.height * 0.5f, count);
    }
};

void testTableViewVirtualAndSort(gfx::FontFace face) {
    Scene s(face);
    auto& table = s.root.emplace<TableView>();
    table.semanticId = "data/table";
    table.setColumns({
        {"id", "ID", 100.f, 60.f, true, true},
        {"name", "Name", 180.f, 80.f, true, true},
        {"region", "Region", 160.f, 70.f, true, true},
        {"status", "Status", 140.f, 70.f, false, true},
    });
    constexpr std::size_t kRows = 100000;
    std::size_t providerCalls = 0;
    table.setVirtualModel(kRows, [&](std::size_t row, std::size_t col) {
        ++providerCalls;
        return "R" + std::to_string(row) + "C" + std::to_string(col);
    });
    s.frame(340.f, 260.f);

    check(table.role == SemanticRole::Table);
    check(table.states.focusable);
    check(table.rowCount() == kRows);

    auto [rLo, rHi] = table.visibleRowRange();
    auto [cLo, cHi] = table.visibleColumnRange();
    check(rLo == 0);
    check(rHi > 0);
    check(rHi <= 10);
    check(cLo == 0);
    check(cHi < 4);
    check(providerCalls > 0);
    check(providerCalls == (rHi - rLo) * (cHi - cLo));
    check(providerCalls <= 30);

    std::vector<std::pair<std::size_t, SortOrder>> sorts;
    auto sortConn = table.sortChanged.connect(
        [&](std::size_t col, SortOrder ord) { sorts.emplace_back(col, ord); });
    RectF hdr1 = table.headerCellBounds(1);
    s.click(hdr1.x + 20.f, hdr1.y + 16.f);
    check(table.sortColumn() == 1);
    check(table.sortOrder() == SortOrder::Ascending);
    s.frame(340.f, 260.f);
    s.click(hdr1.x + 20.f, hdr1.y + 16.f);
    check(table.sortOrder() == SortOrder::Descending);
    s.click(hdr1.x + 20.f, hdr1.y + 16.f);
    check(table.sortOrder() == SortOrder::None);
    check(sorts.size() == 3);
}

void testTableViewResizeKeysScroll(gfx::FontFace face) {
    Scene s(face);
    auto& table = s.root.emplace<TableView>();
    table.semanticId = "data/table2";
    table.setColumns({
        {"k0", "Alpha", 120.f, 60.f, true, true},
        {"k1", "Beta", 140.f, 60.f, true, true},
    });
    std::vector<std::vector<std::string>> rows;
    for (int i = 0; i < 40; ++i) {
        rows.push_back({"A" + std::to_string(i), "B" + std::to_string(i)});
    }
    table.setRows(std::move(rows));
    s.frame(200.f, 160.f);

    RectF handle0 = table.resizeHandleBounds(0);
    float handleX = handle0.x + handle0.width * 0.5f;
    float hdrY = table.bounds.y + 16.f;
    s.send(PointerMoveEvent{handleX, hdrY});
    check(table.cursorShape() == window::CursorShape::ResizeEW);
    s.send(PointerButtonEvent{handleX, hdrY, MouseButton::Left, true});
    s.send(PointerMoveEvent{handleX + 40.f, hdrY});
    s.send(PointerButtonEvent{handleX + 40.f, hdrY, MouseButton::Left, false});
    check(std::abs(table.columns()[0].width - 160.f) < 1.f);

    RectF handle0After = table.resizeHandleBounds(0);
    float handleX2 = handle0After.x + handle0After.width * 0.5f;
    s.send(PointerButtonEvent{handleX2, hdrY, MouseButton::Left, true});
    s.send(PointerMoveEvent{table.bounds.x + 10.f, hdrY});
    s.send(PointerButtonEvent{table.bounds.x + 10.f, hdrY, MouseButton::Left, false});
    check(table.columns()[0].width == 60.f);

    std::size_t activated = TableView::kNone;
    auto actConn = table.rowActivated.connect([&](std::size_t r) { activated = r; });
    s.c.focus(&table);
    s.key(Key::Down);
    check(table.selectedRow() == 0);
    s.key(Key::Down);
    check(table.selectedRow() == 1);
    s.key(Key::PageDown);
    check(table.selectedRow() > 1);
    s.key(Key::End);
    check(table.selectedRow() == 39);
    s.key(Key::Home);
    check(table.selectedRow() == 0);
    s.key(Key::Return);
    check(activated == 0);

    check(table.canConsumeScroll(0.f, 32.f));
    check(!table.canConsumeScroll(0.f, -32.f));
    check(s.send(ScrollEvent{50.f, 80.f, 0.f, 64.f}));
    check(table.scrollY() > 0.f);
    check(table.canConsumeScroll(0.f, -32.f));
}

void testTreeView(gfx::FontFace face) {
    Scene s(face);
    auto& tree = s.root.emplace<TreeView>();
    tree.semanticId = "nav/tree";
    tree.setRoots({
        {"src", "src", "dir", {{"main", "main.cpp", "2KB", {}, false}, {"ui", "ui.cpp", "4KB", {}, false}}, false},
        {"tests", "tests", "dir", {{"t1", "test.cpp", "1KB", {}, false}}, true},
    });
    s.frame(260.f, 90.f);

    check(tree.role == SemanticRole::Tree);
    check(tree.visibleRowCount() == 3);
    check(!tree.isExpanded("src"));
    check(tree.isExpanded("tests"));

    RectF chev0 = tree.chevronBounds(0);
    s.click(chev0.x + chev0.width * 0.5f, chev0.y + chev0.height * 0.5f);
    check(tree.isExpanded("src"));
    check(tree.visibleRowCount() == 5);
    check(tree.selectedId() == "src");

    std::string activatedId;
    auto actConn = tree.activated.connect([&](std::string id) { activatedId = std::move(id); });
    s.c.focus(&tree);
    s.key(Key::Right);
    check(tree.selectedId() == "main");
    s.key(Key::Return);
    check(activatedId == "main");
    s.key(Key::Left);
    check(tree.selectedId() == "src");
    s.key(Key::Left);
    check(!tree.isExpanded("src"));
    s.key(Key::Right);
    check(tree.isExpanded("src"));
    s.key(Key::End);
    check(tree.selectedId() == "t1");
    s.key(Key::Home);
    check(tree.selectedId() == "src");

    check(tree.canConsumeScroll(0.f, 30.f));
    check(s.send(ScrollEvent{50.f, 40.f, 0.f, 30.f}));
    check(tree.scrollY() > 0.f);
}

void testActionRegistryMenuToolStatus(gfx::FontFace face) {
    Scene s(face);
    ActionRegistry reg;
    int saveCount = 0;
    int toggleCount = 0;
    reg.registerAction({"file.save", "Save File", "Ctrl+S", std::string(icons::download),
                        Key::S, window::ModCtrl, true, false, false, [&] { ++saveCount; }});
    reg.registerAction({"view.wrap", "Word Wrap", "Alt+W", std::string(icons::refresh),
                        Key::W, window::ModAlt, true, true, false, [&] { ++toggleCount; }});
    reg.bindShortcuts(s.c);

    auto& col = s.root.emplace<FlexBox>(Direction::Column, 4.f, 4.f);
    auto& menuBar = col.emplace<MenuBar>(&reg);
    menuBar.semanticId = "app/menubar";
    auto& fileBtn = menuBar.addMenu("file", "File", {"file.save", "", "view.wrap"});

    auto& toolBar = col.emplace<ToolBar>(&reg);
    toolBar.semanticId = "app/toolbar";
    auto& saveTool = toolBar.addAction("file.save");
    toolBar.addSeparator();
    auto& wrapTool = toolBar.addAction("view.wrap");

    auto& statusBar = col.emplace<StatusBar>();
    statusBar.semanticId = "app/statusbar";
    statusBar.setSegment("mode", "Normal", false);
    statusBar.setSegment("enc", "UTF-8", true);
    s.frame(500.f, 240.f);

    check(menuBar.role == SemanticRole::MenuBar);
    check(toolBar.role == SemanticRole::ToolBar);
    check(statusBar.role == SemanticRole::StatusBar);
    check(saveTool.bounds.width >= 28.f);
    check(saveTool.bounds.height >= 28.f);
    check(statusBar.segmentText("mode") == "Normal");
    check(statusBar.segmentText("enc") == "UTF-8");

    s.key(Key::S, window::ModCtrl);
    check(saveCount == 1);

    s.click(wrapTool);
    check(toggleCount == 1);
    check(reg.find("view.wrap")->checked);
    check(wrapTool.states.checked);

    s.click(fileBtn);
    check(s.root.top() != nullptr);
    s.frame(500.f, 240.f);
    const auto& save = *s.root.top()->children().front();
    check(save.accessibleName == "Save File");
    check(save.semanticDescription() == "Ctrl+S");
    check(!save.states.selected);
    s.key(Key::Down);
    s.key(Key::Return);
    check(saveCount == 2);
    check(s.root.top() == nullptr);

    reg.setEnabled("file.save", false);
    check(!saveTool.states.enabled);
    statusBar.setSegment("mode", "Insert", false);
    check(statusBar.segmentText("mode") == "Insert");
    check(statusBar.removeSegment("enc"));
    check(statusBar.segmentText("enc").empty());
}

void testFuzzyAndCommandPalette(gfx::FontFace face) {
    auto emptyScore = fuzzyScore("", "Anything");
    check(emptyScore.has_value());
    check(*emptyScore == 0);
    auto subScore = fuzzyScore("sf", "Save File");
    check(subScore.has_value());
    auto exactScore = fuzzyScore("save", "Save");
    auto longerScore = fuzzyScore("save", "Save All Open Buffers");
    check(exactScore.has_value());
    check(longerScore.has_value());
    check(*exactScore > *longerScore);
    check(!fuzzyScore("zzz", "Save File").has_value());

    Scene s(face);
    ActionRegistry reg;
    std::string lastRan;
    reg.registerAction({"cmd.save", "Save File", "Ctrl+S", {}, Key::Unknown, 0, true, false, false,
                        [&] { lastRan = "cmd.save"; }});
    reg.registerAction({"cmd.open", "Open File", "Ctrl+O", {}, Key::Unknown, 0, true, false, false,
                        [&] { lastRan = "cmd.open"; }});
    reg.registerAction({"cmd.settings", "Open Settings", "Ctrl+,", {}, Key::Unknown, 0, true, false, false,
                        [&] { lastRan = "cmd.settings"; }});
    s.frame(640.f, 420.f);

    auto& pal = CommandPalette::open(reg, s.root, s.c);
    check(pal.role == SemanticRole::Dialog);
    check(s.root.top() == &pal);
    check(pal.matchCount() == 3);
    s.frame(640.f, 420.f);

    check(s.send(window::TextInputEvent{"open"}));
    check(pal.matchCount() == 2);
    s.key(Key::Down);
    check(pal.selectedIndex() == 1);
    s.key(Key::Return);
    check(lastRan == "cmd.settings");
    check(s.root.top() == nullptr);
    s.frame(640.f, 420.f);

    auto& pal2 = CommandPalette::open(reg, s.root, s.c);
    check(s.root.top() == &pal2);
    s.frame(640.f, 420.f);
    s.key(Key::Escape);
    check(s.root.top() == nullptr);
    check(lastRan == "cmd.settings");
}

void testRichTextAndSpinBox(gfx::FontFace face) {
    Scene s(face);
    auto& col = s.root.emplace<FlexBox>(Direction::Column, 10.f, 10.f);
    int linkClicks = 0;
    auto& rich = col.emplace<RichText>(std::vector<TextSpan>{
        {"See the ", false, false, false, false, std::nullopt, {}},
        {"API guide", true, false, true, false, std::nullopt, [&] { ++linkClicks; }},
        {" or run ", false, true, false, false, std::nullopt, {}},
        {"ctest --preset sanitize", false, false, false, true, std::nullopt, {}},
        {" for details.", false, false, false, false, std::nullopt, {}},
    });
    rich.semanticId = "doc/rich";
    rich.preferred.width = 210.f;

    auto& spin = col.emplace<SpinBox>(0.0, 20.0, 10.0, 0.5, 2);
    spin.semanticId = "cfg/spin";
    double lastSpin = -1.0;
    auto spinConn = spin.valueChanged.connect([&](double v) { lastSpin = v; });
    s.frame(320.f, 220.f);

    check(rich.role == SemanticRole::RichText);
    check(rich.lineCount() >= 2);
    RectF linkRect = rich.spanBounds(1);
    check(!linkRect.empty());
    s.send(PointerMoveEvent{linkRect.x + 6.f, linkRect.y + 6.f});
    check(rich.cursorShape() == window::CursorShape::Pointer);
    s.click(linkRect.x + 6.f, linkRect.y + 6.f);
    check(linkClicks == 1);
    RectF plainRect = rich.spanBounds(0);
    s.click(plainRect.x + 4.f, plainRect.y + 6.f);
    check(linkClicks == 1);

    check(spin.role == SemanticRole::SpinBox);
    check(spin.decrementBounds().width >= 24.f);
    check(spin.decrementBounds().height >= 24.f);
    check(spin.incrementBounds().width >= 24.f);
    check(spin.incrementBounds().height >= 24.f);
    check(static_cast<Widget&>(spin).value == "10.00");

    RectF inc = spin.incrementBounds();
    s.click(inc.x + inc.width * 0.5f, inc.y + inc.height * 0.5f);
    check(std::abs(spin.value() - 10.5) < 1e-6);
    check(std::abs(lastSpin - 10.5) < 1e-6);

    RectF dec = spin.decrementBounds();
    s.click(dec.x + dec.width * 0.5f, dec.y + dec.height * 0.5f);
    check(std::abs(spin.value() - 10.0) < 1e-6);

    s.c.focus(&spin);
    s.key(Key::PageUp);
    check(std::abs(spin.value() - 15.0) < 1e-6);
    s.key(Key::End);
    check(std::abs(spin.value() - 20.0) < 1e-6);
    check(!spin.canConsumeScroll(0.f, -12.f));
    check(spin.canConsumeScroll(0.f, 12.f));
    check(s.send(ScrollEvent{spin.bounds.x + 50.f, spin.bounds.y + 16.f, 0.f, 12.f}));
    check(std::abs(spin.value() - 19.5) < 1e-6);
    s.key(Key::Home);
    check(std::abs(spin.value() - 0.0) < 1e-6);
}

void testBadgeBreadcrumbAccordion(gfx::FontFace face) {
    const std::array<Theme, 8> themes{
        Theme::Midnight, Theme::Graphite, Theme::Nord, Theme::SolarizedDark,
        Theme::Daylight, Theme::Paper,    Theme::Sage, Theme::Amber,
    };
    for (Theme theme : themes) {
        Scene s(face, theme);
        auto& row = s.root.emplace<FlexBox>(Direction::Row, 8.f, 10.f);
        row.align = Align::Center;
        row.emplace<Badge>("Neutral", BadgeTone::Neutral).semanticId = "b/neutral";
        row.emplace<Badge>("Accent", BadgeTone::Accent).semanticId = "b/accent";
        row.emplace<Badge>("Success", BadgeTone::Success).semanticId = "b/success";
        row.emplace<Badge>("Warning", BadgeTone::Warning).semanticId = "b/warning";
        row.emplace<Badge>("Danger", BadgeTone::Danger).semanticId = "b/danger";
        s.frame(500.f, 60.f);
        auto report = agent::runAudits(s.root, s.c, s.list);
        check(report.passed);
    }

    Scene s(face);
    auto& col = s.root.emplace<FlexBox>(Direction::Column, 10.f, 10.f);
    auto& crumbs = col.emplace<Breadcrumb>();
    crumbs.semanticId = "nav/crumbs";
    crumbs.setItems({"Home", "Projects", "Nuski"});
    std::size_t clickedCrumb = 999;
    auto crumbConn = crumbs.itemClicked.connect([&](std::size_t idx) { clickedCrumb = idx; });

    auto& acc = col.emplace<Accordion>();
    acc.semanticId = "panel/acc";
    auto content0 = std::make_unique<Label>("Section zero body");
    auto* content0Ptr = content0.get();
    auto& hdr0 = acc.addSection("General", std::move(content0), false);
    auto content1 = std::make_unique<Label>("Section one body");
    auto* content1Ptr = content1.get();
    acc.addSection("Advanced", std::move(content1), true);
    std::pair<std::size_t, bool> lastToggle{999, false};
    auto accConn = acc.sectionToggled.connect([&](std::size_t idx, bool exp) {
        lastToggle = {idx, exp};
    });
    s.frame(400.f, 260.f);

    check(crumbs.role == SemanticRole::Breadcrumb);
    auto* item1 = crumbs.find("nav/crumbs/item_1");
    check(item1 != nullptr);
    s.click(*item1);
    check(clickedCrumb == 1);

    check(!acc.isExpanded(0));
    check(!content0Ptr->visible);
    check(acc.isExpanded(1));
    check(content1Ptr->visible);
    s.click(hdr0);
    check(acc.isExpanded(0));
    check(content0Ptr->visible);
    check(lastToggle.first == 0);
    check(lastToggle.second);
}

bool containsKind(const std::vector<A11yUpdate>& list, A11yUpdateKind kind, std::string_view id = {}) {
    for (const auto& u : list) {
        if (u.kind != kind) continue;
        if (id.empty() || u.semanticId == id) return true;
    }
    return false;
}

void testA11yObserverAndToastLive(gfx::FontFace face) {
    UiContext c(face);
    FlexBox root(Direction::Column, 6.f, 6.f);
    root.semanticId = "r";
    auto& lbl = root.emplace<Label>("Hello");
    lbl.semanticId = "r/lbl";
    auto& btn = root.emplace<Button>("Go");
    btn.semanticId = "r/btn";
    gfx::DrawList dl;

    check(c.accessibilityObserver() == nullptr);
    c.announce("Ignored while detached", "Secret detail", true);
    c.RenderFrame(root, dl, 300.f, 120.f);
    c.RenderFrame(root, dl, 300.f, 120.f);
    check(c.retainedHits == 1);

    BufferedA11yObserver obs;
    c.setAccessibilityObserver(&obs);
    c.RenderFrame(root, dl, 300.f, 120.f);
    auto initUpdates = obs.drain();
    check(containsKind(initUpdates, A11yUpdateKind::Created, "r/lbl"));
    check(containsKind(initUpdates, A11yUpdateKind::Created, "r/btn"));

    // Retained hit still flushes queued announcements!
    std::uint64_t hitsBefore = c.retainedHits;
    c.announce("Retained live message", "Extra detail", true);
    c.RenderFrame(root, dl, 300.f, 120.f);
    check(c.retainedHits > hitsBefore);
    auto retainedUpdates = obs.drain();
    check(containsKind(retainedUpdates, A11yUpdateKind::Announcement));
    check(retainedUpdates.front().name == "Retained live message");
    check(retainedUpdates.front().value == "Extra detail");
    check(retainedUpdates.front().polite);

    lbl.accessibleName = "World";
    btn.value = "v1";
    btn.preferred.height = 48.f;
    c.focus(&btn);
    c.RenderFrame(root, dl, 300.f, 120.f);
    auto diffs = obs.drain();
    check(containsKind(diffs, A11yUpdateKind::NameChanged, "r/lbl"));
    check(containsKind(diffs, A11yUpdateKind::ValueChanged, "r/btn"));
    check(containsKind(diffs, A11yUpdateKind::StateChanged, "r/btn"));
    check(containsKind(diffs, A11yUpdateKind::BoundsChanged, "r/btn"));
    check(containsKind(diffs, A11yUpdateKind::FocusChanged, "r/btn"));

    lbl.visible = false;
    c.RenderFrame(root, dl, 300.f, 120.f);
    auto removed = obs.drain();
    check(containsKind(removed, A11yUpdateKind::Removed, "r/lbl"));

    auto& toasts = root.emplace<ToastHost>();
    toasts.semanticId = "r/toasts";
    toasts.reducedMotion = true;
    c.RenderFrame(root, dl, 400.f, 200.f);
    obs.drain();
    toasts.show("Saved", "File written", 0, ToastSeverity::Success);
    toasts.show("Crash", "Disk full", 0, ToastSeverity::Error);
    c.RenderFrame(root, dl, 400.f, 200.f);
    auto live = obs.drain();
    bool sawPolite = false;
    bool sawAssertive = false;
    for (const auto& u : live) {
        if (u.kind != A11yUpdateKind::Announcement) continue;
        if (u.polite) {
            check(u.name == "Saved");
            check(u.value == "File written");
            sawPolite = true;
        } else {
            check(u.name == "Crash");
            check(u.value == "Disk full");
            sawAssertive = true;
        }
    }
    check(sawPolite);
    check(sawAssertive);
    c.setAccessibilityObserver(nullptr);
}

void testEmptyPastePreservesSelection(gfx::FontFace face) {
    Scene s(face);
    auto& col = s.root.emplace<FlexBox>(Direction::Column, 6.f);
    auto& line = col.emplace<LineEdit>("KeepMe");
    auto& area = col.emplace<TextEdit>("Multi\nLine");
    s.frame(260.f, 180.f);

    s.c.focus(&line);
    line.select(0, line.text().size());
    s.key(Key::V, window::ModCtrl);
    check(line.text() == "KeepMe");
    check(line.selectedText() == "KeepMe");

    s.c.focus(&area);
    area.select(0, 5);
    s.key(Key::V, window::ModCtrl);
    check(area.text() == "Multi\nLine");
    check(area.selectedText() == "Multi");

    s.c.copy("Replaced");
    s.c.focus(&line);
    s.key(Key::V, window::ModCtrl);
    check(line.text() == "Replaced");
}

class DropTarget final : public Widget {
public:
    bool consume{false};
    std::vector<std::string> dropped;

    bool onFileDrop(const window::FileDropEvent& e, UiContext&) override {
        dropped = e.paths;
        return consume;
    }
};

void testFileDropAndThemeChanged(gfx::FontFace face) {
    Scene s(face, Theme::Daylight);
    auto& parent = s.root.emplace<DropTarget>();
    parent.semanticId = "drop/parent";
    auto& child = parent.emplace<DropTarget>();
    child.semanticId = "drop/child";
    s.frame(200.f, 120.f);

    window::FileDropEvent drop{50.f, 50.f, {"/tmp/one.txt", "/tmp/two.txt"}};
    check(!s.sendPlatform(drop));
    check(child.dropped.size() == 2);
    check(parent.dropped.size() == 2);

    child.dropped.clear();
    parent.dropped.clear();
    parent.consume = true;
    check(s.sendPlatform(drop));
    check(child.dropped.size() == 2);
    check(parent.dropped.size() == 2);

    child.dropped.clear();
    parent.dropped.clear();
    child.consume = true;
    check(s.sendPlatform(drop));
    check(child.dropped.size() == 2);
    check(parent.dropped.empty());

    Color origWindow = s.c.theme.window;
    check(!s.c.followSystemTheme);
    check(!s.sendPlatform(window::ThemeChangedEvent{true, std::nullopt}));
    check(s.c.theme.window == origWindow);

    s.c.followSystemTheme = true;
    check(s.sendPlatform(window::ThemeChangedEvent{true, std::nullopt}));
    check(s.c.theme.window == themeTokens(Theme::Midnight).window);
    check(s.sendPlatform(window::ThemeChangedEvent{false, std::nullopt}));
    check(s.c.theme.window == themeTokens(Theme::Daylight).window);

    SystemPalette custom{true, Color{18, 24, 20}, Color{26, 36, 30},
                         Color{235, 245, 238}, Color{175, 195, 180}, Color{90, 200, 140}};
    ThemeTokens expected = themeTokensFromPalette(custom);
    check(s.sendPlatform(window::ThemeChangedEvent{true, custom}));
    check(s.c.theme.window == expected.window);
    check(s.c.theme.accent == expected.accent);
    check(s.c.theme.window != themeTokens(Theme::Midnight).window);
}

void buildAllNewWidgetsScene(OverlayStack& root, ActionRegistry& reg) {
    reg.registerAction({"act.refresh", "Refresh", "F5", std::string(icons::refresh),
                        Key::F5, window::ModNone, true, false, false, {}});
    reg.registerAction({"act.copy", "Copy", "Ctrl+C", std::string(icons::copy),
                        Key::C, window::ModCtrl, true, false, false, {}});
    reg.registerAction({"act.settings", "Settings", "Ctrl+,", std::string(icons::settings),
                        Key::Unknown, window::ModNone, true, true, true, {}});

    auto& page = root.emplace<FlexBox>(Direction::Column, 8.f, 10.f);
    page.semanticId = "scene/page";

    auto& menuBar = page.emplace<MenuBar>(&reg);
    menuBar.semanticId = "scene/menubar";
    menuBar.flexShrink = 0;
    menuBar.addMenu("file", "File", {"act.refresh", "act.copy"});
    menuBar.addMenu("view", "View", {"act.settings"});

    auto& toolBar = page.emplace<ToolBar>(&reg);
    toolBar.semanticId = "scene/toolbar";
    toolBar.flexShrink = 0;
    toolBar.addAction("act.refresh");
    toolBar.addAction("act.copy");
    toolBar.addSeparator();
    toolBar.addAction("act.settings");

    auto& crumbs = page.emplace<Breadcrumb>();
    crumbs.semanticId = "scene/crumbs";
    crumbs.flexShrink = 0;
    crumbs.setItems({"Workspace", "Analytics", "Overview"});

    auto& mid = page.emplace<FlexBox>(Direction::Row, 10.f);
    mid.semanticId = "scene/mid";
    mid.preferred.height = 200.f;
    mid.flexShrink = 0;

    auto& table = mid.emplace<TableView>();
    table.semanticId = "scene/table";
    table.flexGrow = 2.f;
    table.setColumns({{"id", "ID", 90.f}, {"name", "Service", 160.f}, {"state", "State", 120.f}});
    table.setRows({{"1", "Auth", "Healthy"}, {"2", "Billing", "Healthy"}, {"3", "Search", "Active"}});
    table.setSort(0, SortOrder::Ascending);
    table.selectRow(0);

    auto& tree = mid.emplace<TreeView>();
    tree.semanticId = "scene/tree";
    tree.flexGrow = 1.f;
    tree.preferred.width = 240.f;
    tree.setRoots({{"cluster", "Cluster", "prod", {{"node1", "Node 1", "ok", {}, false}}, true}});
    tree.selectId("node1");

    auto& ctrlRow = page.emplace<FlexBox>(Direction::Row, 10.f);
    ctrlRow.semanticId = "scene/controls";
    ctrlRow.align = Align::Center;
    ctrlRow.preferred.height = 36.f;
    ctrlRow.flexShrink = 0;
    auto& spin = ctrlRow.emplace<SpinBox>(0.0, 100.0, 42.0, 1.0, 0);
    spin.semanticId = "scene/spin";
    spin.flexShrink = 0;
    ctrlRow.emplace<Badge>("Neutral", BadgeTone::Neutral).semanticId = "scene/b0";
    ctrlRow.emplace<Badge>("Accent", BadgeTone::Accent).semanticId = "scene/b1";
    ctrlRow.emplace<Badge>("Success", BadgeTone::Success).semanticId = "scene/b2";
    ctrlRow.emplace<Badge>("Warning", BadgeTone::Warning).semanticId = "scene/b3";
    ctrlRow.emplace<Badge>("Danger", BadgeTone::Danger).semanticId = "scene/b4";

    auto& rich = page.emplace<RichText>(std::vector<TextSpan>{
        {"Status: ", false, false, false, false, std::nullopt, {}},
        {"all checks green", true, false, false, false, std::nullopt, {}},
        {" via ", false, false, false, false, std::nullopt, {}},
        {"runAudits()", false, false, false, true, std::nullopt, {}},
        {" - ", false, false, false, false, std::nullopt, {}},
        {"Docs", false, false, true, false, std::nullopt, [] {}},
    });
    rich.semanticId = "scene/rich";
    rich.flexShrink = 0;

    auto& acc = page.emplace<Accordion>();
    acc.semanticId = "scene/accordion";
    acc.flexShrink = 0;
    auto sec0 = std::make_unique<Label>("Expanded section details");
    sec0->semanticId = "scene/accordion/body0";
    acc.addSection("Summary", std::move(sec0), true);
    auto sec1 = std::make_unique<Label>("Hidden section details");
    sec1->semanticId = "scene/accordion/body1";
    acc.addSection("Diagnostics", std::move(sec1), false);

    auto& spacer = page.emplace<Widget>();
    spacer.flexGrow = 1.f;

    auto& statusBar = page.emplace<StatusBar>();
    statusBar.semanticId = "scene/statusbar";
    statusBar.flexShrink = 0;
    statusBar.setSegment("ready", "Ready", false);
    statusBar.setSegment("encoding", "UTF-8", true);
}

void testActionRegistrySafety(gfx::FontFace face) {
    ActionRegistry reg;
    int triggerCount = 0;
    reg.registerAction({"act.toggle", "Toggle", {}, {}, Key::Unknown, 0, true, true, false,
                        [&] { ++triggerCount; }});
    bool expanded = false;
    auto conn = reg.actionChanged.connect([&](std::string id) {
        if (expanded || id != "act.toggle") return;
        expanded = true;
        for (int i = 0; i < 32; ++i) {
            reg.registerAction({"extra." + std::to_string(i), "Extra", {}, {},
                                Key::Unknown, 0, true, false, false, {}});
        }
    });
    check(reg.trigger("act.toggle"));
    check(triggerCount == 1);
    check(reg.find("act.toggle")->checked);
    check(reg.all().size() == 33);

    Scene s(face);
    int ghostHits = 0;
    {
        ActionRegistry transient;
        transient.registerAction({"temp.run", "Temp", "Ctrl+G", {}, Key::G, window::ModCtrl,
                                  true, false, false, [&] { ++ghostHits; }});
        transient.bindShortcuts(s.c);
    }
    KeyEvent ev;
    ev.key = Key::G;
    ev.mods = window::ModCtrl;
    ev.pressed = true;
    s.send(ev);
    check(ghostHits == 0);
}

void testSubTargetMinSizes(gfx::FontFace face) {
    Scene s(face);
    auto& col = s.root.emplace<FlexBox>(Direction::Column, 8.f, 8.f);

    auto& tree = col.emplace<TreeView>();
    tree.preferred.height = 90.f;
    tree.setRoots({{"n0", "Root", "", {{"c0", "Child", "", {}, false}}, false}});

    auto& table = col.emplace<TableView>();
    table.preferred.height = 100.f;
    table.setColumns({{"a", "Alpha", 120.f, 60.f, true, true},
                      {"b", "Beta", 120.f, 60.f, true, true}});
    table.setRows({{"1", "2"}});

    int shortClicks = 0;
    auto& rich = col.emplace<RichText>(std::vector<TextSpan>{
        {"Go ", false, false, false, false, std::nullopt, {}},
        {"?", false, false, true, false, std::nullopt, [&] { ++shortClicks; }},
    });
    rich.preferred.width = 240.f;
    s.frame(320.f, 300.f);

    RectF chev = tree.chevronBounds(0);
    check(chev.width >= 24.f);
    check(chev.height >= 24.f);

    RectF rh = table.resizeHandleBounds(0);
    check(TableView::kResizeHandleHalfWidth * 2.f >= 24.f);
    check(rh.width >= 24.f);
    check(rh.height >= 24.f);

    RectF link = rich.spanBounds(1);
    check(link.width >= 24.f);
    check(link.height >= 24.f);
    s.click(link.x + link.width * 0.5f, link.y + link.height * 0.5f);
    check(shortClicks == 1);
}

void testCommandPaletteScrolledHoverClick(gfx::FontFace face) {
    Scene s(face);
    ActionRegistry reg;
    std::string executedId;
    for (int i = 0; i < 14; ++i) {
        std::string id = "cmd." + std::to_string(i);
        std::string label = "Command " + std::to_string(i);
        reg.registerAction({id, label, {}, {}, Key::Unknown, 0, true, false, false,
                            [&executedId, id] { executedId = id; }});
    }
    s.frame(640.f, 420.f);

    auto& pal = CommandPalette::open(reg, s.root, s.c);
    s.frame(640.f, 420.f);
    for (int i = 0; i < 10; ++i) s.key(Key::Down);
    check(pal.selectedIndex() == 10);
    s.frame(640.f, 420.f);

    Widget* results = pal.find("command_palette/results");
    check(results != nullptr);
    float hoverX = results->bounds.x + 24.f;
    float hoverY = results->bounds.y + 12.f;
    s.send(PointerMoveEvent{hoverX, hoverY});
    std::string hoveredId(pal.selectedActionId());
    check(!hoveredId.empty());
    check(hoveredId != "cmd.0");

    s.frame(640.f, 420.f);
    s.send(PointerMoveEvent{hoverX, hoverY});
    check(pal.selectedActionId() == hoveredId);

    s.click(hoverX, hoverY);
    check(executedId == hoveredId);
    check(s.root.top() == nullptr);
}

void testActionRegistryReentrantRegister() {
    ActionRegistry reg;
    int wave = 0;
    auto conn = reg.actionChanged.connect([&](std::string id) {
        if (id != "act.target" || wave >= 2) return;
        int curWave = wave++;
        std::string prefix = curWave == 0 ? "ins." : "upd.";
        for (int i = 0; i < 32; ++i) {
            reg.registerAction({prefix + std::to_string(i), "Burst", {}, {},
                                Key::Unknown, 0, true, false, false, {}});
        }
    });
    reg.registerAction({"act.target", "Initial", {}, {},
                        Key::Unknown, 0, true, false, false, {}});
    auto* inserted = reg.find("act.target");
    check(inserted != nullptr);
    check(inserted->id == "act.target");
    check(inserted->label == "Initial");

    reg.registerAction({"act.target", "Updated", {}, {},
                        Key::Unknown, 0, true, false, false, {}});
    auto* updated = reg.find("act.target");
    check(updated != nullptr);
    check(updated->id == "act.target");
    check(updated->label == "Updated");
    check(reg.all().size() == 65);
}

void testActionRegistryDestroyInSignal() {
    auto regInsert = std::make_unique<ActionRegistry>();
    int insertEvents = 0;
    auto connInsert = regInsert->actionChanged.connect([&](std::string id) {
        if (id != "act.insert") return;
        ++insertEvents;
        regInsert.reset();
    });
    regInsert->registerAction({"act.insert", "Insert", {}, {},
                               Key::Unknown, 0, true, false, false, {}});
    check(regInsert == nullptr);
    check(insertEvents == 1);

    auto regReplace = std::make_unique<ActionRegistry>();
    regReplace->registerAction({"act.replace", "Initial", {}, {},
                                Key::Unknown, 0, true, false, false, {}});
    int replaceEvents = 0;
    auto connReplace = regReplace->actionChanged.connect([&](std::string id) {
        if (id != "act.replace") return;
        ++replaceEvents;
        regReplace.reset();
    });
    regReplace->registerAction({"act.replace", "Replaced", {}, {},
                                Key::Unknown, 0, true, false, false, {}});
    check(regReplace == nullptr);
    check(replaceEvents == 1);
}

void testTableViewReentrantProviderAndRevision(gfx::FontFace face) {
    Scene s(face);
    auto& table = s.root.emplace<TableView>();
    table.semanticId = "reentrant/table";

    std::uint64_t rev = table.modelRevision();
    table.setColumns({{"c0", "Col0", 120.f}, {"c1", "Col1", 120.f}});
    check(table.modelRevision() > rev);
    rev = table.modelRevision();

    table.setRows({{"A0", "B0"}, {"A1", "B1"}});
    check(table.modelRevision() > rev);
    rev = table.modelRevision();

    table.setSort(0, SortOrder::Ascending);
    check(table.modelRevision() > rev);
    rev = table.modelRevision();

    s.frame(300.f, 160.f);
    RectF rh = table.resizeHandleBounds(0);
    float rx = rh.x + rh.width * 0.5f;
    float ry = rh.y + rh.height * 0.5f;
    s.send(PointerButtonEvent{rx, ry, MouseButton::Left, true});
    s.send(PointerMoveEvent{rx + 24.f, ry});
    s.send(PointerButtonEvent{rx + 24.f, ry, MouseButton::Left, false});
    check(table.modelRevision() > rev);
    rev = table.modelRevision();

    int clearCalls = 0;
    table.setVirtualModel(10, [&](std::size_t, std::size_t) -> std::string {
        ++clearCalls;
        table.setColumns({});
        return "mutated";
    });
    check(table.modelRevision() > rev);
    s.frame(300.f, 160.f);
    check(clearCalls == 1);
    check(table.columns().empty());

    table.setColumns({{"c0", "Col0", 120.f}, {"c1", "Col1", 120.f}});
    int replaceCalls = 0;
    std::string capturedPayload = "alive-until-return";
    table.setVirtualModel(4, [&, capturedPayload](std::size_t, std::size_t) -> std::string {
        ++replaceCalls;
        table.setVirtualModel(0, {});
        return capturedPayload;
    });
    s.frame(300.f, 160.f);
    check(replaceCalls == 1);
    check(table.rowCount() == 0);

    TreeView tree;
    std::uint64_t tRev = tree.modelRevision();
    tree.setRoots({{"r0", "Root", "", {{"c0", "Child", "", {}, false}}, false}});
    check(tree.modelRevision() > tRev);
    tRev = tree.modelRevision();
    check(tree.setExpanded("r0", true));
    check(tree.modelRevision() > tRev);
    tRev = tree.modelRevision();
    check(tree.toggleExpanded("r0"));
    check(tree.modelRevision() > tRev);
}

void testCommandPaletteKeyNavAndLifetime(gfx::FontFace face) {
    Scene s(face);
    ActionRegistry reg;
    for (int i = 0; i < 14; ++i) {
        std::string id = "cmd." + std::to_string(i);
        reg.registerAction({id, "Command " + std::to_string(i), {}, {},
                            Key::Unknown, 0, true, false, false, {}});
    }
    s.frame(640.f, 420.f);
    auto& pal = CommandPalette::open(reg, s.root, s.c);
    s.frame(640.f, 420.f);
    check(s.c.focused() == &pal.filter());

    s.key(Key::Down);
    check(pal.selectedIndex() == 1);
    s.key(Key::End);
    check(pal.selectedIndex() == 13);
    s.key(Key::Home);
    check(pal.selectedIndex() == 0);
    s.key(Key::PageDown);
    std::size_t afterPageDown = pal.selectedIndex();
    check(afterPageDown > 1 && afterPageDown < 13);
    s.key(Key::PageUp);
    check(pal.selectedIndex() == 0);

    check(s.send(window::TextInputEvent{"Command"}));
    check(pal.filter().cursor() == 7);
    s.key(Key::Home);
    check(pal.filter().cursor() == 0);
    s.key(Key::End);
    check(pal.filter().cursor() == 7);
    s.key(Key::End, window::ModCtrl);
    check(pal.selectedIndex() == pal.matchCount() - 1);
    s.key(Key::Home, window::ModCtrl);
    check(pal.selectedIndex() == 0);
    pal.dismiss(s.c);
    s.frame(640.f, 420.f);

    auto transientReg = std::make_unique<ActionRegistry>();
    int fired = 0;
    transientReg->registerAction({"cmd.boom", "Boom", {}, {}, Key::Unknown, 0,
                                  true, false, false, [&] { ++fired; }});
    auto& pal2 = CommandPalette::open(*transientReg, s.root, s.c);
    auto dismissConn = pal2.dismissed.connect([&] { transientReg.reset(); });
    s.frame(640.f, 420.f);
    s.key(Key::Return);
    check(transientReg == nullptr);
    check(fired == 0);
}

void testTableViewHeaderTargets240px(gfx::FontFace face) {
    Scene s(face);
    auto& table = s.root.emplace<TableView>();
    table.semanticId = "t240";
    table.setColumns({
        {"a", "Alpha", 120.f, 20.f, true, true},
        {"b", "Beta", 120.f, 20.f, true, true},
    });
    table.setRows({{"1", "2"}});
    s.frame(240.f, 120.f);

    check(table.columns()[0].minWidth >= 48.f);
    check(table.columns()[1].minWidth >= 48.f);
    for (std::size_t col = 0; col < 2; ++col) {
        RectF rh = table.resizeHandleBounds(col).intersected(table.clippedBounds);
        check(rh.width >= 24.f && rh.height >= 24.f);
        check(rh.x >= table.clippedBounds.x && rh.right() <= table.clippedBounds.right());
        RectF cell = table.headerCellBounds(col).intersected(table.clippedBounds);
        check(rh.x - cell.x >= 24.f && cell.height >= 24.f);
        s.send(PointerMoveEvent{rh.x + rh.width * 0.5f, rh.y + rh.height * 0.5f});
        check(table.cursorShape() == window::CursorShape::ResizeEW);
        s.click(cell.x + 12.f, cell.y + 16.f);
        check(table.sortColumn() == col && table.sortOrder() == SortOrder::Ascending);
    }

    table.setColumns({{"fixed", "Fixed", 10.f, 10.f, false, true}});
    check(table.columns()[0].minWidth >= 24.f);
    check(table.columns()[0].width >= 24.f);
}

void testA11yRoleChange(gfx::FontFace face) {
    UiContext c(face);
    FlexBox root(Direction::Column, 4.f, 4.f);
    root.semanticId = "rc";
    auto& morph = root.emplace<Label>("Morph");
    morph.semanticId = "rc/morph";
    gfx::DrawList dl;

    BufferedA11yObserver obs;
    c.addAccessibilityObserver(&obs);
    c.RenderFrame(root, dl, 240.f, 80.f);
    obs.drain();

    morph.role = SemanticRole::Button;
    c.RenderFrame(root, dl, 240.f, 80.f);
    auto diffs = obs.drain();
    std::size_t removedIdx = diffs.size();
    std::size_t createdIdx = diffs.size();
    for (std::size_t i = 0; i < diffs.size(); ++i) {
        if (diffs[i].semanticId != "rc/morph") continue;
        if (diffs[i].kind == A11yUpdateKind::Removed && diffs[i].role == SemanticRole::Label)
            removedIdx = i;
        if (diffs[i].kind == A11yUpdateKind::Created && diffs[i].role == SemanticRole::Button)
            createdIdx = i;
    }
    check(removedIdx < diffs.size());
    check(createdIdx < diffs.size());
    check(removedIdx < createdIdx);
    c.removeAccessibilityObserver(&obs);
    check(c.accessibilityObserver() == nullptr);
}

void testClippedVirtualization(gfx::FontFace face) {
    Scene s(face);
    auto& scroll = s.root.emplace<ScrollArea>();
    scroll.semanticId = "clip/scroll";
    auto& table = scroll.emplace<TableView>();
    table.semanticId = "clip/table";
    table.preferred.height = 3234.f;
    table.setColumns({{"c0", "Col 0", 140.f}, {"c1", "Col 1", 140.f}});
    std::size_t queries = 0;
    std::size_t minRow = 1000;
    std::size_t maxRow = 0;
    table.setVirtualModel(100, [&](std::size_t row, std::size_t col) {
        ++queries;
        minRow = std::min(minRow, row);
        maxRow = std::max(maxRow, row);
        return "R" + std::to_string(row) + ":" + std::to_string(col);
    });
    s.frame(340.f, 160.f);

    queries = 0;
    minRow = 1000;
    maxRow = 0;
    s.frame(340.f, 160.f);
    check(queries > 0);
    check(maxRow < 10);
    check(queries <= 20);

    scroll.scrollTo(640.f);
    queries = 0;
    minRow = 1000;
    maxRow = 0;
    s.frame(340.f, 160.f);
    check(queries > 0);
    check(minRow >= 15);
    check(maxRow <= 30);
    check(queries <= 20);

    Scene ts(face);
    auto& tscroll = ts.root.emplace<ScrollArea>();
    auto& tree = tscroll.emplace<TreeView>();
    std::vector<TreeView::Node> nodes;
    for (int i = 0; i < 60; ++i) {
        nodes.push_back({"n" + std::to_string(i), "Node " + std::to_string(i), {}, {}, false});
    }
    tree.setRoots(std::move(nodes));
    tree.preferred.height = 1800.f;
    ts.frame(300.f, 150.f);
    auto [lo, hi] = tree.visibleRange();
    check(hi > lo);
    check(hi - lo <= 7);
}

class CallbackA11yObserver final : public AccessibilityObserver {
public:
    std::function<void(const std::vector<A11yUpdate>&)> cb;
    int calls{0};

    void onUpdates(const std::vector<A11yUpdate>& updates) override {
        ++calls;
        if (cb) cb(updates);
    }
};

void testA11yObserverReentrantDestroy(gfx::FontFace face) {
    UiContext c(face);
    FlexBox root(Direction::Column, 4.f, 4.f);
    root.semanticId = "re";
    auto& lbl = root.emplace<Label>("Init");
    lbl.semanticId = "re/lbl";
    gfx::DrawList dl;

    CallbackA11yObserver obsA;
    auto obsB = std::make_unique<CallbackA11yObserver>();
    int bCalls = 0;
    obsB->cb = [&](const std::vector<A11yUpdate>&) { ++bCalls; };
    obsA.cb = [&](const std::vector<A11yUpdate>&) {
        if (!obsB) return;
        c.removeAccessibilityObserver(obsB.get());
        obsB.reset();
    };
    c.addAccessibilityObserver(&obsA);
    c.addAccessibilityObserver(obsB.get());
    c.RenderFrame(root, dl, 240.f, 80.f);
    check(obsA.calls == 1);
    check(obsB == nullptr);
    check(bCalls == 0);

    // Prime retained frame, attach obsC, then unregister & destroy obsC on retained frame.
    c.RenderFrame(root, dl, 240.f, 80.f);
    auto obsC = std::make_unique<CallbackA11yObserver>();
    int cCalls = 0;
    obsC->cb = [&](const std::vector<A11yUpdate>&) { ++cCalls; };
    obsA.cb = {};
    c.addAccessibilityObserver(obsC.get());
    c.RenderFrame(root, dl, 240.f, 80.f);
    check(cCalls == 1);

    std::uint64_t hitsBefore = c.retainedHits;
    obsA.cb = [&](const std::vector<A11yUpdate>&) {
        if (!obsC) return;
        c.removeAccessibilityObserver(obsC.get());
        obsC.reset();
    };
    c.announce("Retained event", "detail", true);
    c.RenderFrame(root, dl, 240.f, 80.f);
    check(c.retainedHits > hitsBefore);
    check(obsC == nullptr);
    check(cCalls == 1);

    // Expired observer destroyed without explicit removal is pruned safely.
    auto obsD = std::make_unique<CallbackA11yObserver>();
    c.addAccessibilityObserver(obsD.get());
    obsD.reset();
    lbl.accessibleName = "AfterD";
    c.RenderFrame(root, dl, 240.f, 80.f);
    c.removeAccessibilityObserver(&obsA);
    check(c.accessibilityObserver() == nullptr);
}

void testA11yBufferedOverflowAndResync(gfx::FontFace face) {
    UiContext c(face);
    FlexBox root(Direction::Column, 4.f, 4.f);
    root.semanticId = "ov";
    auto& l0 = root.emplace<Label>("L0");
    l0.semanticId = "ov/l0";
    auto& l1 = root.emplace<Label>("L1");
    l1.semanticId = "ov/l1";
    gfx::DrawList dl;

    BufferedA11yObserver obs(3);
    c.addAccessibilityObserver(&obs);
    c.RenderFrame(root, dl, 240.f, 120.f);
    check(!obs.overflowed());
    check(!obs.takeOverflowed());
    check(obs.drain().size() == 3);

    l0.accessibleName = "L0b";
    l1.accessibleName = "L1b";
    c.announce("A1", "d1", true);
    c.announce("A2", "d2", true);
    c.RenderFrame(root, dl, 240.f, 120.f);
    check(obs.overflowed());
    check(obs.takeOverflowed());
    check(!obs.takeOverflowed());
    check(obs.drain().size() == 3);

    // Recover full snapshot via requestA11yResync() even on an unchanged retained frame.
    c.requestA11yResync();
    c.RenderFrame(root, dl, 240.f, 120.f);
    check(!obs.overflowed());
    auto recovered = obs.drain();
    check(containsKind(recovered, A11yUpdateKind::Created, "ov"));
    check(containsKind(recovered, A11yUpdateKind::Created, "ov/l0"));
    check(containsKind(recovered, A11yUpdateKind::Created, "ov/l1"));
    c.removeAccessibilityObserver(&obs);
}

void testSharedRegistryLifetime(gfx::FontFace face) {
    Scene s(face);
    auto reg = std::make_unique<ActionRegistry>();
    int runs = 0;
    reg->registerAction({"act.run", "Run", "Ctrl+R", std::string(icons::refresh),
                         Key::Unknown, 0, true, false, false, [&] { ++runs; }});

    auto& col = s.root.emplace<FlexBox>(Direction::Column, 4.f);
    auto& menuBar = col.emplace<MenuBar>(reg.get());
    auto& menuBtn = menuBar.addMenu("file", "File", {"act.run"});
    auto& toolBar = col.emplace<ToolBar>(reg.get());
    auto& toolBtn = toolBar.addAction("act.run");
    s.frame(500.f, 320.f);

    auto& pal = CommandPalette::open(*reg, s.root, s.c);
    auto dismissConn = pal.dismissed.connect([&] { reg.reset(); });
    s.frame(500.f, 320.f);
    s.key(Key::Return);
    check(reg == nullptr);
    check(runs == 0);

    s.frame(500.f, 320.f);
    s.click(toolBtn);
    s.click(menuBtn);
    toolBar.syncFromRegistry();
    check(!menuBar.openMenu("file", s.c));
    check(runs == 0);
}

void testChildWeakRefSafetyAndIconRefresh(gfx::FontFace face) {
    Scene s(face);
    ActionRegistry reg;
    reg.registerAction({"a1", "One", {}, std::string(icons::refresh),
                        Key::Unknown, 0, true, false, false, {}});
    reg.registerAction({"a2", "Two", {}, std::string(icons::copy),
                        Key::Unknown, 0, true, false, false, {}});

    auto& col = s.root.emplace<FlexBox>(Direction::Column, 6.f);
    auto& menuBar = col.emplace<MenuBar>(&reg);
    auto& menuBtn = menuBar.addMenu("file", "File", {"a1"});
    auto& toolBar = col.emplace<ToolBar>(&reg);
    auto& btn1 = toolBar.addAction("a1");
    auto& btn2 = toolBar.addAction("a2");
    auto& status = col.emplace<StatusBar>();
    status.semanticId = "st";
    status.setSegment("k", "V1");
    auto& acc = col.emplace<Accordion>();
    auto body = std::make_unique<Label>("Body");
    auto* bodyPtr = body.get();
    acc.addSection("S0", std::move(body), false);
    s.frame(400.f, 260.f);

    // Refresh ToolBar IconMask when action iconSvg changes or clears.
    reg.registerAction({"a2", "Two Updated", {}, std::string(icons::settings),
                        Key::Unknown, 0, true, false, false, {}});
    check(btn2.accessibleName == "Two Updated");
    s.frame(400.f, 260.f);
    reg.registerAction({"a2", "Two Plain", {}, {},
                        Key::Unknown, 0, true, false, false, {}});
    s.frame(400.f, 260.f);

    // Deferred destruction of ToolBar child followed by registry mutation.
    s.c.destroyLater(btn1);
    s.frame(400.f, 260.f);
    check(reg.setEnabled("a1", false));

    // Deferred destruction of MenuBar child followed by openMenu.
    s.c.destroyLater(menuBtn);
    s.frame(400.f, 260.f);
    check(!menuBar.openMenu("file", s.c));

    // Deferred destruction of StatusBar label followed by segment update.
    Widget* stLbl = status.find("st/k");
    check(stLbl != nullptr);
    s.c.destroyLater(*stLbl);
    s.frame(400.f, 260.f);
    check(status.segmentText("k").empty());
    status.setSegment("k", "V2");
    check(status.segmentText("k") == "V2");

    // Deferred destruction of Accordion content followed by setExpanded.
    s.c.destroyLater(*bodyPtr);
    s.frame(400.f, 260.f);
    acc.setExpanded(0, true);
    check(acc.isExpanded(0));
    acc.setExpanded(0, false);
    check(!acc.isExpanded(0));
}

std::size_t findUpdateMatch(const std::vector<A11yUpdate>& updates, A11yUpdateKind kind,
                            std::string_view id, std::string_view name) {
    for (std::size_t i = 0; i < updates.size(); ++i) {
        if (updates[i].kind == kind && updates[i].semanticId == id && updates[i].name == name) {
            return i;
        }
    }
    return updates.size();
}

void testA11yNestedFifoOrder(gfx::FontFace face) {
    UiContext c(face);
    FlexBox root(Direction::Column, 4.f, 4.f);
    root.semanticId = "fifo";
    auto& lbl = root.emplace<Label>("First");
    lbl.semanticId = "fifo/lbl";
    gfx::DrawList dl;

    CallbackA11yObserver obsA;
    BufferedA11yObserver obsB;
    bool triggeredNested = false;
    bool aGotNestedDiff = false;
    obsA.cb = [&](const std::vector<A11yUpdate>& updates) {
        if (!triggeredNested) {
            triggeredNested = true;
            c.requestA11yResync(&obsB);
            lbl.accessibleName = "Second";
            c.announce("NestedAlert", "NestedDetail", true);
            c.RenderFrame(root, dl, 240.f, 80.f);
            return;
        }
        aGotNestedDiff =
            findUpdateMatch(updates, A11yUpdateKind::NameChanged, "fifo/lbl", "Second") <
                updates.size() &&
            findUpdateMatch(updates, A11yUpdateKind::Announcement, "", "NestedAlert") <
                updates.size();
    };
    c.addAccessibilityObserver(&obsA);
    c.addAccessibilityObserver(&obsB);
    c.RenderFrame(root, dl, 240.f, 80.f);

    check(obsA.calls == 2);
    check(aGotNestedDiff);
    auto bUpdates = obsB.drain();
    std::size_t firstCreated =
        findUpdateMatch(bUpdates, A11yUpdateKind::Created, "fifo/lbl", "First");
    std::size_t resyncCreated =
        findUpdateMatch(bUpdates, A11yUpdateKind::Created, "fifo/lbl", "Second");
    std::size_t announceIdx =
        findUpdateMatch(bUpdates, A11yUpdateKind::Announcement, "", "NestedAlert");
    check(firstCreated < bUpdates.size());
    check(resyncCreated < bUpdates.size());
    check(announceIdx < bUpdates.size());
    check(firstCreated < resyncCreated);
    check(resyncCreated < announceIdx);
    check(bUpdates[announceIdx].value == "NestedDetail");
    c.removeAccessibilityObserver(&obsA);
    c.removeAccessibilityObserver(&obsB);
}

void testA11yDestroyContextInCallback(gfx::FontFace face) {
    FlexBox root(Direction::Column, 4.f, 4.f);
    root.semanticId = "ctx_die";
    auto& lbl = root.emplace<Label>("Alive");
    lbl.semanticId = "ctx_die/lbl";
    gfx::DrawList dl;

    auto ctx = std::make_unique<UiContext>(face);
    CallbackA11yObserver obsA;
    CallbackA11yObserver obsB;
    obsA.cb = [&](const std::vector<A11yUpdate>&) { ctx.reset(); };
    ctx->addAccessibilityObserver(&obsA);
    ctx->addAccessibilityObserver(&obsB);
    ctx->RenderFrame(root, dl, 240.f, 80.f);
    check(ctx == nullptr);
    check(obsA.calls == 1);
    check(obsB.calls == 0);

    // Also destroy UiContext during a queued nested batch drain.
    auto ctx2 = std::make_unique<UiContext>(face);
    CallbackA11yObserver obsC;
    CallbackA11yObserver obsD;
    bool nested = false;
    obsC.cb = [&](const std::vector<A11yUpdate>&) {
        if (!nested) {
            nested = true;
            lbl.accessibleName = "Updated";
            ctx2->RenderFrame(root, dl, 240.f, 80.f);
            return;
        }
        ctx2.reset();
    };
    ctx2->addAccessibilityObserver(&obsC);
    ctx2->addAccessibilityObserver(&obsD);
    ctx2->RenderFrame(root, dl, 240.f, 80.f);
    check(ctx2 == nullptr);
    check(obsC.calls == 2);
    check(obsD.calls == 1);
}

void testSpinBoxDestroyOnScroll(gfx::FontFace face) {
    Scene s(face);
    auto& spin = s.root.emplace<SpinBox>(0.0, 10.0, 5.0, 1.0, 0);
    spin.semanticId = "die/spin";
    WeakRef<SpinBox> spinRef(spin);
    int fired = 0;
    spin.keep(spin.valueChanged.connect([&](double) {
        ++fired;
        s.c.destroyLater(spin);
        s.frame(240.f, 120.f);
    }));
    s.frame(240.f, 120.f);
    float sx = spin.bounds.x + spin.bounds.width * 0.5f;
    float sy = spin.bounds.y + spin.bounds.height * 0.5f;
    s.send(ScrollEvent{sx, sy, 0.f, -12.f});
    check(fired == 1);
    check(!spinRef.alive());
}

void testTableViewDestroyOnDoubleClick(gfx::FontFace face) {
    Scene s(face);
    auto& table = s.root.emplace<TableView>();
    table.semanticId = "die/table";
    table.setColumns({{"c0", "Col", 140.f}});
    table.setRows({{"R0"}, {"R1"}});
    WeakRef<TableView> tableRef(table);
    int selected = 0;
    int activated = 0;
    table.keep(table.selectionChanged.connect([&](std::size_t) {
        ++selected;
        s.c.destroyLater(table);
        s.frame(240.f, 160.f);
    }));
    table.keep(table.rowActivated.connect([&](std::size_t) { ++activated; }));
    s.frame(240.f, 160.f);
    RectF r0 = table.rowBounds(0);
    s.send(PointerButtonEvent{r0.x + 12.f, r0.y + 12.f, MouseButton::Left, true,
                              window::ModNone, 2});
    check(selected == 1);
    check(activated == 0);
    check(!tableRef.alive());
}

void testTreeViewDestroyOnClickAndKey(gfx::FontFace face) {
    Scene s(face);
    auto& tree1 = s.root.emplace<TreeView>();
    tree1.semanticId = "die/tree_click";
    tree1.setRoots({{"n0", "Node 0", {}, {{"c0", "Child 0", {}, {}, false}}, false}});
    WeakRef<TreeView> ref1(tree1);
    int sel1 = 0;
    int act1 = 0;
    tree1.keep(tree1.selectionChanged.connect([&](std::string) {
        ++sel1;
        s.c.destroyLater(tree1);
        s.frame(240.f, 160.f);
    }));
    tree1.keep(tree1.activated.connect([&](std::string) { ++act1; }));
    s.frame(240.f, 160.f);
    RectF r0 = tree1.rowBounds(0);
    s.send(PointerButtonEvent{r0.x + 40.f, r0.y + 12.f, MouseButton::Left, true,
                              window::ModNone, 2});
    check(sel1 == 1);
    check(act1 == 0);
    check(!ref1.alive());

    auto& tree2 = s.root.emplace<TreeView>();
    tree2.semanticId = "die/tree_key";
    tree2.setRoots({{"p0", "Parent", {}, {{"c0", "Child", {}, {}, false}}, true}});
    tree2.selectId("p0");
    WeakRef<TreeView> ref2(tree2);
    int sel2 = 0;
    tree2.keep(tree2.selectionChanged.connect([&](std::string) {
        ++sel2;
        s.c.destroyLater(tree2);
        s.frame(240.f, 160.f);
    }));
    s.frame(240.f, 160.f);
    s.c.focus(&tree2);
    KeyEvent rightEv;
    rightEv.key = Key::Right;
    rightEv.pressed = true;
    s.send(rightEv);
    check(sel2 == 1);
    check(!ref2.alive());
}

void testCommandPaletteSelectionRevision(gfx::FontFace face) {
    Scene s(face);
    ActionRegistry reg;
    for (int i = 0; i < 4; ++i) {
        std::string id = "cmd." + std::to_string(i);
        reg.registerAction({id, "Command " + std::to_string(i), {}, {},
                            Key::Unknown, 0, true, false, false, {}});
    }
    auto& pal = CommandPalette::open(reg, s.root, s.c);
    agent::AgentBridge bridge(s.root, s.c, 640, 420);
    check(bridge.settle());
    check(pal.selectedActionId() == "cmd.0");
    check(pal.value == "cmd.0");
    const std::int64_t rev0 = bridge.layoutRevision();

    s.key(Key::Down);
    check(bridge.settle());
    check(pal.selectedActionId() == "cmd.1");
    check(pal.value == "cmd.1");
    const std::int64_t rev1 = bridge.layoutRevision();
    check(rev1 > rev0);

    s.key(Key::Up);
    check(bridge.settle());
    check(pal.selectedActionId() == "cmd.0");
    check(pal.value == "cmd.0");
    check(bridge.layoutRevision() > rev1);
}

void testSpinBoxConstrainedTargets(gfx::FontFace face) {
    Scene s(face);
    auto& row = s.root.emplace<FlexBox>(Direction::Row, 0.f, 0.f);
    auto& spin = row.emplace<SpinBox>(0.0, 10.0, 5.0, 1.0, 0);
    spin.semanticId = "tight/spin";
    s.frame(80.f, 32.f);

    check(spin.minSize.width >= 80.f);
    check(spin.minSize.height >= 32.f);
    check(spin.bounds.width >= 80.f);
    check(spin.bounds.height >= 32.f);

    RectF dec = spin.decrementBounds().intersected(spin.clippedBounds);
    RectF inc = spin.incrementBounds().intersected(spin.clippedBounds);
    check(dec.width >= 24.f);
    check(dec.height >= 24.f);
    check(inc.width >= 24.f);
    check(inc.height >= 24.f);
    check(dec.intersected(inc).empty());
    check(dec.right() <= inc.x);

    s.click(inc.x + inc.width * 0.5f, inc.y + inc.height * 0.5f);
    check(std::abs(spin.value() - 6.0) < 1e-6);
    s.click(dec.x + dec.width * 0.5f, dec.y + dec.height * 0.5f);
    check(std::abs(spin.value() - 5.0) < 1e-6);

    // Clipped-bounds hit-test guard: releasing over the clipped-off half of
    // incrementBounds() does not trigger an increment.
    s.frame(60.f, 32.f);
    RectF rawInc = spin.incrementBounds();
    check(rawInc.right() > spin.clippedBounds.right());
    float visX = spin.clippedBounds.right() - 2.f;
    float clippedX = rawInc.right() - 4.f;
    float midY = spin.clippedBounds.y + spin.clippedBounds.height * 0.5f;
    s.send(PointerButtonEvent{visX, midY, MouseButton::Left, true});
    s.send(PointerButtonEvent{clippedX, midY, MouseButton::Left, false});
    check(std::abs(spin.value() - 5.0) < 1e-6);
}

void assertAuditClean(Scene& s, const char* stage) {
    auto report = agent::runAudits(s.root, s.c, s.list);
    if (!report.passed) {
        throw std::runtime_error(std::string("Composite audit failed (") + stage + "): " +
                                 report.toJson().serialize());
    }
    check(report.violations.empty());
}

void testCompositeAudits(gfx::FontFace face) {
    const std::array<Theme, 8> themes{
        Theme::Midnight, Theme::Graphite, Theme::Nord, Theme::SolarizedDark,
        Theme::Daylight, Theme::Paper,    Theme::Sage, Theme::Amber,
    };
    for (Theme theme : themes) {
        Scene s(face, theme);
        ActionRegistry reg;
        buildAllNewWidgetsScene(s.root, reg);
        s.frame(1024.f, 760.f);
        assertAuditClean(s, "base");

        auto& pal = CommandPalette::open(reg, s.root, s.c);
        s.frame(1024.f, 760.f);
        assertAuditClean(s, "CommandPalette");
        pal.dismiss(s.c);
        s.frame(1024.f, 760.f);

        auto* menuBar = dynamic_cast<MenuBar*>(s.root.find("scene/menubar"));
        check(menuBar != nullptr);
        check(menuBar->openMenu("file", s.c));
        s.frame(1024.f, 760.f);
        assertAuditClean(s, "MenuBar popup");
        s.root.close(s.c);
    }
}

} // namespace

int main() {
    try {
        auto face = gfx::FontFace::loadFile(NUSKI_TEST_FONT);
        check(face.has_value());
        testTableViewVirtualAndSort(*face);
        testTableViewResizeKeysScroll(*face);
        testTableViewHeaderTargets240px(*face);
        testTableViewReentrantProviderAndRevision(*face);
        testTreeView(*face);
        testActionRegistryMenuToolStatus(*face);
        testActionRegistrySafety(*face);
        testActionRegistryReentrantRegister();
        testActionRegistryDestroyInSignal();
        testSharedRegistryLifetime(*face);
        testChildWeakRefSafetyAndIconRefresh(*face);
        testFuzzyAndCommandPalette(*face);
        testCommandPaletteScrolledHoverClick(*face);
        testCommandPaletteKeyNavAndLifetime(*face);
        testCommandPaletteSelectionRevision(*face);
        testRichTextAndSpinBox(*face);
        testSpinBoxConstrainedTargets(*face);
        testSpinBoxDestroyOnScroll(*face);
        testTableViewDestroyOnDoubleClick(*face);
        testTreeViewDestroyOnClickAndKey(*face);
        testSubTargetMinSizes(*face);
        testClippedVirtualization(*face);
        testBadgeBreadcrumbAccordion(*face);
        testA11yObserverAndToastLive(*face);
        testA11yRoleChange(*face);
        testA11yObserverReentrantDestroy(*face);
        testA11yBufferedOverflowAndResync(*face);
        testA11yNestedFifoOrder(*face);
        testA11yDestroyContextInCallback(*face);
        testEmptyPastePreservesSelection(*face);
        testFileDropAndThemeChanged(*face);
        testCompositeAudits(*face);
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "test_data_chrome failed: " << e.what() << '\n';
        return 1;
    }
}
