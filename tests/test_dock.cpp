// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/dock/dock_workspace.h>

#include <nuski/gfx/draw_list.h>
#include <nuski/gfx/font.h>
#include <nuski/gfx/software_backend.h>
#include <nuski/ui/layout.h>
#include <nuski/ui/ui_context.h>
#include <nuski/window/window.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace nuski;
using namespace nuski::dock;

void checkImpl(bool cond, const char* expr, int line) {
    if (!cond) {
        std::fprintf(stderr, "test_dock FAIL at line %d: %s\n", line, expr);
        std::abort();
    }
}

#define CHECK(expr) checkImpl((expr), #expr, __LINE__)

class StatefulPanel final : public ui::Widget {
public:
    explicit StatefulPanel(std::string name, int initial = 0)
        : ui::Widget(ui::SemanticRole::Panel, std::move(name)), counter(initial) {
        states.focusable = true;
    }

    int counter{0};
    std::string note;
};

gfx::FontFace loadTestFont() {
#ifdef NUSKI_TEST_FONT
    if (auto face = gfx::FontFace::loadFile(NUSKI_TEST_FONT)) return std::move(*face);
#endif
    if (auto sys = gfx::defaultSystemFont()) {
        if (auto face = gfx::FontFace::loadFile(sys->path, sys->face_index)) return std::move(*face);
    }
    std::fprintf(stderr, "test_dock: unable to load font fixture\n");
    std::abort();
}

window::WindowConfig makeWindowConfig() {
    window::WindowConfig cfg;
    cfg.width = 800;
    cfg.height = 600;
    return cfg;
}

struct TestHarness {
    ui::UiContext ctx;
    std::unique_ptr<window::Window> win;
    gfx::DrawList drawList;
    DockWorkspace ws;

    TestHarness()
        : ctx(loadTestFont()),
          win(window::Window::createHeadless(makeWindowConfig())) {
        ctx.window = win.get();
    }

    void render(float w = 800.f, float h = 600.f) {
        ctx.RenderFrame(ws, drawList, w, h, 1.f);
    }

    void pointerMove(float x, float y) {
        ctx.dispatch(ws, window::PointerMoveEvent{x, y, window::ModNone});
    }

    void pointerPress(float x, float y) {
        ctx.dispatch(ws, window::PointerButtonEvent{x, y, window::MouseButton::Left, true,
                                                    window::ModNone, 1});
    }

    void pointerRelease(float x, float y) {
        ctx.dispatch(ws, window::PointerButtonEvent{x, y, window::MouseButton::Left, false,
                                                    window::ModNone, 1});
    }

    void keyPress(window::Key key, std::uint8_t mods = window::ModNone) {
        ctx.dispatch(ws, window::KeyEvent{key, 0, true, false, mods, {}});
    }
};

StatefulPanel* addStateful(DockWorkspace& ws, std::string id, std::string title,
                           std::string_view target = {}, DockZone zone = DockZone::Center,
                           bool closable = true, int initial = 0) {
    auto panel = std::make_unique<StatefulPanel>(title, initial);
    auto* raw = panel.get();
    const bool ok = ws.addPanel(std::move(id), std::move(title), std::move(panel),
                                target, zone, closable);
    CHECK(ok);
    return raw;
}

// Render the same target across tab and layout changes to catch stale opaque tiles.
struct DockFrame {
    ui::UiContext ctx{loadTestFont()};
    ui::OverlayStack root;
    DockWorkspace& ws = root.emplace<DockWorkspace>();
    gfx::DrawList list;
    gfx::SoftwareBackend sw;

    DockFrame() {
        CHECK(sw.resize(640, 400, gfx::FramebufferFormat::RGBA8));
    }

    void render() {
        ctx.RenderFrame(root, list, 320.f, 200.f, 2.f);
        sw.renderIncremental(list, ctx.glyphs.atlas, ctx.sprites.atlas, {0, 0, 0, 0});
    }

    Color pixel(float x, float y) const {
        const auto px = static_cast<unsigned>(x * ctx.scale);
        const auto py = static_cast<unsigned>(y * ctx.scale);
        CHECK(px < sw.width() && py < sw.height());
        const auto i = (py * sw.width() + px) * 4;
        const auto bytes = sw.pixels();
        return {bytes[i], bytes[i + 1], bytes[i + 2], bytes[i + 3]};
    }
};

void testTransparentTab() {
    DockFrame f;
    CHECK(!f.ws.setPanelTransparent("unknown"));
    addStateful(f.ws, "view", "View");
    f.render();
    CHECK(f.pixel(80, 100) == f.ctx.theme.surface);
    CHECK(f.ws.setPanelTransparent("view"));
    f.render();
    CHECK(f.pixel(80, 100) == f.ctx.theme.window);
    f.ctx.setTransparentRoot();
    f.render();
    CHECK(f.pixel(80, 100).rgba8() == 0);
    CHECK(f.pixel(280, 12) == f.ctx.theme.surfaceSunken);
    CHECK(f.pixel(0, 100).a > 0);

    addStateful(f.ws, "info", "Info", "view");
    f.render();
    CHECK(f.pixel(80, 100) == f.ctx.theme.surface);
    CHECK(f.ws.setActivePanel("view"));
    f.render();
    CHECK(f.pixel(80, 100).a == 0);
    CHECK(f.ws.setPanelTransparent("view", false));
    f.render();
    CHECK(f.pixel(80, 100) == f.ctx.theme.surface);
}

