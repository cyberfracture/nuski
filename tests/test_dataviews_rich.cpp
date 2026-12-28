// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/ui/data_views.h>
#include <nuski/ui/dsl.h>
#include <nuski/ui/item_model.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <source_location>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

using namespace nuski;
using namespace nuski::ui;

namespace {

void check(bool ok, std::source_location at = std::source_location::current()) {
    if (!ok) throw std::runtime_error(std::string(at.file_name()) + ":" + std::to_string(at.line()));
}

void selection() {
    KeyedSelectionModel model;
    int changes = 0;
    auto connection = model.selectionChanged.connect([&] { ++changes; });
    model.selectOnly("c");
    model.selectOnly("c");
    check(changes == 1);
    model.selectRange(model.anchorKey(), "a", {"a", "b", "c", "d"});
    check(model.anchorKey() == "c" && model.focusKey() == "a");
    check(model.selectedKeys().size() == 3);
    model.selectRange("missing", "b", {"a", "b"});
    check(changes == 2);
    model.reconcile({"c", "a"});
    check(model.anchorKey() == "c" && model.focusKey() == "a");
    check(!model.isSelected("b"));
    model.reconcile({"a"});
    check(model.anchorKey().empty() && model.focusKey() == "a");
    model.toggleKey("a");
    check(model.effectiveSelectedCount() == 0);
    model.clear();
    check(model.focusKey().empty());
}

void allKeys() {
    KeyedSelectionModel model;
    model.selectAll({"", "a", "b", "c", "b", ""});
    check(model.selectedKeys().size() == 3);
    check(model.anchorKey() == "a" && model.focusKey() == "b");
    check(model.selectedKeys().contains(std::string_view{"c"}));
    model.selectAll({"a", "b", "a"});
    check(model.isSelected("b") && model.focusKey() == "a");
    model.selectAll({"", ""});
    check(model.selectedKeys().empty() && model.anchorKey().empty() && model.focusKey().empty());
}

void frozenSelection() {
    KeyedSelectionModel model;
    model.setSelectAllMode(true, 100000);
    check(model.selectAllActive() && model.selectedKeys().empty());
    check(model.isSelected("99999"));
    model.toggleKey("99999");
    model.toggleKey("5");
    check(model.excludedKeys().contains("5") && !model.isSelected("99999"));
    check(model.effectiveSelectedCount() == 99998);
    model.reconcile({"5", "7"});
    check(model.focusKey() == "5" && model.anchorKey() == "5");
    check(model.effectiveSelectedCount() == 99999);
    model.toggleKey("5");
    check(model.excludedKeys().empty());
    check(model.effectiveSelectedCount() == 100000);
    model.selectOnly("7");
    check(!model.selectAllActive() && model.isSelected("7"));
    model.setSelectAllMode(true, 0);
    check(!model.isSelected("7"));
    model.setSelectAllMode(false, 0);
    check(!model.selectAllActive());
}

void key(Widget& widget, UiContext& ctx, Key code, std::uint8_t mods = window::ModNone) {
    KeyEvent event;
    event.key = code;
    event.pressed = true;
    event.mods = mods;
    check(widget.onKey(event, ctx));
}

void sparseRange() {
    std::vector<std::string> keys;
    for (int i = 0; i < 4096; ++i) keys.push_back(std::to_string(i));
    keys.insert(keys.begin() + 1, "");
    KeyedSelectionModel selection;
    selection.selectRange(keys.back(), keys.front(), keys);
    check(selection.selectedKeys().size() == 4096);
    check(selection.anchorKey() == "4095" && selection.focusKey() == "0");
    check(!selection.selectedKeys().contains(""));
}

void filteredUniverseEdits(ItemModel& model, TableView& table) {
    auto& selection = model.selection();
    const auto revision = selection.revision();
    int changes = 0;
    auto watch = selection.selectionChanged.connect([&] { ++changes; });
    check(model.insert({"new", {}}));
    check(selection.frozenTotalCount() == 6001);
    check(table.selectionModel().frozenTotalCount() == 6001);
    check(model.erase("new"));
    check(selection.frozenTotalCount() == 6000);
    check(table.selectionModel().frozenTotalCount() == 6000);
    check(changes == 0 && selection.revision() == revision);
}

void reverseSpan(TableView& table, UiContext& ctx) {
    table.selectRow(5000);
    key(table, ctx, Key::Home, window::ModShift);
    auto& selection = table.selectionModel();
    check(selection.anchorKey() == "5000" && selection.focusKey() == "0");
    check(selection.selectedKeys().empty() && selection.effectiveSelectedCount() == 5001);
    selection.toggleKey("2500");
    check(!selection.isSelected("2500") && selection.effectiveSelectedCount() == 5000);
    check(table.selectedRow() == TableView::kNone);
    selection.toggleKey("2500");
    check(selection.isSelected("2500") && selection.effectiveSelectedCount() == 5001);
    check(table.selectedRow() == 2500);
    selection.toggleKey("5999");
    check(selection.selectedKeys().contains("5999") && selection.effectiveSelectedCount() == 5002);
}

void largeSelections(UiContext& ctx) {
    auto model = std::make_shared<ItemModel>();
    for (int i = 0; i < 6000; ++i) check(model->insert({std::to_string(i), {}}));
    TableView table, other;
    table.setSelectionMode(SelectionMode::Extended);
    table.arrange({0, 0, 300, 180});
    ItemBinding binding(model, table), shared(model, other);
    auto& selection = model->selection();
    key(table, ctx, Key::A, window::ModCtrl);
    check(selection.selectAllActive() && selection.frozenTotalCount() == 6000);
    binding.setFilter([](const ItemRow& row) { return row.key.size() == 4; });
    key(table, ctx, Key::A, window::ModCtrl);
    check(selection.frozenTotalCount() == 6000);
    check(selection.effectiveSelectedCount() == 5000);
    check(!other.isRowSelected(999) && other.isRowSelected(1000));
    check(selection.selectedKeys().size() <= 4096);
    filteredUniverseEdits(*model, table);
    binding.setFilter({});
    reverseSpan(table, ctx);
    table.selectRow(500);
    key(table, ctx, Key::End, window::ModShift);
    check(selection.effectiveSelectedCount() == 5500 && selection.selectedKeys().size() <= 4096);
    binding.setSort([](const ItemRow& a, const ItemRow& b) { return a.key > b.key; });
    binding.setFilter([](const ItemRow& row) { return row.key != "505"; });
    check(model->insert({"added", {}}, 10));
    check(!selection.isSelected("added") && selection.isSelected("505"));
    check(model->erase("505"));
    check(model->erase("4"));
    check(model->insert({"505", {}}));
    check(!selection.isSelected("505") && selection.effectiveSelectedCount() == 5499);
    binding.setFilter({});
    check(!selection.isSelected("499") && selection.isSelected("500"));
    check(selection.selectedKeys().size() <= 4096);
    check(selection.isSelected("5999"));
    check(table.rowKey(table.selectedRow()) == "5999");
}

void largeScrollPrecision(UiContext& ctx) {
    constexpr std::size_t count = 100000;
    VirtualList cards{std::vector<VirtualList::Item>(count)};
    cards.cardStride = 105.375f;
    cards.setMode(VirtualList::Mode::Cards);
    cards.arrange({0, 0.25f, 150, 201.5f});
    cards.scrollTo(cards.maximum());
    TableView table;
    table.setRowHeight(cards.cardStride);
    table.setVirtualModel(count, {});
    // This maximum rounds down by a quarter pixel in the float scrollbar.
    table.arrange({0, 0.25f, 220, 245.75f});
    check(table.onPointer({214, 245, MouseButton::Left, true}, ctx));
    check(table.onPointer({214, 245, MouseButton::Left, false}, ctx));
    check(table.rowBounds(count - 1).bottom() == table.bounds.bottom());
    check(!table.canConsumeScroll(0, 1));
    for (int i = 0; i < 5; ++i) {
        check(cards.onScroll({0, 0, 0, -0.25f}, ctx));
        check(table.onScroll({0, 0, 0, -0.25f}, ctx));
    }
    check(std::abs(cards.itemBounds(count - 1).bottom() - cards.bounds.bottom() - 1.25f) < 0.5f);
    check(std::abs(table.rowBounds(count - 1).bottom() - table.bounds.bottom() - 1.25f) < 0.5f);
    check(cards.visibleRange().second == count && table.visibleRowRange().second == count);
}

void tableSelection(UiContext& ctx) {
    TableView table;
    std::vector<std::string> ids{"a", "b", "c", "d", "e"};
    table.setColumns({{"id", "ID"}});
    table.setVirtualModel(ids.size(), {});
    table.setRowKeyProvider([&](std::size_t row) { return ids.at(row); });
    table.setSelectionMode(SelectionMode::Extended);
    table.arrange({0, 0, 200, 240});
    auto click = [&](std::size_t row, std::uint8_t mods) {
        check(table.onPointer({40, table.rowBounds(row).y + 5, MouseButton::Left, true, mods}, ctx));
    };
    click(0, window::ModNone);
    click(2, window::ModCtrl);
    check(table.isRowSelected(0) && table.isRowSelected(2));
    click(4, window::ModShift);
    check(table.selectionModel().effectiveSelectedCount() == 3);
    check(!table.isRowSelected(0) && table.isRowSelected(3));
    key(table, ctx, Key::Up, window::ModShift);
    check(table.selectedRow() == 3 && !table.isRowSelected(4));
    key(table, ctx, Key::Down, window::ModShift);
    check(table.selectedRow() == 4);
    std::swap(ids[0], ids[4]);
    table.setVirtualModel(ids.size(), {});
    check(table.selectedRow() == 0 && !table.isRowSelected(4));
    key(table, ctx, Key::A, window::ModCtrl);
    check(table.selectionModel().effectiveSelectedCount() == ids.size());
    table.setSelectionMode(SelectionMode::Single);
    check(table.selectionModel().effectiveSelectedCount() == 1);
    table.setSelectionMode(SelectionMode::Multi);
    click(1, window::ModNone);
    check(table.selectionModel().effectiveSelectedCount() == 2);
    table.selectionModel().clear();
    check(table.selectedRow() == TableView::kNone);
}

void extendedRowDrag(const gfx::FontFace& font) {
    UiContext ctx(font);
    TableView table;
    table.setSelectionMode(SelectionMode::Extended);
    table.setColumns({{"id", "Title"}});
    table.setRows({{"A"}, {"B"}, {"C"}});
    table.selectionModel().selectAll({"0", "1"});
    std::size_t dragged = 0;
    table.setRowDragProvider([&](std::size_t row) {
        check(row == 0);
        dragged = table.selectionModel().effectiveSelectedCount();
        DragPayload payload;
        payload.payload.entries.push_back({"text/plain", {'a'}});
        return payload;
    });
    gfx::DrawList frame;
    ctx.RenderFrame(table, frame, 200, 180);
    const PointerButtonEvent press{40, 50, MouseButton::Left, true};
    const PointerButtonEvent release{40, 50, MouseButton::Left, false};
    check(ctx.dispatch(table, press));
    table.rowUpdated(1);
    ctx.dispatch(table, PointerMoveEvent{54, 50});
    check(ctx.isDragging() && dragged == 2);
    ctx.cancelDrag();
    ctx.dispatch(table, release);
    check(table.isRowSelected(0) && table.isRowSelected(1));

    check(ctx.dispatch(table, press));
    table.setRows({{"B"}, {"A"}, {"C"}});
    ctx.dispatch(table, release);
    check(table.isRowSelected(0) && table.isRowSelected(1));
    check(ctx.dispatch(table, press));
    check(table.isRowSelected(1));
    ctx.dispatch(table, release);
    check(table.isRowSelected(0) && !table.isRowSelected(1));
}

void replacedRowDuringPress(const gfx::FontFace& font) {
    UiContext ctx(font);
    TableView table;
    std::vector<std::string> keys{"A", "B", "C"};
    table.setSelectionMode(SelectionMode::Extended);
    table.setColumns({{"id", "Title"}});
    table.setVirtualModel(keys.size(), {});
    table.setRowKeyProvider([&](std::size_t row) { return keys.at(row); });
    bool requested = false;
    table.setRowDragProvider([&](std::size_t) {
        requested = true;
        return std::nullopt;
    });
    gfx::DrawList frame;
    ctx.RenderFrame(table, frame, 200, 180);
    table.selectionModel().selectAll({"A", "B"});
    for (bool move : {false, true}) {
        check(ctx.dispatch(table, PointerButtonEvent{40, 50, MouseButton::Left, true}));
        std::swap(keys[0], keys[1]);
        table.rowUpdated(0);
        table.rowUpdated(1);
        if (move) ctx.dispatch(table, PointerMoveEvent{54, 50});
        ctx.dispatch(table, PointerButtonEvent{40, 50, MouseButton::Left, false});
        check(!requested && table.isRowSelected(0) && table.isRowSelected(1));
    }
}

void extendedPressChanges(UiContext& ctx) {
    TableView table;
    table.setSelectionMode(SelectionMode::Extended);
    table.setColumns({{"id", "Title"}});
    table.setRows({{"A"}, {"B"}, {"C"}});
    table.setRowDragProvider([](std::size_t) { return std::nullopt; });
    table.arrange({0, 0, 200, 180});
    table.selectionModel().selectAll({"0", "1"});
    const PointerButtonEvent press{40, 50, MouseButton::Left, true};
    const PointerButtonEvent release{40, 50, MouseButton::Left, false};
    check(table.onPointer(press, ctx));
    table.onCancel();
    table.onPointer(release, ctx);
    check(table.isRowSelected(0) && table.isRowSelected(1));
    check(table.onPointer(press, ctx));
    table.selectRow(2);
    table.onPointer(release, ctx);
    check(table.selectedRow() == 2);
    check(table.onPointer({40, 50, MouseButton::Left, true, window::ModCtrl}, ctx));
    table.onPointer(release, ctx);
    check(table.isRowSelected(0) && table.isRowSelected(2));
    check(table.onPointer({40, 50, MouseButton::Left, true, window::ModNone, 2}, ctx));
    check(table.isRowSelected(0) && !table.isRowSelected(2));
}

void frozenPage(UiContext& ctx) {
    TableView table;
    table.setSelectionMode(SelectionMode::Extended);
    table.setColumns({{"id", "ID"}});
    table.setRows({{"a"}, {"b"}});
    table.arrange({0, 0, 200, 100});
    auto& model = table.selectionModel();
    model.setSelectAllMode(true, 100000);
    check(table.onPointer({40, 75, MouseButton::Left, true, window::ModCtrl}, ctx));
    check(!table.isRowSelected(1) && model.effectiveSelectedCount() == 99999);
    table.setRows({{"a"}});
    check(model.excludedKeys().contains("1"));
    key(table, ctx, Key::A, window::ModCtrl);
    check(model.selectAllActive() && model.effectiveSelectedCount() == 100000);
}

void virtualRefresh(UiContext& ctx) {
    TableView table;
    table.setColumns({{"subject", "Subject"}});
    table.setSelectionMode(SelectionMode::Extended);
    table.arrange({0, 0, 160, 194});
    std::size_t cells = 0, keys = 0;
    const auto provider = [&](std::size_t, std::size_t) {
        ++cells;
        return "subject";
    };
    table.setVirtualModel(100000, provider);
    std::size_t target = 2;
    table.setRowKeyProvider([&](std::size_t row) -> std::string {
        ++keys;
        if (row == target) return "chosen";
        return {};
    });
    table.selectRow(target);
    target = 4;
    keys = 0;
    table.setVirtualModel(100000, provider);
    check(cells == 0 && keys <= 6);
    check(table.selectedRow() == target);
    target = 99000;
    keys = 0;
    table.setVirtualModel(100000, provider);
    check(table.selectedRow() == TableView::kNone && table.isRowSelected(target));
    check(cells == 0 && keys <= 7);
    table.selectRow(target);
    check(table.selectedRow() == target);
    keys = 0;
    key(table, ctx, Key::A, window::ModCtrl);
    const auto& model = table.selectionModel();
    check(keys == 0 && cells == 0);
    check(model.selectAllActive() && model.selectedKeys().empty());
    check(model.effectiveSelectedCount() == 100000);
}

void indexRefresh(UiContext& ctx) {
    TableView table;
    table.setSelectionMode(SelectionMode::Extended);
    table.setVirtualModel(100000, {});
    auto& model = table.selectionModel();
    model.selectAll({"3", "100", "-2", "01", "3x", "18446744073709551616", "99999"});
    check(table.selectedRow() == 99999);
    table.setVirtualModel(100, {});
    check(model.selectedKeys().size() == 1 && table.isRowSelected(3));
    check(model.anchorKey() == "3" && model.focusKey().empty());
    check(table.selectedRow() == TableView::kNone);
    table.setVirtualModel(100000, {});
    key(table, ctx, Key::A, window::ModCtrl);
    check(model.selectAllActive() && table.isRowSelected(99999));
    model.toggleKey("99999");
    table.setVirtualModel(100000, {});
    check(!table.isRowSelected(99999) && model.effectiveSelectedCount() == 99999);
}

void ownedSelection(UiContext& ctx) {
    TableView table;
    table.setSelectionMode(SelectionMode::Extended);
    table.setRows({{"a"}, {"b"}});
    std::vector<std::string> keys{"a", "b"};
    table.setRowKeyProvider([&](std::size_t row) { return keys.at(row); });
    key(table, ctx, Key::A, window::ModCtrl);
    check(table.selectionModel().selectedKeys().size() == 2);
    keys = {"b"};
    table.setRows({{"b"}});
    check(table.selectedRow() == 0 && table.selectionModel().anchorKey().empty());
    table.clearSelection();
    table.setRowKeyProvider({});
    table.setRows(std::vector<std::vector<std::string>>(100000));
    key(table, ctx, Key::A, window::ModCtrl);
    check(table.selectionModel().selectAllActive() && table.isRowSelected(99999));
}

void virtualTable(UiContext& ctx) {
    TableView table;
    table.setColumns({{"subject", "Subject", 180}, {"time", "Time", 120}});
    auto state = table.saveColumnState();
    table.restoreColumnState({{"time", 1, false}, {"subject", 160, true}});
    check(table.totalWidth() == 160 && table.headerCellBounds(1).empty());
    check(table.resizeHandleBounds(1).empty());
    check(table.columns()[1].width == 60);
    table.setRowHeight(8);
    check(table.rowHeight() == 20);
    table.setRowHeight(40);
    table.setRowHeight(std::numeric_limits<float>::quiet_NaN());
    std::size_t reads = 0, paints = 0;
    table.setVirtualModel(100000, [&](std::size_t, std::size_t col) {
        check(col == 0);
        ++reads;
        return "subject";
    });
    table.selectionModel().setSelectAllMode(true, 100000);
    table.setCellDelegate([&](const CellPaintContext& cell) {
        ++paints;
        check(cell.text == "subject" && cell.selected);
        check(cell.bounds.height == 40 && cell.col == 0);
        cell.ctx.fill(cell.painter, cell.bounds, cell.ctx.theme.selection);
    });
    gfx::DrawList list;
    ctx.RenderFrame(table, list, 300, 194);
    table.scrollTo(0, table.maxScrollY());
    ctx.RenderFrame(table, list, 300, 194);
    check(table.visibleRowRange().first == 99996);
    check(paints == 8 && reads == paints);
    table.restoreColumnState(state);
    check(table.totalWidth() == 300);
    check(table.saveColumnState()[1].visible);
}

void tableHits(UiContext& ctx) {
    TableView table;
    table.setColumns({{"flag", "Flag", 80}, {"subject", "Subject", 200}});
    table.setRows({{"", "Mail"}});
    table.arrange({10, 20, 280, 120});
    table.tooltip = "table";
    table.hovered = true;
    float width = 20, height = 20;
    table.setCellHitProvider([&](std::size_t, std::size_t col, RectF cell) {
        std::vector<CellHitRegion> hits;
        if (!col) hits.push_back({"flag", {cell.x, cell.y, width, height}, "star", window::CursorShape::Grab});
        return hits;
    });
    int clicks = 0, menus = 0;
    table.keep(table.cellRegionClicked.connect([&](std::size_t row, std::size_t col, std::string id) {
        check(row == 0 && col == 0 && id == "flag");
        ++clicks;
    }));
    table.keep(table.rowContextMenuRequested.connect([&](std::size_t row, float, float) {
        check(row == 0);
        ++menus;
    }));
    check(table.onMove({15, 60}, ctx));
    check(!table.onMove({15, 60}, ctx));
    width = 24;
    check(table.onMove({15, 60}, ctx));
    height = 24;
    check(table.onMove({15, 60}, ctx));
    check(!table.onMove({15, 60}, ctx));
    check(table.cursorShape() == window::CursorShape::Grab && table.tooltip == "table");
    check(table.onPointer({15, 60, MouseButton::Left, true}, ctx));
    check(clicks == 1 && table.selectedRow() == TableView::kNone);
    check(table.onMove({55, 60}, ctx));
    check(table.tooltip == "table");
    check(table.onPointer({55, 60, MouseButton::Right, true}, ctx));
    table.selectRow(0);
    key(table, ctx, Key::F10, window::ModShift);
    check(menus == 2);
    table.setCellHitProvider([&](std::size_t, std::size_t, RectF cell) {
        table.setRows({});
        return std::vector<CellHitRegion>{{"flag", cell}};
    });
    check(table.onPointer({15, 60, MouseButton::Left, true}, ctx));
    check(clicks == 1 && table.selectedRow() == TableView::kNone);
}

void regionHover(UiContext& ctx) {
    TableView table;
    table.setColumns({{"flag", "Flag", 160}});
    table.setRows({{"Mail"}});
    table.setCellHitProvider([](std::size_t, std::size_t, RectF cell) {
        RectF flag{cell.right() - 20, cell.y, 20, 20};
        return std::vector<CellHitRegion>{{"flag", flag, "Star message", window::CursorShape::Grab}};
    });
    auto saved = ctx.theme.onTooltip;
    ctx.theme.onTooltip = ctx.theme.tooltip;
    gfx::DrawList list;
    ctx.RenderFrame(table, list, 160, 66);
    auto isTip = [&](const auto& prim) {
        return prim.kind == std::uint8_t(gfx::PrimKind::RoundedRect) &&
               prim.fill_rgba == ctx.theme.tooltip.rgba8();
    };
    check(ctx.dispatch(table, PointerMoveEvent{150, 45}));
    check(table.cursorShape() == window::CursorShape::Grab && table.tooltip.empty());
    ctx.RenderFrame(table, list, 160, 66);
    auto prims = list.prims();
    auto tip = std::find_if(prims.begin(), prims.end(), isTip);
    check(tip != prims.end());
    check(tip->x0 >= 0 && tip->x1 <= 160 && tip->y0 >= 0 && tip->y1 <= 66);
    auto glyph = std::find_if(tip + 1, prims.end(), [](const auto& prim) {
        return prim.kind == std::uint8_t(gfx::PrimKind::GlyphMask);
    });
    check(glyph != prims.end());
    check(contrast(Color::fromRgba8(glyph->fill_rgba), ctx.theme.tooltip) >= 4.5);
    check(ctx.dispatch(table, window::PointerLeaveEvent{}));
    check(table.cursorShape() == window::CursorShape::Default);
    ctx.RenderFrame(table, list, 160, 66);
    check(std::none_of(list.prims().begin(), list.prims().end(), isTip));
    check(ctx.dispatch(table, PointerMoveEvent{150, 45}));
    table.onCancel();
    ctx.RenderFrame(table, list, 160, 66);
    check(std::none_of(list.prims().begin(), list.prims().end(), isTip));
    check(table.cursorShape() == window::CursorShape::Default);
    ctx.theme.onTooltip = saved;
}

void tableModifiers(UiContext& ctx) {
    TableView table;
    table.setColumns({{"thread", "Thread"}});
    table.setRows({{"a"}, {"b"}, {"c"}});
    table.arrange({0, 0, 200, 160});
    table.setSelectionMode(SelectionMode::Extended);
    table.setRowMetaProvider([](std::size_t) { return TreeRowMeta{0, true, true}; });
    auto ignored = [&](Key code, std::uint8_t mods) {
        KeyEvent e;
        e.pressed = true;
        e.key = code;
        e.mods = mods;
        check(!table.onKey(e, ctx));
    };
    int activated = 0;
    table.keep(table.rowActivated.connect([&](std::size_t) { ++activated; }));
    auto twice = [&](std::uint8_t mods) {
        check(table.onPointer({55, 40, MouseButton::Left, true, mods, 2}, ctx));
    };
    twice(window::ModNone);
    ignored(Key::Left, window::ModCtrl);
    ignored(Key::Left, window::ModAlt);
    ignored(Key::A, window::ModCtrl | window::ModShift);
    ignored(Key::Return, window::ModShift);
    ignored(Key::Down, window::ModCtrl);
    ignored(Key::F10, window::ModCtrl | window::ModShift);
    twice(window::ModCtrl);
    check(!table.isRowSelected(0));
    twice(window::ModShift);
    check(table.isRowSelected(0));
    table.setSelectionMode(SelectionMode::Multi);
    twice(window::ModNone);
    check(!table.isRowSelected(0) && activated == 1);
}

void ignoredSelection(UiContext& ctx) {
    TableView table;
    table.setSelectionMode(SelectionMode::Extended);
    table.setColumns({{"thread", "Thread"}});
    table.setVirtualModel(3, {});
    table.arrange({0, 0, 200, 160});
    auto& model = table.selectionModel();
    model.setSelectAllMode(true, 1);
    model.toggleKey("0");
    check(table.onPointer({55, 108, MouseButton::Left, true, window::ModCtrl}, ctx));
    check(model.focusKey() == "0");
    key(table, ctx, Key::Down);
    check(table.selectedRow() == 1);
    table.clearSelection();
    table.setRowKeyProvider([](std::size_t row) { return row == 2 ? "" : std::to_string(row); });
    table.selectRow(0);
    check(table.onPointer({55, 108, MouseButton::Left, true, window::ModShift}, ctx));
    check(model.focusKey() == "0");
    key(table, ctx, Key::Down);
    check(table.selectedRow() == 1);
}

void offscreenFocus(UiContext& ctx, bool range) {
    TableView table;
    table.setSelectionMode(SelectionMode::Extended);
    table.setColumns({{"thread", "Thread"}});
    table.setVirtualModel(100, {});
    bool missingAnchor = false;
    table.setRowKeyProvider([&](std::size_t row) {
        if (missingAnchor && row == 0) return std::string{};
        return "k" + std::to_string(row);
    });
    table.arrange({0, 0, 200, 160});
    auto& model = table.selectionModel();
    model.setSelectAllMode(true, 1);
    model.toggleKey("k0");
    if (range) {
        missingAnchor = true;
        key(table, ctx, Key::Down, window::ModShift);
        missingAnchor = false;
    } else {
        check(table.onPointer({55, table.rowBounds(2).y + 5, MouseButton::Left, true, window::ModCtrl}, ctx));
    }
    check(model.focusKey() == "k0" && model.excludedKeys().contains("k0"));
    table.scrollTo(0, table.maxScrollY());
    check(table.visibleRowRange().first > 2);
    model.toggleKey("k0");
    check(table.selectedRow() == 0);
    key(table, ctx, Key::Down);
    check(table.selectedRow() == 1);
}

void clippedChevron(UiContext& ctx) {
    TableView table;
    table.setRows({{"Mail"}});
    table.setRowMetaProvider([](std::size_t) { return TreeRowMeta{3, true, false}; });
    int expansions = 0;
    table.keep(table.rowExpandedChanged.connect([&](std::size_t, bool) { ++expansions; }));
    table.arrange({0, 0, 200, 120});
    table.setColumns({{"thread", "Thread", 73}});
    check(table.chevronBounds(0).width == 13);
    check(table.onPointer({65, 45, MouseButton::Left, true}, ctx));
    check(expansions == 0 && table.selectedRow() == 0);
    table.setColumns({{"thread", "Thread", 74}});
    check(table.onPointer({65, 45, MouseButton::Left, true}, ctx));
    check(expansions == 1);
}

void threadedTable(UiContext& ctx) {
    TableView table;
    table.setColumns({{"flag", "Flag", 80}, {"thread", "Thread", 200}});
    table.setRows({{"", "Mail"}});
    bool expanded = false;
    table.setTreeColumn(1);
    table.setRowMetaProvider([&](std::size_t) { return TreeRowMeta{1, true, expanded}; });
    table.keep(table.rowExpandedChanged.connect([&](std::size_t row, bool open) {
        check(row == 0);
        expanded = open;
    }));
    gfx::DrawList list;
    ctx.RenderFrame(table, list, 280, 120);
    auto box = table.chevronBounds(0);
    check(box.x == 100);
    check(table.onPointer({box.x + 8, box.y + 8, MouseButton::Left, true}, ctx));
    check(expanded);
    table.selectRow(0);
    key(table, ctx, Key::Left);
    check(!expanded);
    key(table, ctx, Key::Right);
    check(expanded);
    table.setCellDelegate([&](const CellPaintContext&) { table.setColumns({}); });
    ctx.RenderFrame(table, list, 280, 120);
    check(table.columns().empty());
}

void treePaint(UiContext& ctx) {
    TreeView tree;
    int calls = 0;
    tree.setNodeIconProvider([&](std::string_view id, unsigned px) {
        check(id == "folder");
        ++calls;
        return icons::render(icons::folder, px);
    });
    tree.setRoots({{"inbox", "An extremely long folder name to elide", "detail", {}, false,
                    "folder", "123", true, true, true, true}});
    const auto& row = tree.visibleRows().front();
    check(row.bold && row.draggable && row.droppable);
    ctx.theme.onAccent = ctx.theme.accent;
    gfx::DrawList list;
    ctx.RenderFrame(tree, list, 190, 80);
    ctx.RenderFrame(tree, list, 190, 80);
    check(calls == 1);
    auto prims = list.prims();
    auto pill = std::find_if(prims.begin(), prims.end(), [&](const auto& prim) {
        return prim.fill_rgba == ctx.theme.accent.rgba8() &&
               prim.kind == std::uint8_t(gfx::PrimKind::RoundedRect);
    });
    check(pill != prims.end());
    check(pill->x1 == 180);
    auto glyph = pill + 1;
    check(glyph != prims.end() && glyph->kind == std::uint8_t(gfx::PrimKind::GlyphMask));
    check(contrast(Color::fromRgba8(glyph->fill_rgba), ctx.theme.accent) >= 4.5);
    std::size_t labels = 0;
    for (auto it = glyph; it != prims.end(); ++it) {
        if (it->kind != std::uint8_t(gfx::PrimKind::GlyphMask) || it->fill_rgba != ctx.theme.text.rgba8())
            continue;
        check(it->x1 <= pill->x0);
        ++labels;
    }
    check(labels > 0);
    ctx.RenderFrame(tree, list, 190, 80, 2);
    check(calls == 2);
    tree.setNodeIconProvider([&](std::string_view, unsigned) {
        tree.reconcileRoots({});
        tree.setNodeIconProvider({});
        return gfx::MaskImage{};
    });
    ctx.RenderFrame(tree, list, 190, 80);
    check(tree.visibleRows().empty());
}

void treeReconcile(UiContext& ctx) {
    TreeView tree;
    tree.arrange({0, 0, 200, 60});
    TreeView::Node root{"root", "Root", "", {{"child", "Child", "", {}, false}}, false};
    TreeView::Node other{"other", "Other", "", {}, false};
    tree.setRoots({root, other});
    tree.setExpanded("root", true);
    tree.selectId("child");
    tree.scrollTo(19);
    tree.reconcileRoots({other, root});
    check(tree.isExpanded("root") && tree.selectedId() == "child");
    check(tree.scrollY() == 19);
    int menus = 0;
    tree.keep(tree.contextMenuRequested.connect([&](std::string id, float, float) {
        check(id == "child");
        ++menus;
    }));
    check(tree.onPointer({50, 50, MouseButton::Right, true}, ctx));
    key(tree, ctx, Key::F10, window::ModShift);
    check(menus == 2);
    tree.setExpanded("root", false);
    tree.reconcileRoots({root});
    check(tree.selectedId() == "child" && !tree.isExpanded("root"));
    tree.reconcileRoots({other});
    check(tree.selectedId().empty() && tree.value.empty());
    check(tree.scrollY() == 0);
    TreeView::Node separator{};
    separator.separator = true;
    tree.reconcileRoots({separator, other});
    key(tree, ctx, Key::Home);
    check(tree.selectedId() == "other");
    check(!tree.onPointer({10, 10, MouseButton::Left, true}, ctx));
}

void treeKeyEvents(UiContext& ctx) {
    TreeView tree;
    tree.setRoots({{"a", "A", "", {}, false}, {"b", "B", "", {}, false}});
    KeyEvent event;
    event.pressed = true;
    event.key = Key::Left;
    check(!tree.onKey(event, ctx));
    event.key = Key::Right;
    check(!tree.onKey(event, ctx));
    check(tree.selectedId().empty());

    int activations = 0, menus = 0;
    tree.keep(tree.activated.connect([&](std::string) { ++activations; }));
    tree.keep(tree.contextMenuRequested.connect([&](std::string, float, float) { ++menus; }));
    auto pressAndRelease = [&](Key code, std::uint8_t mods = window::ModNone) {
        key(tree, ctx, code, mods);
        event.key = code;
        event.mods = mods;
        event.pressed = false;
        check(!tree.onKey(event, ctx));
    };
    pressAndRelease(Key::Down);
    check(tree.selectedId() == "a");
    pressAndRelease(Key::Return);
    pressAndRelease(Key::F10, window::ModShift);
    check(activations == 1 && menus == 1);
    tree.selectId("b");
    pressAndRelease(Key::Up);
    check(tree.selectedId() == "a");
}

void treeSeparators(UiContext& ctx) {
    TreeView tree;
    TreeView::Node divider{};
    divider.separator = true;
    TreeView::Node other{"other", "Other", "", {}, false};
    tree.setRoots({{"root", "Root", "", {divider, other}, true}});
    tree.selectId("root");
    key(tree, ctx, Key::Right);
    check(tree.selectedId() == "other");
    tree.setRoots({{"root", "Root", "", {divider}, true}, other});
    tree.selectId("root");
    KeyEvent right;
    right.key = Key::Right;
    right.pressed = true;
    check(!tree.onKey(right, ctx));
    check(tree.selectedId() == "root");

    tree.setRoots({divider, {"first", "First", "", {}, false}, divider, other, divider});
    key(tree, ctx, Key::End);
    check(tree.selectedId() == "other");
    key(tree, ctx, Key::Down);
    check(tree.selectedId() == "other");
    key(tree, ctx, Key::Home);
    check(tree.selectedId() == "first");
    key(tree, ctx, Key::Up);
    check(tree.selectedId() == "first");
    key(tree, ctx, Key::Down);
    check(tree.selectedId() == "other");
    key(tree, ctx, Key::Up);
    check(tree.selectedId() == "first");
}

gfx::MaskImage solidMask(unsigned px) {
    return {px, px, std::vector<std::uint8_t>(px * px, 255)};
}

void verifyTablePrims(const gfx::DrawList& list, const ThemeTokens& theme) {
    auto prims = list.prims();
    check(std::any_of(prims.begin(), prims.end(), [](const auto& prim) {
        return (prim.flags & gfx::VerticalGradient) != 0;
    }));
    auto icon = std::find_if(prims.begin(), prims.end(), [](const auto& prim) {
        return prim.kind == std::uint8_t(gfx::PrimKind::GlyphMask) &&
               std::abs((prim.x1 - prim.x0) - 14.f) < 0.1f &&
               std::abs((prim.y1 - prim.y0) - 14.f) < 0.1f;
    });
    check(icon != prims.end());
    check(std::abs(icon->x0 - 5.f) < 0.1f && std::abs(icon->y0 - 10.f) < 0.1f);
    check(std::any_of(prims.begin(), prims.end(), [&](const auto& prim) {
        return prim.fill_rgba == theme.border.rgba8() && std::abs(prim.y0 - 33.f) < 0.1f &&
               std::abs(prim.y1 - 34.f) < 0.1f;
    }));
    check(std::any_of(prims.begin(), prims.end(), [&](const auto& prim) {
        return prim.fill_rgba == theme.alternateBase.rgba8() && std::abs(prim.y0 - 66.f) < 0.1f;
    }));
}

void tableHeaderAndScroll(UiContext& ctx) {
    TableView table;
    table.setColumns({
        {"icon", "", 24.f, 22.f, true, true, true, "status", false},
        {"name", "Name", 110.f, 60.f, true, true, true, "", true},
    });
    check(table.columns()[0].minWidth == 22.f);
    check(table.columns()[0].width == 24.f);
    std::vector<std::vector<std::string>> rows;
    for (int i = 0; i < 10; ++i)
        rows.push_back({"*", "Row " + std::to_string(i)});
    table.setRows(std::move(rows));
    unsigned iconCalls = 0;
    table.setHeaderIconProvider([&](std::string_view key, unsigned px) {
        check(key == "status");
        ++iconCalls;
        return solidMask(px);
    });
    table.setGradientHeader(true);
    check(table.gradientHeader());
    gfx::DrawList list;
    ctx.RenderFrame(table, list, 150, 120);
    ctx.RenderFrame(table, list, 150, 120);
    check(iconCalls == 1);
    verifyTablePrims(list, ctx.theme);

    const auto handle = table.resizeHandleBounds(0);
    check(handle.width >= 8.f && handle.width < 9.f);
    check(table.onPointer({5, 17, MouseButton::Left, true}, ctx));
    check(table.sortColumn() == 0 && table.sortOrder() == SortOrder::Ascending);

    check(table.maxScrollY() > 0.f);
    check(!table.onPointer({144, 50, MouseButton::Right, true}, ctx));
    check(table.onPointer({50, 50, MouseButton::Right, true}, ctx));
    check(table.onPointer({144, 110, MouseButton::Left, true}, ctx));
    check(table.scrollY() == table.maxScrollY());
    check(table.onMove({144, 60}, ctx));
    check(table.scrollY() < table.maxScrollY() && table.scrollY() > 0.f);
    check(table.onPointer({144, 60, MouseButton::Left, false}, ctx));
}

void treeCompactAndScroll(UiContext& ctx) {
    TreeView tree;
    tree.setRowHeight(24.f);
    check(tree.rowHeight() == 24.f);
    std::vector<TreeView::Node> roots;
    roots.push_back({"root", "Root", "", {}, false, "folder", "9", true});
    TreeView::Node divider{};
    divider.separator = true;
    roots.push_back(std::move(divider));
    for (int i = 1; i < 10; ++i)
        roots.push_back({"n" + std::to_string(i), "Node " + std::to_string(i), "", {}, false});
    tree.setRoots(std::move(roots));
    unsigned iconCalls = 0;
    tree.setNodeIconProvider([&](std::string_view key, unsigned px) {
        check(key == "folder");
        ++iconCalls;
        return solidMask(px);
    });
    tree.arrange({0, 0, 160, 100});
    check(tree.rowBounds(1).y == 24.f && tree.rowBounds(1).height == 24.f);
    check(tree.chevronBounds(0).height <= 24.f);
    gfx::DrawList list;
    ctx.RenderFrame(tree, list, 160, 100);
    ctx.RenderFrame(tree, list, 160, 100);
    check(iconCalls == 1);
    auto prims = list.prims();
    auto icon = std::find_if(prims.begin(), prims.end(), [](const auto& prim) {
        return prim.kind == std::uint8_t(gfx::PrimKind::GlyphMask) &&
               std::abs((prim.x1 - prim.x0) - 16.f) < 0.1f &&
               std::abs((prim.y1 - prim.y0) - 16.f) < 0.1f;
    });
    check(icon != prims.end());
    check(std::abs(icon->y0 - 4.f) < 0.1f);
    auto pill = std::find_if(prims.begin(), prims.end(), [&](const auto& prim) {
        return prim.kind == std::uint8_t(gfx::PrimKind::RoundedRect) &&
               prim.fill_rgba == ctx.theme.accent.rgba8();
    });
    check(pill != prims.end());
    check(std::abs(pill->y0 - 3.f) < 0.1f && std::abs((pill->y1 - pill->y0) - 18.f) < 0.1f);

    check(tree.maxScrollY() > 0.f);
    check(tree.onPointer({155, 95, MouseButton::Left, true}, ctx));
    check(tree.scrollY() == tree.maxScrollY());
    check(tree.onMove({155, 40}, ctx));
    check(tree.scrollY() < tree.maxScrollY() && tree.scrollY() > 0.f);
    check(tree.onPointer({155, 40, MouseButton::Left, false}, ctx));
}

void flowEdges() {
    auto box = dsl::flowBox(dsl::spacer(0, 10), dsl::spacer(40, 20)).gap(3, 5).build();
    check(box->measure(44, 50).height == 33);
    box->arrange({0, 0, 45, 50});
    const auto& second = box->children()[1];
    check(second->bounds.x == 5 && second->bounds.y == 0);
    box->layoutDirection = LayoutDirection::Rtl;
    box->arrange({10, 0, std::numeric_limits<float>::quiet_NaN(), 50});
    check(box->bounds.width == 0 && second->bounds.width == 0);
    check(second->bounds.x == 10 && second->bounds.y == 13);
}

void flow() {
    auto box = dsl::flowBox(dsl::spacer(40, 16), dsl::spacer(50, 24), dsl::spacer(60, 20),
                            dsl::spacer(180, 12)).gap(4, 10).build();
    check(box->measure(100, 10).height == 64);
    box->arrange({10, 0, 100, 64});
    const auto& children = box->children();
    check(children[1]->bounds.x == 60 && children[2]->bounds.y == 28);
    check(children[3]->bounds.y == 52 && children[3]->bounds.width == 100);
    box->layoutDirection = LayoutDirection::Rtl;
    box->arrange({10, 0, 100, 64});
    check(children[0]->bounds.x == 70 && children[1]->bounds.x == 10);
    check(children[2]->bounds.x == 50 && children[2]->bounds.y == 28);
    children[3]->visible = false;
    check(box->measure(99, 100).height == 68);
    check(dsl::flowBox().gap(2).build()->measure(100, 100).height == 0);
}

} // namespace

int main() {
    try {
        auto font = gfx::FontFace::loadFile(NUSKI_TEST_FONT);
        check(font.has_value());
        UiContext ctx(*font);
        selection();
        allKeys();
        frozenSelection();
        sparseRange();
        largeSelections(ctx);
        largeScrollPrecision(ctx);
        tableSelection(ctx);
        extendedRowDrag(*font);
        replacedRowDuringPress(*font);
        extendedPressChanges(ctx);
        frozenPage(ctx);
        virtualRefresh(ctx);
        indexRefresh(ctx);
        ownedSelection(ctx);
        virtualTable(ctx);
        tableHits(ctx);
        regionHover(ctx);
        tableModifiers(ctx);
        ignoredSelection(ctx);
        offscreenFocus(ctx, false);
        offscreenFocus(ctx, true);
        clippedChevron(ctx);
        threadedTable(ctx);
        treeReconcile(ctx);
        treePaint(ctx);
        treeKeyEvents(ctx);
        treeSeparators(ctx);
        tableHeaderAndScroll(ctx);
        treeCompactAndScroll(ctx);
        flowEdges();
        flow();
    } catch (const std::exception& ex) {
        std::cerr << ex.what() << '\n';
        return 1;
    }
}
