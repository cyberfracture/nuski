#include <nuski/ui/data_views.h>
#include <nuski/ui/desktop_controls.h>
#include <nuski/ui/overlays.h>
#include <nuski/ui/rich_controls.h>
#include <nuski/ui/text_controls.h>
#include <nuski/ui/virtual_list.h>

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
    s.render();
    check(!s.perform(click));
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
    auto& slider = s.root.emplace<Slider>(0, 10, 3, 1);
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

} // namespace

int main() {
    try {
        auto font = gfx::FontFace::loadFile(NUSKI_TEST_FONT);
        check(font.has_value());
        identity();
        collisions(*font);
        snapshots(*font);
        legacyReplacement(*font);
        privacy(*font);
        actions(*font);
        modalActions(*font);
        controlActions(*font);
        virtualRows(*font);
        staleModels(*font);
        caches(*font);
        retainedScales(*font);
    } catch (const std::exception& ex) {
        std::cerr << ex.what() << '\n';
        return 1;
    }
}