void testTransparentSplit() {
    DockFrame f;
    f.ctx.setTransparentRoot();
    addStateful(f.ws, "view", "View");
    addStateful(f.ws, "tools", "Tools", "view", DockZone::East);
    const auto layout = f.ws.saveLayoutJsonString();
    CHECK(f.ws.setPanelTransparent("view"));
    CHECK(f.ws.saveLayoutJsonString() == layout);
    f.render();
    CHECK(f.ws.activePanelId() == "tools");
    CHECK(f.pixel(80, 120).a == 0);
    CHECK(f.pixel(240, 120) == f.ctx.theme.surface);
    const auto split = f.ws.splitterHandleBounds().at(0);
    CHECK(f.pixel(split.x + 1, 60) == f.ctx.theme.window);

    CHECK(f.ws.movePanel("view", "tools", DockZone::South));
    f.render();
    CHECK(f.pixel(80, 60) == f.ctx.theme.surface);
    CHECK(f.pixel(240, 160).a == 0);
    CHECK(f.ws.restoreLayoutJson(layout));
    f.render();
    CHECK(f.pixel(80, 120).a == 0);
    CHECK(f.pixel(240, 160) == f.ctx.theme.surface);
    CHECK(f.ws.setPanelTransparent("tools"));
    f.render();
    CHECK(f.pixel(80, 120).a == 0);
    CHECK(f.pixel(240, 160).a == 0);
    CHECK(f.pixel(split.x + 1, 60) == f.ctx.theme.window);
}

class MarkedPanel final : public ui::Widget {
    void paint(gfx::Painter& p, ui::UiContext& c) override {
        c.fill(p, {bounds.x + 4, bounds.y + 4, 16, 16}, c.theme.accent);
    }
};

bool sameRect(gfx::RectF a, gfx::RectF b) noexcept {
    return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
}

void testPanelTabStripVisible() {
    DockFrame f;
    CHECK(!f.ws.setPanelTabStripVisible("unknown", false));
    auto* mainPanel = addStateful(f.ws, "main", "Main");
    f.render();
    const auto leafBounds = f.ws.leafBoundsForPanel("main");
    CHECK(!f.ws.tabBoundsForPanel("main").empty());
    CHECK(mainPanel->bounds.height == leafBounds.height - DockWorkspace::kTabStripHeight);
    CHECK(f.pixel(280, 12) == f.ctx.theme.surfaceSunken);

    const auto savedLayout = f.ws.saveLayoutJsonString();
    CHECK(f.ws.setPanelTabStripVisible("main", false));
    CHECK(f.ws.setPanelTabStripVisible("main", false));
    CHECK(f.ws.saveLayoutJsonString() == savedLayout);
    f.render();
    CHECK(f.ws.tabBoundsForPanel("main").empty());
    CHECK(sameRect(mainPanel->bounds, leafBounds));
    CHECK(f.pixel(280, 12) == f.ctx.theme.surface);
    CHECK(f.ws.hitTestDropZone(160.f, 12.f).zone == DockZone::North);

    auto* sidePanel = addStateful(f.ws, "side", "Side", "main");
    f.render();
    CHECK(!f.ws.tabBoundsForPanel("main").empty());
    CHECK(!f.ws.tabBoundsForPanel("side").empty());
    CHECK(sidePanel->bounds.height == leafBounds.height - DockWorkspace::kTabStripHeight);
    CHECK(f.pixel(280, 12) == f.ctx.theme.surfaceSunken);

    CHECK(f.ws.closePanel("side"));
    f.render();
    CHECK(f.ws.tabBoundsForPanel("main").empty());
    CHECK(sameRect(mainPanel->bounds, leafBounds));

    CHECK(f.ws.restoreLayoutJson(savedLayout));
    f.render();
    CHECK(f.ws.tabBoundsForPanel("main").empty());
    CHECK(sameRect(mainPanel->bounds, leafBounds));

    CHECK(f.ws.setPanelTabStripVisible("main", true));
    f.render();
    CHECK(!f.ws.tabBoundsForPanel("main").empty());
    CHECK(mainPanel->bounds.height == leafBounds.height - DockWorkspace::kTabStripHeight);
    CHECK(f.pixel(280, 12) == f.ctx.theme.surfaceSunken);

    auto chrome = f.ws.chromeStyle();
    chrome.showTabStrip = false;
    f.ws.setChromeStyle(chrome);
    f.render();
    CHECK(f.ws.tabBoundsForPanel("main").empty());
    CHECK(f.ws.setPanelTabStripVisible("main", true));
    f.render();
    CHECK(f.ws.tabBoundsForPanel("main").empty());
}

