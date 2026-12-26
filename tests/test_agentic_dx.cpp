// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/agent/agent_bridge.h>
#include <nuski/ui/controls.h>
#include <nuski/ui/data_views.h>
#include <nuski/ui/text_controls.h>
#include <nuski/ui/virtual_list.h>

#include <iostream>
#include <map>
#include <stdexcept>

namespace {
using namespace nuski;
using namespace nuski::ui;
using agent::AgentBridge;
using Json = core::JsonValue;
using Object = Json::Object;
using Array = Json::Array;
using Integer = std::int64_t;
using Font = gfx::FontFace;

void check(bool passed, const char* expression, int line) {
    if (!passed) throw std::runtime_error(std::string(expression) + " at " + std::to_string(line));
}
#define CHECK(expr) check((expr), #expr, __LINE__)

template<class T>
const T& as(const Json& value) {
    if (auto v = value.getIf<T>()) return *v;
    throw std::runtime_error(value.serialize());
}

const Json& get(const Json& value, const char* key) {
    return as<Object>(value).at(key);
}

Json call(AgentBridge& bridge, std::string_view method, Object params = {}, std::string_view error = {}) {
    auto response = bridge.handleRequest(Object{{"jsonrpc", "2.0"}, {"id", 1}, {"method", method},
                                                {"params", std::move(params)}});
    if (!error.empty()) {
        if (!as<Object>(response).contains("error") || get(get(response, "error"), "message") != Json(error))
            throw std::runtime_error(std::string(method) + " expected " + std::string(error) +
                                     ", received " + response.serialize());
        if (error == "NOT_ACTIONABLE") CHECK(get(get(response, "error"), "code") == Json(-32002));
        if (error == "Invalid params") CHECK(get(get(response, "error"), "code") == Json(-32602));
        return get(get(response, "error"), "data");
    }
    if (!as<Object>(response).contains("result")) throw std::runtime_error(response.serialize());
    return get(response, "result");
}

Object target(std::string id) {
    return {{"semanticId", std::move(id)}};
}

Json act(AgentBridge& bridge, Object selector, std::string name, Object args = {},
         std::string_view error = {}) {
    args["target"] = std::move(selector);
    args["action"] = std::move(name);
    return call(bridge, "agent.act", std::move(args), error);
}

Json snapshot(AgentBridge& bridge) {
    return call(bridge, "tree.snapshot", {{"format", "json"}, {"geometry", true}});
}

void observation(Font font) {
    UiContext ctx(font);
    FlexBox root(Direction::Column);
    root.semanticId = "root";
    auto& group = root.emplace<FlexBox>();
    group.semanticId = "group";
    auto& save = group.emplace<Button>("A\"B\\C\nD");
    save.semanticId = "save";
    root.emplace<Label>("Note");
    AgentBridge bridge(root, ctx, 320, 140);
    auto hello = call(bridge, "session.hello");
    for (auto method : {"tree.snapshot", "tree.diff", "node.inspect", "agent.act"})
        CHECK(get(hello, "capabilities").serialize().find(method) != std::string::npos);
    auto all = call(bridge, "tree.snapshot");
    CHECK(as<std::string>(get(all, "text")).find("A\\\"B\\\\C\\nD") != std::string::npos);
    CHECK(get(all, "refCount") == Json(4));
    CHECK(bridge.findRef("e3").value().nodeId == save.nodeId());
    CHECK(bridge.currentRefs().size() == 4);
    CHECK(bridge.committedSnapshot() == ctx.semanticSnapshot());
    CHECK(!ctx.accessibilityObserver());
    auto only = call(bridge, "tree.snapshot", {{"actionableOnly", true}});
    CHECK(as<std::string>(get(only, "text")).find("- Button") != std::string::npos);
    CHECK(as<std::string>(get(only, "text")).find("Note") == std::string::npos);
    auto sub = call(bridge, "tree.snapshot", {{"rootRef", "e2"}, {"maxDepth", 0}});
    CHECK(sub.serialize().find("group") != std::string::npos);
    CHECK(sub.serialize().find("save") == std::string::npos);
    auto first = call(bridge, "tree.snapshot", {{"rootId", "group"}, {"limit", 1}});
    CHECK(get(first, "nextCursor") == Json(1));
    auto next = call(bridge, "tree.snapshot", {{"rootId", std::to_string(group.nodeId())},
                                                {"cursor", 1}, {"geometry", true}});
    CHECK(next.serialize().find("ref=e3") != std::string::npos);
    save.accessibleName = std::string(400, 'x');
    auto small = call(bridge, "tree.snapshot", {{"maxBytes", 256}});
    CHECK(as<std::string>(get(small, "text")).size() <= 256);
    CHECK(get(small, "nextCursor") == Json(2));
    call(bridge, "tree.snapshot", {{"maxBytes", 262145}}, "Invalid params");
    call(bridge, "tree.snapshot", {{"limit", 0}}, "Invalid params");
}

void privacy(Font font) {
    UiContext ctx(font);
    FlexBox root(Direction::Column);
    auto& pwd = root.emplace<LineEdit>("private-password");
    pwd.passwordMode = true;
    auto& note = root.emplace<Label>("private-caption");
    note.sensitiveData = true;
    note.value = "private-value";
    root.emplace<Label>("Echo private-password");
    AgentBridge bridge(root, ctx, 320, 160, false);
    auto initial = snapshot(bridge);
    CHECK(initial.serialize().find("private-") == std::string::npos);
    CHECK(!as<Object>(as<Array>(get(initial, "nodes")).at(1)).contains("value"));
    CHECK(bridge.findRef("e3").value().name == "[redacted]");
    CHECK(call(bridge, "tree.snapshot").serialize().find("private-") == std::string::npos);
    pwd.visible = false;
    note.accessibleName = "private-update";
    ctx.announce("Copy", "private-password");
    auto diff = call(bridge, "tree.diff", {{"sinceRevision", get(initial, "snapshotRevision")}});
    CHECK(diff.serialize().find("private-") == std::string::npos);
    CHECK(as<Array>(get(diff, "announcements")).size() == 1);
    LineEdit plain("normal-value");
    AgentBridge redacted(plain, ctx, 200, 40);
    CHECK(snapshot(redacted).serialize().find("normal-value") == std::string::npos);
}

using Nodes = std::map<std::string, Json>;

void applyNodes(Nodes& nodes, const Json& array) {
    for (const auto& n : as<Array>(array)) nodes[as<std::string>(get(n, "nodeId"))] = n;
}

void differences(Font font) {
    UiContext ctx(font);
    FlexBox root(Direction::Column);
    auto& title = root.emplace<Label>("A");
    auto& gone = root.emplace<Button>("Gone");
    auto& added = root.emplace<Button>("Added");
    added.visible = false;
    AgentBridge bridge(root, ctx, 240, 120);
    auto a = snapshot(bridge);
    title.accessibleName = "intermediate";
    gone.visible = false;
    CHECK(bridge.settle());
    title.accessibleName = "B";
    added.visible = true;
    ctx.focus(&added);
    auto b = snapshot(bridge);
    auto diff = call(bridge, "tree.diff", {{"sinceRevision", get(a, "snapshotRevision")}});
    CHECK(get(diff, "resync") == Json(false));
    CHECK(get(diff, "nextRevision") == get(b, "snapshotRevision"));
    CHECK(get(diff, "focusedId") == Json(std::to_string(added.nodeId())));
    CHECK(as<Array>(get(diff, "removed")).size() == 1);
    Nodes actual, expected;
    applyNodes(actual, get(a, "nodes"));
    for (const auto& id : as<Array>(get(diff, "removed"))) actual.erase(as<std::string>(id));
    applyNodes(actual, get(diff, "upserts"));
    applyNodes(expected, get(b, "nodes"));
    CHECK(actual == expected);
    for (int i = 0; i < 9; ++i) {
        title.accessibleName = std::to_string(i);
        CHECK(bridge.settle());
    }
    auto late = call(bridge, "tree.diff", {{"sinceRevision", get(b, "snapshotRevision")}});
    CHECK(get(late, "resync") == Json(true));
    CHECK(get(get(late, "snapshot"), "format") == Json("aria"));
    auto current = Integer(bridge.snapshotRevision());
    ctx.announce("large", std::string(262144, 'A'));
    CHECK(get(call(bridge, "tree.diff", {{"sinceRevision", current}}), "resync") == Json(true));
    current = Integer(bridge.snapshotRevision());
    ++ctx.windowGeneration;
    CHECK(get(call(bridge, "tree.diff", {{"sinceRevision", current}}), "resync") == Json(true));
}

void clickUpsert(AgentBridge& bridge, const Json& diff, ToggleSwitch& added) {
    CHECK(get(diff, "resync") == Json(false));
    Nodes changed;
    applyNodes(changed, get(diff, "upserts"));
    const auto& node = changed.at(std::to_string(added.nodeId()));
    act(bridge, {{"ref", get(node, "ref")}}, "click");
    CHECK(added.states.checked);
}

void publishedRefs(Font font) {
    UiContext ctx(font);
    FlexBox root(Direction::Column);
    auto& added = root.emplace<ToggleSwitch>("New");
    added.semanticId = "new";
    added.visible = false;
    auto& original = root.emplace<ToggleSwitch>("Original");
    AgentBridge bridge(root, ctx, 240, 120);
    auto initial = snapshot(bridge);
    const auto& oldRef = get(as<Array>(get(initial, "nodes")).at(1), "ref");
    added.visible = true;
    CHECK(get(call(bridge, "node.inspect", target("new")), "ref") == Json(""));
    CHECK(get(call(bridge, "node.inspect", {{"nodeId", Integer(added.nodeId())}}), "ref") == Json(""));
    act(bridge, {{"ref", oldRef}}, "click");
    CHECK(original.states.checked);
    CHECK(!added.states.checked);

    auto diff = call(bridge, "tree.diff", {{"sinceRevision", get(initial, "snapshotRevision")}});
    clickUpsert(bridge, diff, added);
    CHECK(original.states.checked);
}

void actionDiffRefs(Font font) {
    UiContext ctx(font);
    FlexBox root(Direction::Column);
    auto& show = root.emplace<Button>("Show");
    show.semanticId = "show";
    auto& added = root.emplace<ToggleSwitch>("New");
    added.visible = false;
    show.keep(show.clicked.connect([&added] { added.visible = true; }));
    AgentBridge bridge(root, ctx, 240, 120);
    snapshot(bridge);
    auto receipt = act(bridge, target("show"), "click", {{"includeDiff", true}});
    clickUpsert(bridge, get(receipt, "diff"), added);
}

void inspection(Font font) {
    UiContext ctx(font);
    FlexBox root(Direction::Row, 3, 2);
    auto& button = root.emplace<Button>("Save");
    button.semanticId = "save";
    button.preferred.width = 180;
    button.flexShrink = 0;
    AgentBridge bridge(root, ctx, 120, 50);
    auto info = call(bridge, "node.inspect", target("save"));
    CHECK(get(info, "ref") == Json("e2"));
    CHECK(get(get(info, "parent"), "layoutKind") == Json("FlexBox"));
    CHECK(get(get(info, "parent"), "direction") == Json("row"));
    CHECK(as<double>(get(get(info, "clipping"), "overflowX")) > 0);
    CHECK(as<Integer>(get(get(info, "paint"), "primCount")) > 0);
    CHECK(as<Integer>(get(get(info, "paint"), "glyphPrimCount")) > 0);
    CHECK(!info.serialize().empty());
    GridBox grid({GridTrack::fr(1), GridTrack::fr(1)}, 4);
    auto& cell = grid.emplace<Label>("Cell");
    AgentBridge gridBridge(grid, ctx, 240, 60);
    auto item = call(gridBridge, "node.inspect", {{"nodeId", Integer(cell.nodeId())}});
    CHECK(get(get(item, "parent"), "layoutKind") == Json("GridBox"));
    CHECK(get(get(item, "parent"), "columns") == Json(2));
}

void busyButton(Font font) {
    UiContext ctx(font);
    FlexBox root;
    auto& button = root.emplace<ToggleButton>("Pin");
    button.semanticId = "pin";
    button.setLoading(true);
    AgentBridge bridge(root, ctx, 160, 40);
    for (auto method : {"input.click", "node.invoke"}) {
        auto blocked = call(bridge, method, {{"id", "pin"}, {"diagnostics", true}}, "NOT_ACTIONABLE");
        CHECK(get(blocked, "reason") == Json("loading"));
    }
    auto blocked = act(bridge, target("pin"), "click", {}, "NOT_ACTIONABLE");
    CHECK(get(blocked, "reason") == Json("loading"));
    act(bridge, target("pin"), "toggle", {{"mode", "semantic"}}, "NOT_ACTIONABLE");
    act(bridge, target("pin"), "focus", {{"mode", "semantic"}});
    CHECK(ctx.focused() == &button && !button.states.checked);
    button.setLoading(false);
    act(bridge, target("pin"), "toggle", {{"mode", "semantic"}});
    CHECK(button.states.checked);
}

void controls(Font font) {
    UiContext ctx(font);
    FlexBox root;
    auto& spacer = root.emplace<Widget>();
    spacer.preferred.width = 10;
    auto& toggle = root.emplace<ToggleSwitch>("Option");
    toggle.semanticId = "option";
    AgentBridge bridge(root, ctx, 320, 50);
    snapshot(bridge);
    auto ref = bridge.findRef("e3").value();
    spacer.preferred.width = 45;
    Object byRef{{"ref", ref.ref}};
    Object expect{{"nodeFingerprint", std::to_string(ref.fingerprint)}};
    auto receipt = act(bridge, byRef, "click", {{"expect", expect}, {"includeDiff", true}});
    CHECK(toggle.states.checked);
    CHECK(toggle.bounds.x != ref.bounds.x);
    CHECK(get(receipt, "applied") == Json(true));
    CHECK(get(get(receipt, "diff"), "resync") == Json(false));
    act(bridge, target("option"), "toggle", {{"mode", "semantic"}});
    CHECK(!toggle.states.checked);
    snapshot(bridge);
    toggle.accessibleName = "Changed";
    act(bridge, byRef, "click", {}, "CONTENT_MISMATCH");
    act(bridge, target("option"), "click", {{"expect", expect}}, "CONTENT_MISMATCH");
    act(bridge, byRef, "click", {{"expect", Object{{"revision", 0}}}}, "STALE");
    CHECK(!toggle.states.checked);
    act(bridge, byRef, "click", {{"expect", Object{{"allowContentChange", true}}}});
    CHECK(toggle.states.checked);
}

void failures(Font font) {
    UiContext ctx(font);
    Widget root;
    auto& first = root.emplace<Button>("First");
    first.semanticId = "same";
    auto& second = root.emplace<Button>("Second");
    second.semanticId = "same";
    AgentBridge bridge(root, ctx, 160, 40);
    auto dup = act(bridge, target("same"), "click", {}, "AMBIGUOUS_ID");
    CHECK(as<Array>(get(dup, "matches")).size() == 2);
    second.semanticId = "blocker";
    auto covered = act(bridge, target("same"), "click", {}, "OCCLUDED");
    CHECK(get(get(covered, "occludedBy"), "semanticId") == Json("blocker"));
    CHECK(as<Object>(covered).contains("probedPoint"));
    second.states.enabled = false;
    auto disabled = act(bridge, target("blocker"), "click", {}, "NOT_ACTIONABLE");
    CHECK(get(disabled, "reason") == Json("disabled"));
    act(bridge, {{"ref", "e1"}, {"nodeId", 1}}, "click", {}, "Invalid params");
}

void moved(AgentBridge& bridge, std::string key) {
    auto data = act(bridge, {{"ref", "e2"}}, "select", {{"mode", "semantic"}}, "ROW_MOVED");
    CHECK(get(data, "rowKey") == Json(key));
    CHECK(get(data, "expectedNodeId") != get(data, "resolvedNodeId"));
}

void selectKey(AgentBridge& bridge, std::string key, bool reveal = false) {
    act(bridge, {{"ownerSemanticId", "owner"}, {"rowKey", key}}, "select",
        {{"mode", "semantic"}, {"scrollIntoView", reveal}});
}

void lists(Font font) {
    UiContext ctx(font);
    VirtualList list({{"a", "Alpha", ""}, {"b", "Beta", ""}, {"c", "Gamma", ""}});
    list.semanticId = "owner";
    AgentBridge bridge(list, ctx, 200, 96);
    snapshot(bridge);
    CHECK(bridge.findRef("e2").value().ownerNodeId == list.nodeId());
    list.setItems({{"b", "Beta", ""}, {"a", "Alpha", ""}, {"c", "Gamma", ""}});
    moved(bridge, "a");
    call(bridge, "node.inspect", {{"ref", "e2"}}, "ROW_MOVED");
    call(bridge, "tree.snapshot", {{"rootRef", "e2"}}, "ROW_MOVED");
    CHECK(list.currentIndex() == VirtualList::none);
    act(bridge, {{"ref", "e2"}}, "select", {{"expect", Object{{"allowRowMove", true}}}});
    CHECK(list.currentIndex() == 1);
    selectKey(bridge, "a");
    CHECK(list.currentIndex() == 1);
    selectKey(bridge, "c", true);
    CHECK(list.currentIndex() == 2);
    CHECK(list.offset() > 0);
}

void deletedRow(Font font) {
    UiContext ctx(font);
    VirtualList list({{"a", "Alpha", ""}, {"b", "Beta", ""}});
    AgentBridge bridge(list, ctx, 200, 96);
    snapshot(bridge);
    list.setItems({{"b", "Beta", ""}});
    auto data = act(bridge, {{"ref", "e2"}}, "select", {{"mode", "semantic"}}, "NOT_ACTIONABLE");
    CHECK(get(data, "reason") == Json("row_not_found"));
    CHECK(list.currentIndex() == VirtualList::none);
}

void invalidRevealExpectations(Font font) {
    UiContext ctx(font);
    VirtualList list({{"a", "Alpha", ""}, {"b", "Beta", ""}, {"c", "Gamma", ""}});
    list.semanticId = "owner";
    AgentBridge bridge(list, ctx, 200, 48);
    snapshot(bridge);
    for (auto field : {"nodeFingerprint", "rowKey"}) {
        act(bridge, {{"ownerSemanticId", "owner"}, {"rowKey", "c"}}, "select",
            {{"mode", "semantic"}, {"scrollIntoView", true}, {"expect", Object{{field, false}}}},
            "Invalid params");
        CHECK(list.offset() == 0);
        CHECK(list.currentIndex() == VirtualList::none);
    }
    selectKey(bridge, "c", true);
    CHECK(list.offset() > 0);
}

void customRowGeometry(Font font) {
    UiContext ctx(font);
    TableView table;
    table.semanticId = "owner";
    table.setColumns({{"key", "Key"}});
    table.setHeaderHeight(20);
    table.setRowHeight(48);
    table.setRows(std::vector<std::vector<std::string>>(60, {"item"}));
    table.setRowKeyProvider([](size_t i) { return std::to_string(i); });
    AgentBridge bridge(table, ctx, 240, 130);
    snapshot(bridge);
    auto first = bridge.findRef("e2").value();
    CHECK(first.clippedBounds.y == table.bodyBounds().y);
    CHECK(first.clippedBounds.height == table.rowHeight());
    selectKey(bridge, "20", true);
    CHECK(table.selectedRow() == 20);
    CHECK(table.rowBounds(20).bottom() <= table.bodyBounds().bottom());
    CHECK(table.cellBounds(20, 0).y == table.rowBounds(20).y);
}

void customTreeGeometry(Font font) {
    UiContext ctx(font);
    TreeView tree;
    tree.semanticId = "owner";
    tree.setRowHeight(53);
    std::vector<TreeView::Node> rows;
    for (int i = 0; i < 60; ++i) rows.push_back({std::to_string(i), "node", "", {}, false});
    tree.setRoots(std::move(rows));
    AgentBridge bridge(tree, ctx, 240, 130);
    snapshot(bridge);
    selectKey(bridge, "20", true);
    CHECK(tree.selectedId() == "20");
    CHECK(tree.rowBounds(20).bottom() <= tree.bounds.bottom());
}

void tables(Font font) {
    UiContext ctx(font);
    TableView table;
    table.semanticId = "owner";
    table.setColumns({{"key", "Key"}});
    table.setRows({{"a"}, {"b"}});
    std::vector<std::string> keys{"a", "b"};
    table.setRowKeyProvider([&](size_t i) { return keys.at(i); });
    AgentBridge bridge(table, ctx, 200, 130);
    snapshot(bridge);
    table.setRows({{"b"}, {"a"}});
    std::swap(keys[0], keys[1]);
    moved(bridge, "a");
    CHECK(table.selectedRow() == TableView::kNone);
    selectKey(bridge, "a");
    CHECK(table.selectedRow() == 1);
}

void sensitiveTableMove(Font font) {
    UiContext ctx(font);
    TableView table;
    table.sensitiveData = true;
    table.setColumns({{"key", "Key"}});
    table.setRows({{"a"}, {"b"}});
    std::vector<std::string> keys{"private-alpha", "private-beta"};
    table.setRowKeyProvider([&](size_t i) { return keys.at(i); });
    AgentBridge bridge(table, ctx, 200, 130, false);
    CHECK(snapshot(bridge).serialize().find("private-") == std::string::npos);
    auto row = bridge.findRef("e2").value();
    CHECK(row.name == "[redacted]" && row.rowKey.empty());
    CHECK(bridge.currentRefs().at(1).rowKey.empty());
    CHECK(ctx.semanticSnapshot()->find(row.nodeId)->rowKey.empty());
    table.setRows({{"b"}, {"a"}});
    std::swap(keys[0], keys[1]);
    const auto error = act(bridge, {{"ref", row.ref}}, "select", {{"mode", "semantic"}}, "ROW_MOVED");
    CHECK(error.serialize().find("private-") == std::string::npos);
    CHECK(table.selectedRow() == TableView::kNone);
    const Object follow{{"mode", "semantic"}, {"expect", Object{{"allowRowMove", true}}}};
    keys[0] = "private-alpha";
    auto ambiguous = act(bridge, {{"ref", row.ref}}, "select", follow, "NOT_ACTIONABLE");
    CHECK(get(ambiguous, "reason") == Json("ambiguous_row_key"));
    keys = {"private-beta", "private-gamma"};
    auto missing = act(bridge, {{"ref", row.ref}}, "select", follow, "NOT_ACTIONABLE");
    CHECK(get(missing, "reason") == Json("row_not_visible"));
    CHECK(table.selectedRow() == TableView::kNone);
    keys[1] = "private-alpha";
    act(bridge, {{"ref", row.ref}}, "select", follow);
    CHECK(table.selectedRow() == 1);
}

void trees(Font font) {
    UiContext ctx(font);
    TreeView tree;
    tree.semanticId = "owner";
    TreeView::Node one{"a", "Alpha", "", {}, false};
    TreeView::Node two{"b", "Beta", "", {}, false};
    tree.setRoots({one, two});
    AgentBridge bridge(tree, ctx, 200, 100);
    snapshot(bridge);
    tree.setRoots({two, one});
    moved(bridge, "a");
    CHECK(tree.selectedId().empty());
    selectKey(bridge, "a");
    CHECK(tree.selectedId() == "a");
}

void reveal(Font font) {
    UiContext ctx(font);
    ScrollArea scroll;
    auto& column = scroll.emplace<FlexBox>(Direction::Column);
    column.emplace<Widget>().preferred.height = 300;
    auto& bottom = column.emplace<ToggleSwitch>("Bottom");
    bottom.semanticId = "bottom";
    AgentBridge bridge(scroll, ctx, 200, 80);
    act(bridge, target("bottom"), "click", {}, "NOT_ACTIONABLE");
    act(bridge, target("bottom"), "click", {{"scrollIntoView", true}});
    CHECK(scroll.offset() > 0);
    CHECK(bottom.states.checked);
}

void viewport(Font font) {
    UiContext ctx(font);
    LineEdit edit;
    edit.semanticId = "edit";
    AgentBridge bridge(edit, ctx, 240, 50);
    auto view = call(bridge, "view.configure", {{"direction", "rtl"}, {"reducedMotion", true}});
    CHECK(get(view, "direction") == Json("rtl"));
    CHECK(ctx.baseDirection == LayoutDirection::Rtl);
    CHECK(ctx.reducedMotion);
    call(bridge, "view.configure", {{"direction", "auto"}}, "Invalid params");
    call(bridge, "view.configure", {{"reducedMotion", 1}}, "Invalid params");
    act(bridge, target("edit"), "type", {{"text", "hello"}});
    CHECK(edit.text() == "hello");
    act(bridge, target("edit"), "setValue", {{"mode", "semantic"}, {"value", "world"}});
    CHECK(edit.text() == "world");
    auto counters = call(bridge, "perf.counters");
    CHECK(get(counters, "layoutUs") == Json(ctx.lastMeasureArrangeUs));
    CHECK(get(counters, "paintUs") == Json(ctx.lastPaintTreeUs));
    CHECK(bridge.hasCoherentPixels());
    CHECK(bridge.pixels().width() == bridge.viewportWidth());
}
} // namespace

int main() {
    try {
        auto font = Font::loadFile(NUSKI_TEST_FONT).value();
        for (auto test : {observation, privacy, differences, publishedRefs, actionDiffRefs,
                          inspection, controls, busyButton, failures, lists, deletedRow, invalidRevealExpectations,
                          tables, customRowGeometry, customTreeGeometry, sensitiveTableMove, trees, reveal, viewport}) test(font);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    return 0;
}
