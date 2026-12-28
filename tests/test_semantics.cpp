// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/ui/data_views.h>
#include <nuski/ui/desktop_controls.h>
#include <nuski/ui/overlays.h>
#include <nuski/ui/rich_controls.h>
#include <nuski/ui/text_controls.h>
#include <nuski/ui/virtual_list.h>

#include <cmath>
#include <iostream>
#include <source_location>

using namespace nuski;
using namespace nuski::ui;

namespace {
void check(bool ok, std::source_location loc = std::source_location::current()) {
    if (!ok) throw std::runtime_error("Semantic check failed at line " + std::to_string(loc.line()));
}

struct Observer : SemanticSnapshotObserver {
    std::shared_ptr<const SemanticSnapshot> lastFull;
    std::shared_ptr<const SemanticSnapshot> latest;
    std::optional<SemanticDelta> changes;
    int calls{};
    void onSnapshot(const std::shared_ptr<const SemanticSnapshot>& snapshot,
                    const SemanticDelta* delta) override {
        ++calls;
        latest = snapshot;
        changes.reset();
        if (delta) changes = *delta;
        else lastFull = snapshot;
    }
};

struct Scene {
    explicit Scene(gfx::FontFace font) : ctx(std::move(font)) {}
    UiContext ctx;
    gfx::DrawList list;
    OverlayStack root;
    void render() { ctx.RenderFrame(root, list, 320, 120); }
    SemanticActionRequest request(NodeId id, SemanticAction action) const {
        auto snap = ctx.semanticSnapshot();
        SemanticActionRequest r;
        r.windowGeneration = snap->windowGeneration;
        r.expectedRevision = snap->revision;
        r.targetId = id;
        r.action = action;
        return r;
    }
    bool perform(const SemanticActionRequest& r) { return ctx.dispatchSemanticAction(root, r); }
};

void identity() {
    NodeId last{};
    for (int i = 0; i < 100000; ++i) {
        Widget w;
        check(w.nodeId() > last);
        check(!isVirtualNodeId(w.nodeId()));
        last = w.nodeId();
    }
    Widget root;
    auto& child = root.emplace<Widget>();
    const auto id = child.nodeId();
    root.layoutDirection = LayoutDirection::Rtl;
    check(child.resolvedDirection() == LayoutDirection::Rtl);
    child.layoutDirection = LayoutDirection::Ltr;
    check(child.resolvedDirection() == LayoutDirection::Ltr);
    auto detached = root.take(child);
    check(root.add(std::move(detached)).nodeId() == id);
}

std::uint32_t drawnId(const UiContext& ctx, const gfx::DrawList& list, NodeId node,
                      std::string_view name) {
    for (const auto& prim : list.prims()) {
        const auto* entry = ctx.frameSemanticId(prim.semantic_id);
        if (!entry || entry->nodeId != node) continue;
        check(entry->semanticId == name);
        return prim.semantic_id;
    }
    throw std::runtime_error("Missing semantic draw ID");
}

void collisions(gfx::FontFace font) {
    UiContext ctx(font);
    gfx::DrawList list;
    FlexBox root(Direction::Column);
    auto& a = root.emplace<Label>("A");
    auto& b = root.emplace<Label>("B");
    a.semanticId = "row/1x3dtlh";
    b.semanticId = "row/k7epn5";
    check(semanticHash(a.semanticId) == semanticHash(b.semanticId));
    ctx.RenderFrame(root, list, 240, 100);
    const auto first = drawnId(ctx, list, a.nodeId(), a.semanticId);
    const auto second = drawnId(ctx, list, b.nodeId(), b.semanticId);
    check(first != second);
    check(semanticHash(a.semanticId) == first);
    check(semanticHash(b.semanticId) == second);
    check(semanticHash(std::string_view(b.semanticId)) == first);
    ctx.RenderFrame(root, list, 240, 100);
    check(ctx.retainedHits == 1);
    check(drawnId(ctx, list, b.nodeId(), b.semanticId) == second);
    b.visible = false;
    ctx.RenderFrame(root, list, 240, 100);
    check(!ctx.frameSemanticId(second));
    b.visible = true;
    b.semanticId = a.semanticId;
    ctx.RenderFrame(root, list, 240, 100);
    check(semanticHash(a.semanticId) != semanticHash(b.semanticId));
    check(ctx.frameSemanticId(semanticHash(b.semanticId))->nodeId == b.nodeId());
    check(ctx.frameSemanticId(semanticHash(a.semanticId))->nodeId == a.nodeId());
}

void checkAnnouncement(const Observer& obs, std::string_view title) {
    check(obs.lastFull == obs.latest);
    check(obs.changes.has_value());
    const auto& delta = *obs.changes;
    check(delta.baseRevision == obs.latest->revision);
    check(delta.nextRevision == obs.latest->revision);
    check(delta.upserts.empty() && delta.removed.empty() && !delta.focusedId);
    check(delta.announcements.size() == 1);
    check(delta.announcements.front().title == title);
}

void snapshots(gfx::FontFace font) {
    Scene s(font);
    Observer obs, another;
    s.ctx.addSemanticSnapshotObserver(&obs);
    s.ctx.addSemanticSnapshotObserver(&obs);
    auto& panel = s.root.emplace<Widget>();
    auto& button = panel.emplace<Button>("Old");
    auto& label = panel.emplace<Label>("To remove");
    auto removed = label.nodeId();
    s.render();
    const auto initial = obs.latest;
    check(obs.calls == 1 && !obs.changes);
    check(initial->rootId == s.root.nodeId());
    check(initial->layoutRevision == s.ctx.layoutRevision);
    check(initial->nodes.size() == 4);
    check(initial->nodes[0].children == std::vector<NodeId>{panel.nodeId()});
    check(initial->nodes[1].children == std::vector<NodeId>{button.nodeId(), removed});
    check(initial->nodes[2].parentId == panel.nodeId());
    check(initial->nodes[2].id == button.nodeId());
    s.ctx.addSemanticSnapshotObserver(&another);
    button.accessibleName = "New";
    panel.take(label);
    s.ctx.focus(&button);
    s.ctx.announce("Changed", "Detail", false);
    s.render();
    check(another.calls == 2);
    checkAnnouncement(another, "Changed");
    check(initial->nodes[2].name == "Old");
    check(obs.latest->find(button.nodeId())->name == "New");
    check(obs.changes.has_value());
    const auto& delta = *obs.changes;
    check(delta.baseRevision == initial->revision);
    check(delta.nextRevision == obs.latest->revision);
    check(delta.upserts.size() == 2);
    check(delta.removed == std::vector<NodeId>{removed});
    check(delta.focusedId == button.nodeId());
    check(delta.announcements.size() == 1);
    check(!delta.announcements.front().polite);
    s.ctx.requestSemanticResync(&obs);
    s.render();
    check(obs.calls == 3 && !obs.changes);
    check(another.calls == 2);
    s.ctx.removeSemanticSnapshotObserver(&obs);
    s.ctx.focus(nullptr);
    s.render();
    check(obs.calls == 3);
    check(another.changes->focusedId == kInvalidNodeId);
    s.ctx.requestSemanticResync(&another);
    s.ctx.announce("Resynced");
    s.render();
    check(another.calls == 5);
    checkAnnouncement(another, "Resynced");
}

void generatedPaths(gfx::FontFace font) {
    Scene s(font);
    auto& panel = s.root.emplace<Widget>();
    panel.emplace<Label>("Hidden").visible = false;
    auto& label = panel.emplace<Label>("Visible");
    s.render();
    const auto first = s.ctx.semanticSnapshot();
    check(first->find(label.nodeId())->semanticId == "/@0/@0/@1");
    panel.semanticId = "settings/long-panel-name";
    s.render();
    const auto next = s.ctx.semanticSnapshot();
    check(next->find(label.nodeId())->semanticId == "settings/long-panel-name/@1");
    check(next->find(panel.nodeId())->children == std::vector<NodeId>{label.nodeId()});
    check(first->find(label.nodeId())->semanticId == "/@0/@0/@1");
}

void checkPublicLeaf(const SemanticSnapshot& snapshot, const Label& label) {
    const auto* node = snapshot.find(label.nodeId());
    check(node && node->name == label.accessibleName);
    check(!node->sensitive && !node->text && !node->tableCell);
    check(node->rowKey.empty() && node->children.empty() && node->value.empty());
}

void snapshotStorage(gfx::FontFace font) {
    Scene s(font);
    auto& password = s.root.emplace<LineEdit>("private");
    password.passwordMode = true;
    auto& table = s.root.emplace<TableView>();
    table.setColumns({{"a", "Name", 140.f}});
    table.setRows({{"First"}, {"Second"}});
    auto& label = s.root.emplace<Label>("End");
    const auto row = makeVirtualNodeId(table.virtualOwnerSlot(), 0);
    const auto cell = makeVirtualCellNodeId(table.virtualOwnerSlot(), 0, 0);
    s.ctx.focus(&password);
    s.render();
    const auto original = s.ctx.semanticSnapshot();
    check(original->find(cell) && original->find(cell)->parentId == row);
    check(original->focusedId == password.nodeId());
    s.ctx.focus(nullptr);
    for (unsigned i = 0; i < 12; ++i) {
        password.visible = (i % 3 == 0);
        table.visible = (i % 4 < 2);
        label.accessibleName = "End " + std::to_string(i);
        s.render();
        const auto next = s.ctx.semanticSnapshot();
        check(!next->focusedId && next->nodes.back().id == label.nodeId());
        checkPublicLeaf(*next, label);
        check(bool(next->find(cell)) == table.visible);
        check(bool(next->find(password.nodeId())) == password.visible);
    }
    s.root.visible = false;
    s.render();
    check(!s.ctx.semanticSnapshot()->rootId && s.ctx.semanticSnapshot()->nodes.empty());
    check(original->find(label.nodeId())->name == "End");
    check(original->find(row)->children == std::vector<NodeId>{cell});
    check(original->find(password.nodeId())->text->password);
}

void legacyReplacement(gfx::FontFace font) {
    Scene s(font);
    BufferedA11yObserver legacy;
    s.ctx.addAccessibilityObserver(&legacy);
    auto& crumbs = s.root.emplace<Breadcrumb>();
    crumbs.semanticId = "path";
    crumbs.setItems({"Old"});
    s.render();
    legacy.clear();
    crumbs.setItems({"New"});
    s.render();
    std::vector<A11yUpdate> item;
    for (const auto& update : legacy.drain())
        if (update.semanticId == "path/item_0") item.push_back(update);
    check(item.size() == 2);
    check(item[0].kind == A11yUpdateKind::Removed && item[0].name == "Old");
    check(item[1].kind == A11yUpdateKind::Created && item[1].name == "New");
}

void privacy(gfx::FontFace font) {
    Scene s(font);
    BufferedA11yObserver legacy;
    Observer observer;
    s.ctx.addAccessibilityObserver(&legacy);
    s.ctx.addSemanticSnapshotObserver(&observer);
    auto& edit = s.root.emplace<LineEdit>("secret");
    edit.semanticId = "password";
    edit.passwordMode = true;
    auto& overlay = s.root.emplace<Widget>();
    overlay.isDevToolsOverlay = true;
    auto& child = overlay.emplace<Button>("Inspector");
    s.ctx.focus(&edit);
    s.render();
    auto snap = observer.latest;
    check(snap->nodes.size() == 2);
    check(!snap->find(overlay.nodeId()) && !snap->find(child.nodeId()));
    auto* n = snap->find(edit.nodeId());
    check(n && n->text && n->text->password);
    check(n->value.empty());
    edit.setText("more secret");
    s.ctx.focus(&child);
    s.render();
    check(observer.latest->focusedId == kInvalidNodeId);
    check(observer.changes->upserts.size() == 1);
    check(observer.changes->upserts.front().value.empty());
    s.ctx.requestA11yResync();
    s.render();
    check(legacy.pendingCount() > 0);
    for (const auto& update : legacy.drain()) {
        check(update.value.empty());
        check(update.name != "Inspector");
    }
}

void actions(gfx::FontFace font) {
    Scene s(font);
    auto& panel = s.root.emplace<Widget>();
    auto& button = panel.emplace<Button>("Click");
    int clicks{};
    auto connection = button.clicked.connect([&] { ++clicks; });
    s.render();
    auto click = s.request(button.nodeId(), SemanticAction::Click);
    auto invalid = click;
    ++invalid.windowGeneration;
    check(!s.perform(invalid));
    invalid = click;
    --invalid.expectedRevision;
    check(!s.perform(invalid));
    invalid = click;
    invalid.action = SemanticAction::Toggle;
    check(!s.perform(invalid));
    invalid.action = static_cast<SemanticAction>(actionBit(click.action) | actionBit(SemanticAction::Focus));
    check(!s.perform(invalid));
    panel.states.enabled = false;
    check(!s.perform(click));
    panel.states.enabled = true;
    check(s.perform(click));
    check(clicks == 1);
    check(s.perform(s.request(button.nodeId(), SemanticAction::Focus)));
    check(s.ctx.focused() == &button);
    check(s.ctx.focusVisible());
    check(s.ctx.lastFocusReason() == FocusReason::Accessibility);
    s.render();
    check(!s.perform(click));
    button.focusPolicy = FocusPolicy::None;
    s.render();
    const auto* node = s.ctx.semanticSnapshot()->find(button.nodeId());
    check(node && !node->states.focusable && !node->states.focused);
    check(!(node->actions & actionBit(SemanticAction::Focus)));
    check(!s.perform(s.request(button.nodeId(), SemanticAction::Focus)));
    auto current = s.request(button.nodeId(), SemanticAction::Click);
    panel.take(button);
    check(!s.perform(current));
}

void modalActions(gfx::FontFace font) {
    Scene s(font);
    auto& behind = s.root.emplace<Button>("Behind");
    auto& list = s.root.emplace<VirtualList>();
    list.setItems({{"a", "First", {}}, {"b", "Second", {}}});
    const auto row = makeVirtualNodeId(list.virtualOwnerSlot(), 1);
    s.render();
    const auto click = s.request(behind.nodeId(), SemanticAction::Click);
    auto dialog = std::make_unique<ModalDialog>("Options");
    auto& inside = dialog->buttonBar.emplace<Button>("Inside");
    s.root.push(std::move(dialog), s.ctx);
    check(!s.perform(click));
    s.render();
    check(!s.perform(s.request(behind.nodeId(), SemanticAction::Click)));
    check(!s.perform(s.request(behind.nodeId(), SemanticAction::Focus)));
    check(!s.perform(s.request(row, SemanticAction::Select)));
    check(list.currentIndex() != 1);
    check(s.perform(s.request(inside.nodeId(), SemanticAction::Click)));
    check(s.root.close(s.ctx));
    s.render();
    check(s.perform(s.request(behind.nodeId(), SemanticAction::Click)));
    check(s.perform(s.request(row, SemanticAction::Select)));
    check(list.currentIndex() == 1);
}

void controlActions(gfx::FontFace font) {
    Scene s(font);
    auto& toggle = s.root.emplace<CheckBox>("Option");
    auto& radio = s.root.emplace<RadioButton>("Choice");
    auto& edit = s.root.emplace<LineEdit>("abc");
    auto& slider = s.root.emplace<Slider>(0.f, 10.f, 3.f, 1.f);
    s.render();
    check(s.perform(s.request(toggle.nodeId(), SemanticAction::Toggle)));
    check(toggle.states.checked);
    check(!(s.ctx.semanticSnapshot()->find(radio.nodeId())->actions & actionBit(SemanticAction::Toggle)));
    check(!s.perform(s.request(radio.nodeId(), SemanticAction::Toggle)));
    check(s.perform(s.request(radio.nodeId(), SemanticAction::Select)));
    check(radio.states.checked);
    auto selection = s.request(edit.nodeId(), SemanticAction::SetTextSelection);
    selection.selCaret = 2;
    check(s.perform(selection));
    check(edit.selectedText() == "ab");
    auto text = s.request(edit.nodeId(), SemanticAction::SetValue);
    text.stringArg = "changed";
    check(s.perform(text));
    check(edit.text() == text.stringArg);
    edit.readOnly = true;
    check(!s.perform(text));
    check(s.ctx.semanticSnapshot()->find(slider.nodeId())->range->value == 3);
    check(s.perform(s.request(slider.nodeId(), SemanticAction::Increment)));
    check(slider.value() == 4);
    auto value = s.request(slider.nodeId(), SemanticAction::SetValue);
    value.numberArg = 8;
    check(s.perform(value));
    check(slider.value() == 8);
}

void virtualRows(gfx::FontFace font) {
    Scene s(font);
    auto& list = s.root.emplace<VirtualList>();
    list.semanticId = "row";
    list.setItems({{"1x3dtlh", "A", {}}, {"k7epn5", "B", {}}, {"3", "C", {}}, {"4", "D", {}}});
    auto& table = s.root.emplace<TableView>();
    table.setColumns({{"a", "Name", 140.f}});
    table.setRows({{"A"}, {"B"}});
    auto& tree = s.root.emplace<TreeView>();
    tree.setRoots({{"root", "Root", {}, {{"child", "Child", {}, {}, false}}, true},
                   {"sibling", "Sibling", {}, {}, false}});
    s.render();
    auto snap = s.ctx.semanticSnapshot();
    auto id = makeVirtualNodeId(list.virtualOwnerSlot(), 1);
    auto first = drawnId(s.ctx, s.list, makeVirtualNodeId(list.virtualOwnerSlot(), 0), list.itemId(0));
    check(drawnId(s.ctx, s.list, id, list.itemId(1)) != first);
    check(snap->find(id)->parentId == list.nodeId());
    check(s.perform(s.request(id, SemanticAction::Select)));
    check(list.currentIndex() == 1);
    auto row = makeVirtualNodeId(table.virtualOwnerSlot(), 1);
    check(snap->find(row)->role == SemanticRole::TableRow);
    check(s.perform(s.request(row, SemanticAction::Select)));
    check(table.selectedRow() == 1);
    auto parent = makeVirtualNodeId(tree.virtualOwnerSlot(), 0);
    auto child = makeVirtualNodeId(tree.virtualOwnerSlot(), 1);
    auto sibling = makeVirtualNodeId(tree.virtualOwnerSlot(), 2);
    check(snap->find(child)->parentId == parent);
    check(snap->find(parent)->children == std::vector<NodeId>{child});
    check(snap->find(sibling)->posInSet == 2 && snap->find(sibling)->setSize == 2);
    check(s.perform(s.request(parent, SemanticAction::Collapse)));
    check(!s.perform(s.request(child, SemanticAction::Select)));
    list.scrollTo(48);
    s.render();
    auto next = s.ctx.semanticSnapshot();
    check(next->find(id)->states.selected);
    check(!next->find(child));
    check(next->find(parent)->children.empty());
    check(next->find(sibling)->name == "Sibling");
    check(s.perform(s.request(sibling, SemanticAction::Select)));
    check(tree.selectedId() == "sibling");
}

void rowKeys(gfx::FontFace font) {
    Scene s(font);
    Observer obs;
    s.ctx.addSemanticSnapshotObserver(&obs);
    auto& list = s.root.emplace<VirtualList>();
    list.semanticId = "keys/list";
    list.setItems({{"alpha", "Alpha", {}}, {"beta", "Beta", {}}});
    auto& table = s.root.emplace<TableView>();
    table.setColumns({{"a", "Name", 140.f}});
    table.setRows({{"Alpha"}, {"Beta"}});
    auto& tree = s.root.emplace<TreeView>();
    tree.setRoots({{"root", "Root", {}, {{"child", "Child", {}, {}, false}}, true}});
    s.render();
    auto snap = s.ctx.semanticSnapshot();
    const auto listRow0 = makeVirtualNodeId(list.virtualOwnerSlot(), 0);
    const auto listRow1 = makeVirtualNodeId(list.virtualOwnerSlot(), 1);
    const auto tableRow0 = makeVirtualNodeId(table.virtualOwnerSlot(), 0);
    const auto tableRow1 = makeVirtualNodeId(table.virtualOwnerSlot(), 1);
    const auto treeRow0 = makeVirtualNodeId(tree.virtualOwnerSlot(), 0);
    const auto treeRow1 = makeVirtualNodeId(tree.virtualOwnerSlot(), 1);
    check(snap->find(listRow0)->rowKey == "alpha");
    check(snap->find(listRow1)->rowKey == "beta");
    check(snap->find(treeRow0)->rowKey == "root");
    check(snap->find(treeRow1)->rowKey == "child");
    check(snap->find(tableRow0)->rowKey == table.rowKey(0));
    check(snap->find(tableRow0)->rowKey.starts_with("row:"));
    check(snap->find(tableRow0)->rowKey.size() == 20);
    const std::string alphaKey = snap->find(tableRow0)->rowKey;
    const std::string betaKey = snap->find(tableRow1)->rowKey;
    check(!alphaKey.empty() && !betaKey.empty() && alphaKey != betaKey);

    list.setItems({{"beta", "Beta", {}}, {"alpha", "Alpha", {}}});
    table.setRows({{"Beta"}, {"Alpha"}});
    s.render();
    auto moved = s.ctx.semanticSnapshot();
    check(moved->find(listRow0)->rowKey == "beta");
    check(moved->find(listRow1)->rowKey == "alpha");
    check(moved->find(tableRow0)->rowKey == betaKey);
    check(moved->find(tableRow1)->rowKey == alphaKey);
    check(obs.changes.has_value());
    bool upserted0 = false, upserted1 = false;
    for (const auto& upsert : obs.changes->upserts) {
        upserted0 |= upsert.id == tableRow0;
        upserted1 |= upsert.id == tableRow1;
    }
    check(upserted0 && upserted1);

    const auto revision = table.modelRevision();
    table.setRowKeyProvider([](std::size_t row) { return "key/" + std::to_string(row); });
    check(table.modelRevision() > revision);
    s.render();
    check(s.ctx.semanticSnapshot()->find(tableRow0)->rowKey == "key/0");
    check(s.ctx.semanticSnapshot()->find(tableRow1)->rowKey == "key/1");
    check(table.rowKey(table.rowCount()).empty());

    TableView throwing;
    throwing.setColumns({{"a", "Name", 140.f}});
    throwing.setRows({{"Alpha"}});
    const auto fallback = throwing.rowKey(0);
    throwing.setRowKeyProvider([](std::size_t) -> std::string { throw std::runtime_error("bad key"); });
    check(throwing.rowKey(0) == fallback);
}

void sensitivityMetadata(gfx::FontFace font) {
    Scene s(font);
    auto& box = s.root.emplace<Widget>();
    box.semanticId = "sensitive/box";
    box.sensitiveData = true;
    auto& child = box.emplace<Label>("Child");
    child.semanticId = "sensitive/child";
    auto& list = s.root.emplace<VirtualList>();
    list.sensitiveData = true;
    list.setItems({{"alpha", "Alpha", {}}});
    auto& table = s.root.emplace<TableView>();
    table.sensitiveData = true;
    table.setColumns({{"a", "Name", 140.f}});
    table.setRows({{"Alpha"}});
    auto& tree = s.root.emplace<TreeView>();
    tree.sensitiveData = true;
    tree.setRoots({{"root", "Root", {}, {}, false}});
    auto& edit = s.root.emplace<LineEdit>("secret");
    edit.passwordMode = true;
    auto& hint = edit.emplace<Label>("Private hint");
    auto& plain = s.root.emplace<Label>("Plain");
    plain.semanticId = "plain";
    s.render();
    auto snap = s.ctx.semanticSnapshot();
    check(snap->find(box.nodeId())->sensitive);
    check(snap->find(child.nodeId())->sensitive);
    check(snap->find(edit.nodeId())->sensitive);
    check(snap->find(hint.nodeId())->sensitive);
    check(!snap->find(plain.nodeId())->sensitive);
    check(snap->find(makeVirtualNodeId(list.virtualOwnerSlot(), 0))->sensitive);
    check(snap->find(makeVirtualNodeId(table.virtualOwnerSlot(), 0))->sensitive);
    check(snap->find(makeVirtualNodeId(tree.virtualOwnerSlot(), 0))->sensitive);
}

void sensitiveInvalidatesRetained(gfx::FontFace font) {
    UiContext ctx(font);
    gfx::DrawList list;
    FlexBox root(Direction::Column);
    auto& row = root.emplace<FlexBox>(Direction::Row);
    row.semanticId = "retained/row";
    auto& label = row.emplace<Label>("Sensitive child");
    label.semanticId = "retained/label";
    ctx.RenderFrame(root, list, 200, 80);
    ctx.RenderFrame(root, list, 200, 80);
    check(ctx.retainedHits == 1);
    row.sensitiveData = true;
    ctx.RenderFrame(root, list, 200, 80);
    check(ctx.retainedHits == 1);
    check(ctx.semanticSnapshot()->find(row.nodeId())->sensitive);
    check(ctx.semanticSnapshot()->find(label.nodeId())->sensitive);
    ctx.RenderFrame(root, list, 200, 80);
    check(ctx.retainedHits == 2);
    row.sensitiveData = false;
    ctx.RenderFrame(root, list, 200, 80);
    check(ctx.retainedHits == 2);
    check(!ctx.semanticSnapshot()->find(row.nodeId())->sensitive);
    check(!ctx.semanticSnapshot()->find(label.nodeId())->sensitive);
}

void truncationMetadata(gfx::FontFace font) {
    UiContext ctx(font);
    gfx::DrawList list;
    FlexBox root(Direction::Column);
    auto& label = root.emplace<Label>("A very long label that cannot fit inside this narrow frame");
    label.semanticId = "truncated/label";
    ctx.RenderFrame(root, list, 48, 40);
    check(label.textTruncated);
    const auto* node = ctx.semanticSnapshot()->find(label.nodeId());
    check(node);
    check(node->textTruncated);
}

void frameTimings(gfx::FontFace font) {
    UiContext ctx(font);
    gfx::DrawList list;
    FlexBox root(Direction::Column);
    root.emplace<Label>("Timing");
    ctx.RenderFrame(root, list, 200, 80);
    check(std::isfinite(ctx.lastMeasureArrangeUs));
    check(std::isfinite(ctx.lastPaintTreeUs));
    check(ctx.lastMeasureArrangeUs >= 0.0);
    check(ctx.lastPaintTreeUs >= 0.0);
    ctx.RenderFrame(root, list, 200, 80);
    check(ctx.retainedHits == 1);
    check(ctx.lastMeasureArrangeUs == 0.0);
    check(std::isfinite(ctx.lastPaintTreeUs));
    check(ctx.lastPaintTreeUs >= 0.0);
}

void staleModels(gfx::FontFace font) {
    Scene s(font);
    auto& table = s.root.emplace<TableView>();
    table.setColumns({{"a", "Name", 140.f}});
    table.setRows({{"Old"}});
    s.render();
    const auto row = makeVirtualNodeId(table.virtualOwnerSlot(), 0);
    auto stale = s.request(row, SemanticAction::Select);
    table.setRows({{"Replacement"}});
    check(!s.perform(stale));
    s.render();
    check(!s.perform(stale));
    const auto current = s.request(row, SemanticAction::Select);
    check(current.expectedRevision > stale.expectedRevision);
    ++s.ctx.windowGeneration;
    check(!s.perform(current));
    s.render();
    check(!s.perform(current));
    check(s.perform(s.request(row, SemanticAction::Select)));
}

void drawText(UiContext& ctx) {
    gfx::DrawList list;
    Painter painter(list);
    check(ctx.text(painter, {0, 0, 28, 40}, "Long label for truncation", ctx.theme.text));
}

void caches(gfx::FontFace font) {
    UiContext a(font);
    UiContext b(a.textResources());
    drawText(a);
    check(a.shapeMisses > 0 && a.ellipsizeMisses == 1);
    b.scale = 2;
    drawText(b);
    check(b.shapeMisses > 0 && b.ellipsizeMisses == 1);
    b.shapeMisses = b.ellipsizeMisses = 0;
    b.scale = 1;
    drawText(b);
    b.scale = 2;
    drawText(b);
    check(b.shapeMisses == 0 && b.ellipsizeMisses == 0);
    b.baseDirection = LayoutDirection::Inherit;
    drawText(b);
    check(b.shapeMisses == 0 && b.ellipsizeMisses == 0);
    b.baseDirection = LayoutDirection::Rtl;
    drawText(b);
    check(b.shapeMisses > 0 && b.ellipsizeMisses == 1);
    b.shapeMisses = 0;
    b.language = "ar";
    drawText(b);
    check(b.shapeMisses > 0 && b.ellipsizeMisses == 2);
    b.shapeMisses = 0;
    b.scale = 2.00001f;
    drawText(b);
    check(b.shapeMisses == 0 && b.ellipsizeMisses == 2);
    a.addFallbackFont(font);
    drawText(b);
    check(b.shapeMisses > 0 && b.ellipsizeMisses == 3);
}

void retainedScales(gfx::FontFace font) {
    UiContext a(font);
    UiContext b(a.textResources());
    FlexBox root(Direction::Column);
    root.emplace<Label>("Text");
    gfx::DrawList list;
    a.RenderFrame(root, list, 200, 80);
    b.scale = 2;
    check(b.width("Text") > 0);
    a.RenderFrame(root, list, 200, 80);
    check(a.retainedHits == 1);
    a.shapeMisses = 0;
    a.scale = 2;
    check(a.width("Text") > 0);
    a.scale = 1;
    a.RenderFrame(root, list, 200, 80);
    check(a.retainedHits == 1 && a.shapeMisses == 0);
    a.RenderFrame(root, list, 200, 80);
    check(a.retainedHits == 2);
}

void tableCellSemantics(gfx::FontFace font) {
    Scene s(font);
    auto& table = s.root.emplace<TableView>();
    table.semanticId = "mail/list";
    table.setColumns({{"from", "From", 120.f}, {"subject", "Subject", 180.f}});
    table.setRows({{"alice@example.com", "Hello"}, {"bob@example.com", "Re: Hello"}});
    table.setRowKeyProvider([](std::size_t row) { return "msg-" + std::to_string(row); });
    s.render();
    auto snap = s.ctx.semanticSnapshot();
    const auto row0 = makeVirtualNodeId(table.virtualOwnerSlot(), 0);
    const auto cell00 = makeVirtualCellNodeId(table.virtualOwnerSlot(), 0, 0);
    const auto cell01 = makeVirtualCellNodeId(table.virtualOwnerSlot(), 0, 1);
    const auto* rNode = snap->find(row0);
    const auto* c0 = snap->find(cell00);
    const auto* c1 = snap->find(cell01);
    check(rNode != nullptr);
    check(c0 != nullptr);
    check(c1 != nullptr);
    check(rNode->children == std::vector<NodeId>{cell00, cell01});
    check(c0->role == SemanticRole::TableCell);
    check(c0->parentId == row0);
    check(c0->rowKey == "msg-0");
    check(c0->value == "alice@example.com");
    check(c1->value == "Hello");
    check(c0->tableCell.has_value());
    check(c0->tableCell->rowIndex == 0);
    check(c0->tableCell->colIndex == 0);
    check(c0->tableCell->headerText == "From");
    check(!c0->tableCell->multiSelected);
    check(c1->tableCell->colIndex == 1);
    check(c1->tableCell->headerText == "Subject");
    check(s.perform(s.request(cell01, SemanticAction::Select)));
    check(table.selectedRow() == 0);

    table.sensitiveData = true;
    s.render();
    const auto* secRow = s.ctx.semanticSnapshot()->find(row0);
    const auto* secCell = s.ctx.semanticSnapshot()->find(cell00);
    check(secRow != nullptr);
    check(secRow->sensitive);
    check(secRow->name == "Row 1");
    check(secCell != nullptr);
    check(secCell->sensitive);
    check(secCell->value.empty());
    check(secCell->rowKey.empty());
    check(secRow->rowKey.empty());
    check(secCell->name.empty());
    check(secCell->tableCell->headerText.empty());
}

void virtualTableCells(gfx::FontFace font) {
    Scene s(font);
    Observer observer;
    auto& table = s.root.emplace<TableView>();
    table.setColumns({{"a", "A", 320.f}, {"b", "B", 320.f}});
    unsigned calls = 0;
    table.setVirtualModel(1, [&](std::size_t, std::size_t col) {
        ++calls;
        return "value " + std::to_string(col);
    });
    s.render();
    check(calls == 1);
    s.ctx.addSemanticSnapshotObserver(&observer);
    table.scrollTo(320.f, 0.f);
    s.render();
    const auto first = makeVirtualCellNodeId(table.virtualOwnerSlot(), 0, 0);
    const auto second = makeVirtualCellNodeId(table.virtualOwnerSlot(), 0, 1);
    check(!observer.latest->find(first));
    const auto* cell = observer.latest->find(second);
    check(cell && cell->value == "value 1");
    check(cell->clippedBounds.x == table.bounds.x);
    const auto stale = s.request(second, SemanticAction::Select);
    calls = 0;
    table.setVirtualModel(1, [&](std::size_t, std::size_t) {
        if (++calls == 2) table.setColumns({});
        return "old";
    });
    check(!s.perform(stale));
    s.render();
    check(calls == 2);
    check(!observer.latest->find(second));
    check(observer.latest->find(table.nodeId())->children.empty());
}

void unobservedSnapshots(gfx::FontFace font) {
    Scene s(font);
    auto& first = s.root.emplace<Label>("Stable");
    s.render();
    const auto original = s.ctx.semanticSnapshot();
    s.render();
    check(s.ctx.semanticSnapshot() == original);
    const auto old = first.nodeId();
    s.root.take(first).reset();
    auto& next = s.root.emplace<Label>("Stable");
    s.render();
    const auto replacement = s.ctx.semanticSnapshot();
    check(replacement->revision > original->revision && !replacement->find(old));
    check(replacement->find(next.nodeId()));
    auto& rich = s.root.emplace<RichText>();
    rich.setSpans({{"Text", false, false, false, false, std::nullopt, {}}});
    s.render();
    auto request = s.request(rich.nodeId(), SemanticAction::SetTextSelection);
    request.selCaret = 3;
    check(s.perform(request));
    next.accessibleName = "Changed";
    s.render();
    check(s.ctx.semanticSnapshot()->find(rich.nodeId())->text->caretByte == 3);
    s.root.take(rich).reset();
    s.render();
    check(s.ctx.semanticSnapshot()->nodes.size() == 2);
}

void documentSelection(gfx::FontFace font) {
    Scene s(font);
    Observer observer;
    s.ctx.addSemanticSnapshotObserver(&observer);
    auto& rich = s.root.emplace<RichText>();
    rich.setSpans({{"é😀!", false, false, false, false, std::nullopt, {}}});
    s.render();
    auto request = s.request(rich.nodeId(), SemanticAction::SetTextSelection);
    request.selAnchor = 2;
    request.selCaret = 3;
    check(!s.perform(request));
    request.selCaret = 8;
    check(!s.perform(request));
    request.selCaret = 6;
    auto old = observer.latest;
    check(s.perform(request));
    check(!s.perform(request));
    check(old->find(rich.nodeId())->text->caretByte == 0);
    check(observer.latest->find(rich.nodeId())->text->caretByte == 6);
    check(observer.latest->find(rich.nodeId())->text->anchorByte == 2);
    check(observer.changes && observer.changes->upserts.size() == 1);
    s.render();
    check(s.ctx.semanticSnapshot()->find(rich.nodeId())->text->caretByte == 6);
    auto stale = s.request(rich.nodeId(), SemanticAction::SetTextSelection);
    rich.setSpans({{"changed", false, false, false, false, std::nullopt, {}}});
    check(!s.perform(stale));
    s.render();
    check(observer.latest->find(rich.nodeId())->text->caretByte == 0);
}

void richTextSemantics(gfx::FontFace font) {
    Scene s(font);
    auto& rich = s.root.emplace<RichText>();
    rich.semanticId = "mail/body";
    rich.setSpans({
        {"Hello ", false, false, false, false, std::nullopt, {}},
        {"world", true, true, false, false, std::nullopt, [] {}},
    });
    s.render();
    const auto* node = s.ctx.semanticSnapshot()->find(rich.nodeId());
    check(node != nullptr);
    check(node->text.has_value());
    check(node->value == "Hello world");
    check(node->text->readOnly);
    check(node->text->ranges.size() == 2);
    check(node->text->ranges[0].startByte == 0);
    check(node->text->ranges[0].endByte == 6);
    check(node->text->ranges[1].bold);
    check(node->text->ranges[1].italic);
    check(node->text->ranges[1].link);

    rich.sensitiveData = true;
    s.render();
    const auto* sec = s.ctx.semanticSnapshot()->find(rich.nodeId());
    check(sec != nullptr);
    check(sec->sensitive);
    check(sec->value.empty());
    check(sec->name.empty());
    check(!(sec->actions & actionBit(SemanticAction::SetTextSelection)));
    check(sec->text.has_value());
    check(sec->text->ranges.empty());
    check(sec->text->lengthBytes == 0);
}

void unchangedNonRetainedSemantics(const gfx::FontFace& font) {
    Scene s(font);
    Observer observer;
    s.ctx.addSemanticSnapshotObserver(&observer);
    auto& edit = s.root.emplace<TextEdit>("hello world");
    edit.semanticId = "doc/edit";
    s.render();
    const auto passesAfterFirst = s.ctx.semanticPasses;
    const auto callsAfterFirst = observer.calls;

    s.render();
    s.render();
    check(s.ctx.semanticPasses == passesAfterFirst);
    check(observer.calls == callsAfterFirst);

    edit.select(2, 5);
    s.render();
    check(s.ctx.semanticPasses == passesAfterFirst + 1);
    check(observer.calls == callsAfterFirst + 1);
    const auto* node = s.ctx.semanticSnapshot()->find(edit.nodeId());
    check(node && node->text && node->text->anchorByte == 2 && node->text->caretByte == 5);

    edit.insert("!");
    s.render();
    check(s.ctx.semanticPasses == passesAfterFirst + 2);
    check(observer.latest->find(edit.nodeId())->value == "he! world");
}

} // namespace

int main() {
    try {
        auto font = gfx::FontFace::loadFile(NUSKI_TEST_FONT);
        check(font.has_value());
        identity();
        collisions(*font);
        snapshots(*font);
        generatedPaths(*font);
        snapshotStorage(*font);
        legacyReplacement(*font);
        privacy(*font);
        actions(*font);
        modalActions(*font);
        controlActions(*font);
        virtualRows(*font);
        rowKeys(*font);
        sensitivityMetadata(*font);
        sensitiveInvalidatesRetained(*font);
        truncationMetadata(*font);
        frameTimings(*font);
        staleModels(*font);
        caches(*font);
        retainedScales(*font);
        tableCellSemantics(*font);
        virtualTableCells(*font);
        documentSelection(*font);
        unobservedSnapshots(*font);
        richTextSemantics(*font);
        unchangedNonRetainedSemantics(*font);
    } catch (const std::exception& ex) {
        std::cerr << ex.what() << '\n';
        return 1;
    }
}