void testPanelTabStripVisibleCancelsTabInteraction() {
    TestHarness h;
    addStateful(h.ws, "main", "Main");
    bool tornOff = false;
    h.ws.setOnTearOff([&](std::string, std::unique_ptr<ui::Widget>) { tornOff = true; });
    h.render(800.f, 600.f);

    // Active TabDragging on a single-panel leaf must cancel cleanly when hidden.
    auto tab = h.ws.tabBoundsForPanel("main");
    h.pointerPress(tab.x + 10.f, tab.y + 10.f);
    h.pointerMove(-40.f, 120.f);
    CHECK(h.ws.isDraggingTab());
    CHECK(h.ws.cursorShape() == window::CursorShape::Grabbing);
    CHECK(h.ws.setPanelTabStripVisible("main", false));
    CHECK(h.ws.tabBoundsForPanel("main").empty());
    CHECK(!h.ws.isDraggingTab());
    CHECK(!h.ws.activeDropTarget().valid());
    CHECK(!h.ws.states.pressed);
    CHECK(h.ws.cursorShape() == window::CursorShape::Default);
    h.pointerRelease(-40.f, 120.f);
    CHECK(!tornOff);
    CHECK(h.ws.hasPanel("main"));

    // Pending tab press before drag threshold must also cancel when hidden.
    CHECK(h.ws.setPanelTabStripVisible("main", true));
    h.render(800.f, 600.f);
    tab = h.ws.tabBoundsForPanel("main");
    h.pointerPress(tab.x + 10.f, tab.y + 10.f);
    CHECK(h.ws.states.pressed);
    CHECK(h.ws.setPanelTabStripVisible("main", false));
    CHECK(!h.ws.states.pressed);
    h.pointerMove(-40.f, 120.f);
    CHECK(!h.ws.isDraggingTab());
    h.pointerRelease(-40.f, 120.f);
    CHECK(!tornOff);
    CHECK(h.ws.hasPanel("main"));

    // Active close-button press on a single-panel leaf must cancel when hidden.
    CHECK(h.ws.setPanelTabStripVisible("main", true));
    h.render(800.f, 600.f);
    tab = h.ws.tabBoundsForPanel("main");
    const float closeX = tab.right() - 12.f;
    const float closeY = tab.y + tab.height * 0.5f;
    h.pointerPress(closeX, closeY);
    CHECK(h.ws.states.pressed);
    CHECK(h.ws.setPanelTabStripVisible("main", false));
    CHECK(!h.ws.states.pressed);
    h.pointerRelease(closeX, closeY);
    CHECK(h.ws.hasPanel("main"));

    // Multi-panel leaf retains its tab strip and active drag.
    CHECK(h.ws.setPanelTabStripVisible("main", true));
    addStateful(h.ws, "side", "Side", "main");
    h.render(800.f, 600.f);
    tab = h.ws.tabBoundsForPanel("main");
    h.pointerPress(tab.x + 10.f, tab.y + 10.f);
    h.pointerMove(400.f, 300.f);
    CHECK(h.ws.isDraggingTab());
    CHECK(h.ws.setPanelTabStripVisible("main", false));
    CHECK(!h.ws.tabBoundsForPanel("main").empty());
    CHECK(h.ws.isDraggingTab());
    CHECK(h.ws.states.pressed);
    h.ws.onCancel();
    CHECK(!h.ws.isDraggingTab());
}

void testTransparentOverlay() {
    DockFrame f;
    f.ctx.setTransparentRoot();
    CHECK(f.ws.addPanel("view", "View", std::make_unique<MarkedPanel>()));
    CHECK(f.ws.setPanelTransparent("view"));
    f.render();
    CHECK(f.pixel(10, DockWorkspace::kTabStripHeight + 10) == f.ctx.theme.accent);
    CHECK(f.pixel(30, 80).a == 0);
    auto dialog = std::make_unique<ui::Widget>();
    dialog->preferred = {64, 48};
    f.root.push(std::move(dialog), f.ctx);
    f.render();
    CHECK(f.pixel(30, 80).a == f.ctx.theme.scrim.a);
    CHECK(f.root.close(f.ctx));
    f.render();
    CHECK(f.pixel(30, 80).a == 0);
}

void testRecursiveSplitsAndLayout() {
    TestHarness h;
    auto* pA = addStateful(h.ws, "a", "Editor");
    auto* pB = addStateful(h.ws, "b", "Inspector", "a", DockZone::East);
    auto* pC = addStateful(h.ws, "c", "Console", "b", DockZone::South);
    auto* pD = addStateful(h.ws, "d", "Outline", "a", DockZone::West);
    h.render(800.f, 600.f);

    CHECK(h.ws.panelCount() == 4);
    CHECK(h.ws.rootNode() != nullptr);
    CHECK(h.ws.rootNode()->isSplit());
    CHECK(h.ws.splitterHandleBounds().size() == 3);

    const auto bA = h.ws.leafBoundsForPanel("a");
    const auto bB = h.ws.leafBoundsForPanel("b");
    const auto bC = h.ws.leafBoundsForPanel("c");
    const auto bD = h.ws.leafBoundsForPanel("d");
    CHECK(bD.right() < bA.x + 1.f);
    CHECK(bA.right() < bB.x + 1.f);
    CHECK(bB.bottom() < bC.y + 1.f);
    CHECK(pA->visible);
    CHECK(pB->visible);
    CHECK(pC->visible);
    CHECK(pD->visible);
}

void testSplitPanelOperation() {
    TestHarness h;
    addStateful(h.ws, "a", "Alpha");
    auto extra = std::make_unique<StatefulPanel>("Beta", 7);
    auto* extraRaw = extra.get();
    CHECK(h.ws.registerPanel("b", "Beta", std::move(extra)));
    CHECK(!h.ws.isPanelDocked("b"));

    CHECK(!h.ws.splitPanel("a", "a", ui::Direction::Row, 0.5f));
    CHECK(!h.ws.splitPanel("missing", "b", ui::Direction::Row, 0.5f));
    CHECK(h.ws.splitPanel("a", "b", ui::Direction::Row, 0.25f));
    CHECK(h.ws.isPanelDocked("b"));
    CHECK(h.ws.panelWidget("b") == extraRaw);

    const auto* root = h.ws.rootNode();
    CHECK(root != nullptr);
    CHECK(root->isSplit());
    CHECK(root->asSplit()->axis == ui::Direction::Row);
    CHECK(root->asSplit()->ratioQ16 == ratioToQ16(0.25f));
}

void testTabSwitchingPointerAndKeyboard() {
    TestHarness h;
    auto* pA = addStateful(h.ws, "a", "First");
    auto* pB = addStateful(h.ws, "b", "Second", "a", DockZone::Center);
    auto* pC = addStateful(h.ws, "c", "Third", "a", DockZone::Center);
    h.render(800.f, 600.f);

    CHECK(h.ws.activePanelId() == "c");
    CHECK(!pA->visible);
    CHECK(!pB->visible);
    CHECK(pC->visible);

    const auto tabA = h.ws.tabBoundsForPanel("a");
    CHECK(!tabA.empty());
    h.pointerPress(tabA.x + tabA.width * 0.3f, tabA.y + tabA.height * 0.5f);
    h.pointerRelease(tabA.x + tabA.width * 0.3f, tabA.y + tabA.height * 0.5f);
    CHECK(h.ws.activePanelId() == "a");
    CHECK(pA->visible);
    CHECK(!pC->visible);

    CHECK(h.ctx.focused() == &h.ws);
    h.keyPress(window::Key::Right);
    CHECK(h.ws.activePanelId() == "b");
    CHECK(pB->visible);
    h.keyPress(window::Key::End);
    CHECK(h.ws.activePanelId() == "c");
    h.keyPress(window::Key::Home);
    CHECK(h.ws.activePanelId() == "a");
    h.keyPress(window::Key::Left);
    CHECK(h.ws.activePanelId() == "c");

    h.ctx.focus(pC);
    CHECK(h.ctx.focused() == pC);
    h.keyPress(window::Key::PageDown, window::ModCtrl);
    CHECK(h.ws.activePanelId() == "a");
    h.render();
    CHECK(h.ctx.focused() == &h.ws);
    h.keyPress(window::Key::PageUp, window::ModCtrl);
    CHECK(h.ws.activePanelId() == "c");
}

void testDropZoneHitTesting() {
    TestHarness h;
    addStateful(h.ws, "a", "Left");
    addStateful(h.ws, "b", "Right", "a", DockZone::East);
    h.render(800.f, 600.f);

    const auto leafB = h.ws.leafBoundsForPanel("b");
    const float bodyY = leafB.y + DockWorkspace::kTabStripHeight;
    const float bodyH = leafB.height - DockWorkspace::kTabStripHeight;

    const auto center = h.ws.hitTestDropZone(leafB.x + leafB.width * 0.5f, bodyY + bodyH * 0.5f);
    CHECK(center.zone == DockZone::Center);
    CHECK(center.targetPanelId == "b");

    const auto north = h.ws.hitTestDropZone(leafB.x + leafB.width * 0.5f, bodyY + bodyH * 0.1f);
    CHECK(north.zone == DockZone::North);
    CHECK(north.previewBounds.height < leafB.height * 0.6f);

    const auto south = h.ws.hitTestDropZone(leafB.x + leafB.width * 0.5f, bodyY + bodyH * 0.9f);
    CHECK(south.zone == DockZone::South);

    const auto west = h.ws.hitTestDropZone(leafB.x + leafB.width * 0.1f, bodyY + bodyH * 0.5f);
    CHECK(west.zone == DockZone::West);

    const auto east = h.ws.hitTestDropZone(leafB.x + leafB.width * 0.9f, bodyY + bodyH * 0.5f);
    CHECK(east.zone == DockZone::East);

    const auto tabB = h.ws.tabBoundsForPanel("b");
    const auto tabBefore = h.ws.hitTestDropZone(tabB.x + 2.f, tabB.y + tabB.height * 0.5f, "a");
    CHECK(tabBefore.zone == DockZone::TabBefore);
    CHECK(tabBefore.targetPanelId == "b");

    const auto outside = h.ws.hitTestDropZone(-20.f, 100.f, "a");
    CHECK(outside.outsideWorkspace);
    CHECK(!outside.valid());
}

void testTransactionalDropsAndPointerFocusPreservation() {
    TestHarness h;
    auto* pA = addStateful(h.ws, "a", "Alpha", {}, DockZone::Center, true, 42);
    auto* pB = addStateful(h.ws, "b", "Beta", "a", DockZone::East, true, 99);
    pA->note = "retained-state";
    h.render(800.f, 600.f);

    h.ctx.focus(pA);
    CHECK(h.ctx.focused() == pA);

    // Invalid move must be a no-op leaving tree, pointer, and focus intact.
    CHECK(!h.ws.movePanel("a", "nonexistent", DockZone::North));
    CHECK(!h.ws.movePanel("a", "a", DockZone::Center));
    CHECK(!h.ws.movePanel("a", "a", DockZone::East));
    CHECK(h.ws.panelWidget("a") == pA);
    CHECK(h.ctx.focused() == pA);

    // Move "a" across every DockZone: Center -> collapses split -> North -> South -> East -> West.
    CHECK(h.ws.movePanel("a", "b", DockZone::Center));
    CHECK(h.ws.rootNode()->isTabs());
    CHECK(h.ws.panelWidget("a") == pA);
    CHECK(pA->counter == 42);
    CHECK(pA->note == "retained-state");
    h.render(800.f, 600.f);
    CHECK(h.ctx.focused() == pA);

    CHECK(h.ws.movePanel("a", "b", DockZone::North));
    CHECK(h.ws.rootNode()->isSplit());
    CHECK(h.ws.rootNode()->asSplit()->axis == ui::Direction::Column);
    CHECK(h.ws.rootNode()->asSplit()->first->asTabs()->activePanelId == "a");
    CHECK(h.ws.panelWidget("a") == pA);
    CHECK(h.ws.panelWidget("b") == pB);
    h.render(800.f, 600.f);
    CHECK(h.ctx.focused() == pA);

    CHECK(h.ws.movePanel("a", "b", DockZone::South));
    CHECK(h.ws.rootNode()->asSplit()->second->asTabs()->activePanelId == "a");
    CHECK(h.ws.panelWidget("a") == pA);

    CHECK(h.ws.movePanel("a", "b", DockZone::East));
    CHECK(h.ws.rootNode()->asSplit()->axis == ui::Direction::Row);
    CHECK(h.ws.rootNode()->asSplit()->second->asTabs()->activePanelId == "a");
    CHECK(h.ws.panelWidget("a") == pA);

    CHECK(h.ws.movePanel("a", "b", DockZone::West));
    CHECK(h.ws.rootNode()->asSplit()->first->asTabs()->activePanelId == "a");
    CHECK(h.ws.panelWidget("a") == pA);
    h.render(800.f, 600.f);
    CHECK(h.ctx.focused() == pA);
}

void testDepthLimitIsTransactional() {
    TestHarness h;
    addStateful(h.ws, "a", "Alpha");
    for (std::size_t i = 1; i < kMaxDockDepth; ++i) {
        addStateful(h.ws, "p" + std::to_string(i), "Sibling", "a", DockZone::East);
    }
    const std::string id = "panel-with-a-long-stable-identifier";
    auto* panel = addStateful(h.ws, id, "Editor", "p1");
    auto& child = panel->emplace<StatefulPanel>("Field");
    h.render();
    h.ctx.focus(&child);
    const auto baseline = h.ws.saveLayoutJson();
    auto* parent = panel->parent();
    CHECK(!h.ws.movePanel(id, "a", DockZone::North));
    CHECK(h.ws.saveLayoutJson() == baseline);
    CHECK(panel->parent() == parent);
    CHECK(h.ctx.focused() == &child);

    // The argument can be a view into the tree replaced by the commit.
    const auto& source = h.ws.rootNode()->asSplit()->second->asTabs()->activePanelId;
    CHECK(h.ws.movePanel(source, "a", DockZone::Center));
    CHECK(h.ws.activePanelId() == id);
    CHECK(h.ws.panelWidget(id) == panel);
    CHECK(panel->parent() != parent);
    h.render();
    CHECK(h.ctx.focused() == &child);
}

bool hasTranslucentPreview(const gfx::DrawList& list, gfx::RectF preview) {
    for (const auto& prim : list.prims()) {
        const auto alpha = gfx::Rgba8::unpack(prim.fill_rgba).a;
        if (alpha == 0 || alpha == 255) continue;
        if (prim.x0 == preview.x && prim.y0 == preview.y &&
            prim.x1 == preview.right() && prim.y1 == preview.bottom()) return true;
    }
    return false;
}

void checkInteractiveDrop(DockZone zone, float rx, float ry) {
    TestHarness h;
    auto* pA = addStateful(h.ws, "a", "Alpha");
    addStateful(h.ws, "b", "Beta", "a", DockZone::East);
    h.render(800.f, 600.f);

    const auto tabA = h.ws.tabBoundsForPanel("a");
    const auto leafB = h.ws.leafBoundsForPanel("b");
    const float dropX = leafB.x + leafB.width * rx;
    const float dropY = leafB.y + DockWorkspace::kTabStripHeight +
                        (leafB.height - DockWorkspace::kTabStripHeight) * ry;

    h.pointerPress(tabA.x + 12.f, tabA.y + 12.f);
    h.pointerMove(dropX, dropY);
    CHECK(h.ws.isDraggingTab());
    CHECK(h.ws.cursorShape() == window::CursorShape::Grabbing);
    CHECK(h.ws.activeDropTarget().zone == zone);
    CHECK(h.ws.activeDropTarget().targetPanelId == "b");

    const auto preview = ui::inset(h.ws.activeDropTarget().previewBounds, 3.f, 3.f);
    h.render(800.f, 600.f);
    CHECK(hasTranslucentPreview(h.drawList, preview));

    h.pointerRelease(dropX, dropY);
    CHECK(!h.ws.isDraggingTab());
    CHECK(h.ws.panelWidget("a") == pA);
    if (zone == DockZone::Center) {
        CHECK(h.ws.rootNode()->isTabs());
        CHECK(h.ws.rootNode()->asTabs()->activePanelId == "a");
        return;
    }
    const auto* split = h.ws.rootNode()->asSplit();
    CHECK(split != nullptr);
    const bool horizontal = zone == DockZone::West || zone == DockZone::East;
    CHECK(split->axis == (horizontal ? ui::Direction::Row : ui::Direction::Column));
    const bool first = zone == DockZone::North || zone == DockZone::West;
    CHECK((first ? split->first : split->second)->asTabs()->activePanelId == "a");
}

void testInteractiveDragDropAndPreview() {
    checkInteractiveDrop(DockZone::North, .5f, .1f);
    checkInteractiveDrop(DockZone::South, .5f, .9f);
    checkInteractiveDrop(DockZone::West, .1f, .5f);
    checkInteractiveDrop(DockZone::East, .9f, .5f);
    checkInteractiveDrop(DockZone::Center, .5f, .5f);
}

void testTabReorderAndCancel() {
    TestHarness h;
    auto* a = addStateful(h.ws, "a", "Alpha");
    addStateful(h.ws, "b", "Beta", "a");
    h.render();
    const auto first = h.ws.tabBoundsForPanel("a");
    h.pointerPress(first.x + 10.f, first.y + 10.f);
    h.pointerMove(700.f, 12.f);
    h.pointerRelease(700.f, 12.f);
    CHECK(h.ws.rootNode()->asTabs()->panelIds.back() == "a");

    const auto last = h.ws.tabBoundsForPanel("a");
    h.pointerPress(last.x + 10.f, last.y + 10.f);
    h.pointerMove(4.f, 12.f);
    CHECK(h.ws.activeDropTarget().zone == DockZone::TabBefore);
    h.keyPress(window::Key::Escape);
    h.pointerRelease(4.f, 12.f);
    CHECK(h.ws.rootNode()->asTabs()->panelIds.back() == "a");
    h.pointerPress(last.x + 10.f, last.y + 10.f);
    h.pointerMove(4.f, 12.f);
    h.pointerRelease(4.f, 12.f);
    CHECK(h.ws.rootNode()->asTabs()->panelIds.front() == "a");
    CHECK(h.ws.panelWidget("a") == a);
}

void testEmptyBranchCollapseOnClose() {
    TestHarness h;
    addStateful(h.ws, "a", "Pinned", {}, DockZone::Center, false);
    addStateful(h.ws, "b", "RightTop", "a", DockZone::East, true);
    addStateful(h.ws, "c", "RightBot", "b", DockZone::South, true);
    h.render(800.f, 600.f);

    CHECK(!h.ws.closePanel("a"));
    CHECK(h.ws.hasPanel("a"));

    CHECK(h.ws.closePanel("c"));
    CHECK(!h.ws.hasPanel("c"));
    CHECK(h.ws.rootNode()->isSplit());
    CHECK(h.ws.rootNode()->asSplit()->second->isTabs());
    CHECK(h.ws.rootNode()->asSplit()->second->asTabs()->activePanelId == "b");

    CHECK(h.ws.closePanel("b"));
    CHECK(h.ws.rootNode()->isTabs());
    CHECK(h.ws.rootNode()->asTabs()->activePanelId == "a");

    CHECK(h.ws.closePanel("a", true));
    CHECK(h.ws.rootNode() == nullptr);
    CHECK(h.ws.panelCount() == 0);
}

void testDetachKeepsActiveTabInSamePane() {
    TestHarness h;
    addStateful(h.ws, "left", "Left");
    addStateful(h.ws, "right", "Right", "left", DockZone::East);
    addStateful(h.ws, "right2", "Right 2", "right");
    addStateful(h.ws, "right3", "Right 3", "right");
    CHECK(h.ws.activePanelId() == "right3");
    CHECK(h.ws.closePanel("right3"));
    CHECK(h.ws.activePanelId() == "right2");

    addStateful(h.ws, "right3", "Right 3", "right");
    h.render();
    CHECK(h.ws.activePanelId() == "right3");
    std::string tornId;
    h.ws.setOnTearOff([&](std::string id, std::unique_ptr<ui::Widget>) {
        tornId = std::move(id);
    });
    const auto tab = h.ws.tabBoundsForPanel("right3");
    h.pointerPress(tab.x + 10.f, tab.y + 10.f);
    h.pointerMove(-40.f, 120.f);
    h.pointerRelease(-40.f, 120.f);
    CHECK(tornId == "right3");
    CHECK(h.ws.activePanelId() == "right2");

    CHECK(h.ws.setActivePanel("left"));
    CHECK(h.ws.closePanel("right2"));
    CHECK(h.ws.activePanelId() == "left");
}

void testSplitterDragResizeAndCursor() {
    TestHarness h;
    addStateful(h.ws, "a", "Left");
    addStateful(h.ws, "b", "Right", "a", DockZone::East);
    addStateful(h.ws, "c", "Bottom", "b", DockZone::South);
    h.render(800.f, 600.f);

    const auto handles = h.ws.splitterHandleBounds();
    CHECK(handles.size() == 2);

    const auto rowHandle = handles[0];
    h.pointerMove(rowHandle.x + 2.f, rowHandle.y + 50.f);
    CHECK(h.ws.cursorShape() == window::CursorShape::ResizeEW);

    h.pointerPress(rowHandle.x + 2.f, rowHandle.y + 50.f);
    CHECK(h.ws.isDraggingSplitter());
    h.pointerMove(240.f, 50.f);
    const std::uint16_t midQ16 = h.ws.rootNode()->asSplit()->ratioQ16;
    CHECK(midQ16 > kMinRatioQ16);
    CHECK(midQ16 < kDefaultRatioQ16);

    // Clamp to [0.1, 0.9] at extremes.
    h.pointerMove(5.f, 50.f);
    CHECK(h.ws.rootNode()->asSplit()->ratioQ16 == kMinRatioQ16);
    h.pointerMove(795.f, 50.f);
    CHECK(h.ws.rootNode()->asSplit()->ratioQ16 == kMaxRatioQ16);
    h.pointerRelease(795.f, 50.f);
    CHECK(!h.ws.isDraggingSplitter());

    // Hover the Column splitter and verify ResizeNS cursor.
    const auto updatedHandles = h.ws.splitterHandleBounds();
    CHECK(updatedHandles.size() == 2);
    const auto updatedCol = updatedHandles[1];
    h.pointerMove(updatedCol.x + 10.f, updatedCol.y + 2.f);
    CHECK(h.ws.cursorShape() == window::CursorShape::ResizeNS);
    h.ws.onCancel();
    CHECK(h.ws.cursorShape() == window::CursorShape::Default);
}

void testTearOffCallback() {
    TestHarness h;
    auto* pA = addStateful(h.ws, "a", "Alpha", {}, DockZone::Center, true, 123);
    addStateful(h.ws, "b", "Beta", "a", DockZone::East);
    h.render(800.f, 600.f);

    std::string tornId;
    std::unique_ptr<ui::Widget> tornWidget;
    h.ws.setOnTearOff([&](std::string id, std::unique_ptr<ui::Widget> w) {
        tornId = std::move(id);
        tornWidget = std::move(w);
    });

    const auto tabA = h.ws.tabBoundsForPanel("a");
    h.pointerPress(tabA.x + 10.f, tabA.y + 10.f);
    h.pointerMove(-40.f, 120.f);
    CHECK(h.ws.isDraggingTab());
    CHECK(h.ws.activeDropTarget().outsideWorkspace);
    h.pointerRelease(-40.f, 120.f);

    CHECK(tornId == "a");
    CHECK(tornWidget.get() == pA);
    CHECK(tornWidget->parent() == nullptr);
    CHECK(tornWidget->visible);
    CHECK(static_cast<StatefulPanel*>(tornWidget.get())->counter == 123);
    CHECK(!h.ws.hasPanel("a"));
    CHECK(h.ws.rootNode() != nullptr);
    CHECK(h.ws.rootNode()->isTabs());
    CHECK(h.ws.rootNode()->asTabs()->activePanelId == "b");
}

void testJsonRoundTripUnknownAndUnplacedPanels() {
    TestHarness h;
    auto* pA = addStateful(h.ws, "a", "Alpha");
    auto* pB = addStateful(h.ws, "b", "Beta", "a", DockZone::East);
    auto* pC = addStateful(h.ws, "c", "Gamma", "b", DockZone::Center);
    auto* pD = addStateful(h.ws, "d", "Delta", "b", DockZone::South);
    h.ws.splitPanel("a", "b", ui::Direction::Row, 0.35f);
    h.ws.setActivePanel("c");
    h.render(800.f, 600.f);

    const std::string saved = h.ws.saveLayoutJsonString(0);
    CHECK(!saved.empty());

    CHECK(h.ws.setActivePanel("a"));
    CHECK(h.ws.restoreLayoutJson(saved));
    CHECK(h.ws.activePanelId() == "a");

    // Mutate layout, then restore from JSON string and confirm exact round-trip + pointer identity.
    CHECK(h.ws.movePanel("d", "a", DockZone::Center));
    CHECK(h.ws.restoreLayoutJson(saved));
    CHECK(h.ws.saveLayoutJsonString(0) == saved);
    CHECK(h.ws.panelWidget("a") == pA);
    CHECK(h.ws.panelWidget("b") == pB);
    CHECK(h.ws.panelWidget("c") == pC);
    CHECK(h.ws.panelWidget("d") == pD);

    // JSON with an unknown panel ID and omitting registered panels "c" & "d".
    const char* partialWithUnknown =
        R"({"version":1,"root":{"type":"split","axis":"row","ratioQ16":32768,)"
        R"("first":{"type":"tabs","activePanelId":"ghost","panelIds":["ghost","a"]},)"
        R"("second":{"type":"tabs","activePanelId":"phantom","panelIds":["phantom"]}}})";
    CHECK(h.ws.restoreLayoutJson(partialWithUnknown));
    CHECK(h.ws.rootNode() != nullptr);
    CHECK(h.ws.rootNode()->isTabs());
    CHECK(h.ws.rootNode()->asTabs()->activePanelId == "a");
    CHECK(h.ws.isPanelDocked("a"));
    CHECK(!h.ws.isPanelDocked("b"));
    CHECK(!h.ws.isPanelDocked("c"));
    CHECK(!h.ws.isPanelDocked("d"));
    CHECK(h.ws.panelWidget("b") == pB);
    CHECK(h.ws.panelWidget("c") == pC);

    // Unplaced panels remain registered and can be re-docked with exact Widget* intact!
    CHECK(h.ws.movePanel("b", "a", DockZone::East));
    CHECK(h.ws.isPanelDocked("b"));
    CHECK(h.ws.panelWidget("b") == pB);

    CHECK(h.ws.movePanel("b", "a", DockZone::Center));
    const auto twoTabs = h.ws.saveLayoutJson();
    CHECK(h.ws.setActivePanel("a"));
    CHECK(h.ws.restoreLayoutJson(twoTabs));
    CHECK(h.ws.activePanelId() == "b");
    CHECK(pB->visible);
    CHECK(!pA->visible);
}

core::JsonValue makeTabsJson(std::string id) {
    core::JsonValue::Object obj;
    obj["type"] = "tabs";
    obj["activePanelId"] = id;
    core::JsonValue::Array arr;
    arr.emplace_back(std::move(id));
    obj["panelIds"] = std::move(arr);
    return core::JsonValue(std::move(obj));
}

core::JsonValue buildDeepSplitJson(std::size_t depth) {
    core::JsonValue node = makeTabsJson("a");
    for (std::size_t i = 1; i < depth; ++i) {
        core::JsonValue::Object split;
        split["type"] = "split";
        split["axis"] = "row";
        split["ratioQ16"] = static_cast<std::int64_t>(kDefaultRatioQ16);
        split["first"] = std::move(node);
        split["second"] = makeTabsJson("p" + std::to_string(i));
        node = core::JsonValue(std::move(split));
    }
    core::JsonValue::Object root;
    root["version"] = static_cast<std::int64_t>(kLayoutSchemaVersion);
    root["root"] = std::move(node);
    return core::JsonValue(std::move(root));
}

void testJsonValidationRejections() {
    TestHarness h;
    addStateful(h.ws, "a", "Alpha");
    addStateful(h.ws, "b", "Beta", "a", DockZone::East);
    h.render(800.f, 600.f);
    const std::string baseline = h.ws.saveLayoutJsonString(0);

    // Malformed JSON syntax
    CHECK(!h.ws.restoreLayoutJson("{not valid json"));
    // Unsupported schema version
    CHECK(!h.ws.restoreLayoutJson(R"({"version":2,"root":null})"));
    CHECK(!h.ws.restoreLayoutJson(R"({"root":null})"));
    // Duplicate panel ID in same leaf and across sibling leaves (cyclic/aliased panel refs)
    CHECK(!h.ws.restoreLayoutJson(
        R"({"version":1,"root":{"type":"tabs","activePanelId":"a","panelIds":["a","a"]}})"));
    CHECK(!h.ws.restoreLayoutJson(
        R"({"version":1,"root":{"type":"split","axis":"row","ratioQ16":32768,)"
        R"("first":{"type":"tabs","activePanelId":"a","panelIds":["a"]},)"
        R"("second":{"type":"tabs","activePanelId":"a","panelIds":["a"]}}})"));
    // Cyclic/unknown node reference type
    CHECK(!h.ws.restoreLayoutJson(
        R"({"version":1,"root":{"type":"ref","target":"root"}})"));
    // Out-of-range Q16 ratios
    CHECK(!h.ws.restoreLayoutJson(
        R"({"version":1,"root":{"type":"split","axis":"row","ratioQ16":100,)"
        R"("first":{"type":"tabs","activePanelId":"a","panelIds":["a"]},)"
        R"("second":{"type":"tabs","activePanelId":"b","panelIds":["b"]}}})"));
    CHECK(!h.ws.restoreLayoutJson(
        R"({"version":1,"root":{"type":"split","axis":"row","ratioQ16":65000,)"
        R"("first":{"type":"tabs","activePanelId":"a","panelIds":["a"]},)"
        R"("second":{"type":"tabs","activePanelId":"b","panelIds":["b"]}}})"));
    // Invalid axis & activePanelId not in panelIds & empty panelIds
    CHECK(!h.ws.restoreLayoutJson(
        R"({"version":1,"root":{"type":"split","axis":"diagonal","ratioQ16":32768,)"
        R"("first":{"type":"tabs","activePanelId":"a","panelIds":["a"]},)"
        R"("second":{"type":"tabs","activePanelId":"b","panelIds":["b"]}}})"));
    CHECK(!h.ws.restoreLayoutJson(
        R"({"version":1,"root":{"type":"tabs","activePanelId":"b","panelIds":["a"]}})"));
    CHECK(!h.ws.restoreLayoutJson(
        R"({"version":1,"root":{"type":"tabs","activePanelId":"","panelIds":[]}})"));

    // Depth 17 (> kMaxDockDepth=16) rejected; depth 16 accepted.
    CHECK(!h.ws.restoreLayoutJson(buildDeepSplitJson(kMaxDockDepth + 1)));
    // Live layout must remain completely untouched after every rejection!
    CHECK(h.ws.saveLayoutJsonString(0) == baseline);

    CHECK(h.ws.restoreLayoutJson(buildDeepSplitJson(kMaxDockDepth)));
    CHECK(h.ws.isPanelDocked("a"));
}

} // namespace

int main() {
    testTransparentTab();
    testTransparentSplit();
    testPanelTabStripVisible();
    testPanelTabStripVisibleCancelsTabInteraction();
    testTransparentOverlay();
    testRecursiveSplitsAndLayout();
    testSplitPanelOperation();
    testTabSwitchingPointerAndKeyboard();
    testDropZoneHitTesting();
    testTransactionalDropsAndPointerFocusPreservation();
    testDepthLimitIsTransactional();
    testInteractiveDragDropAndPreview();
    testTabReorderAndCancel();
    testEmptyBranchCollapseOnClose();
    testDetachKeepsActiveTabInSamePane();
    testSplitterDragResizeAndCursor();
    testTearOffCallback();
    testJsonRoundTripUnknownAndUnplacedPanels();
    testJsonValidationRejections();
    return 0;
}
