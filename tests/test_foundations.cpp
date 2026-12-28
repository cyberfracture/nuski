// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/ui/app_chrome.h>
#include <nuski/ui/item_model.h>
#include <nuski/ui/text_controls.h>
#include <iostream>
#include <random>
#include <source_location>
#include <thread>

#ifndef NUSKI_TEST_FONT
#define NUSKI_TEST_FONT "tests/fixtures/test_sans.ttf"
#endif

namespace {
using namespace nuski;
using namespace nuski::ui;

void check(bool condition, std::source_location location = std::source_location::current()) {
    if (!condition) throw std::runtime_error("check failed at " + std::to_string(location.line()));
}

void unexpected(std::exception_ptr e) { std::rethrow_exception(e); }

template<class Source>
void sharedCancellation() {
    auto token = [] {
        Source source;
        auto copy = source;
        auto observer = source.get_token();
        check(!observer.stop_requested());
        check(copy.request_stop());
        check(source.stop_requested());
        check(!source.request_stop());
        return observer;
    }();
    check(token.stop_requested());
}

void generatedLifetimes(ThreadPool& pool, HeadlessEventLoop& loop) {
    std::mt19937 random(0x1543u);
    for (int i = 0; i < 256; ++i) {
        int delivered = 0;
        auto widget = std::make_unique<Widget>();
        auto task = widget->tasks().run(pool, loop, {}, [](auto, const auto&) {},
                                        [&] { ++delivered; }, unexpected);
        const auto action = random() % 4;
        if (action == 0) widget.reset();
        if (action == 1) task.cancel();
        (void)task.posted.get();
        if (action == 2) widget.reset();
        loop.run();
        check(delivered == (action == 3 ? 1 : 0));
    }
}

void teardown(ThreadPool& pool, HeadlessEventLoop& loop) {
    auto win = window::Window::createHeadless({}, loop);
    std::promise<void> started, resume;
    auto task = win->tasks().run(pool, loop, {}, [&](TaskStopToken token, const auto&) {
        started.set_value();
        resume.get_future().wait();
        return token.stop_requested();
    }, [](bool) { check(false); }, unexpected);
    started.get_future().wait();
    win->setCloseInterceptor([] { return false; });
    win->close();
    const bool vetoed = !task.source.stop_requested();
    win->setCloseInterceptor({});
    win->close();
    resume.set_value();
    check(vetoed && task.source.stop_requested() && !task.posted.get());
    loop.run();
}

void tasks() {
    sharedCancellation<TaskStopSource>();
    sharedCancellation<nuski::detail::PollingStopSource>();
    HeadlessEventLoop loop;
    ThreadPool pool(1);
    auto ui = std::this_thread::get_id();
    Widget owner;
    std::vector<int> results;
    auto submit = [&](int i) {
        return owner.tasks().run(pool, loop, "search", [i](auto, auto report) {
            report(0.5);
            return std::make_unique<int>(i);
        }, [&](auto result) {
            check(std::this_thread::get_id() == ui);
            results.push_back(*result);
        }, unexpected, [&](double value) { check(value == 0.5); results.push_back(0); });
    };
    auto old = submit(1);
    check(old.posted.get());
    auto last = submit(2);
    check(last.posted.get());
    check(old.source.stop_requested());
    loop.run();
    check(results == std::vector<int>({0, 2}));
    bool failed = false;
    auto task = owner.tasks().run(pool, loop, {}, [](auto, const auto&) { throw std::logic_error("failed"); },
        [] { check(false); }, [&](auto e) {
            try { std::rethrow_exception(e); } catch (const std::logic_error&) { failed = true; }
        });
    check(task.posted.get() && !failed);
    loop.run();
    check(failed);
    teardown(pool, loop);
    generatedLifetimes(pool, loop);
}

void pages(const std::shared_ptr<ItemModel>& model) {
    HeadlessEventLoop loop;
    ThreadPool pool(1);
    int pagesApplied = 0;
    auto watch = model->changed.connect([&](const ItemChange& event) {
        if (event.kind == ItemChangeKind::Page) ++pagesApplied;
    });
    auto fetch = model->load(0, 3, pool, loop, [](auto, const auto& keys) {
        check(keys.size() == 3);
        return ItemModel::Page{{"First"}, {"Second"}, {"Third"}};
    }, unexpected);
    check(fetch.posted.get());
    const auto keys = model->keys();
    check(model->update(keys[0], {"Edited"}));
    check(model->erase(keys[1]));
    check(model->insert({keys[1], {"New"}}));
    check(model->move(keys[2], 0));
    loop.run();
    check(model->find(keys[0])->cell(0) == "Edited");
    check(model->find(keys[1])->cell(0) == "New");
    check(model->find(keys[2])->cell(0) == "Third");
    check(pagesApplied == 1 && model->indexOf(keys[2]) == 0);
}

std::shared_ptr<ItemModel> numberedRows(int count) {
    auto model = std::make_shared<ItemModel>();
    for (int i = 0; i < count; ++i) {
        auto id = std::to_string(i);
        check(model->insert({id, {id}}));
    }
    return model;
}

void frozenEdits() {
    auto model = numberedRows(4);
    auto& selection = model->selection();
    selection.setSelectAllMode(true, 4);
    selection.toggleKey("1");
    auto revision = selection.revision();
    check(model->insert({"new", {}}));
    check(selection.revision() > revision && selection.frozenTotalCount() == 5);
    check(!selection.isSelected("new") && selection.effectiveSelectedCount() == 3);
    check(model->erase("1"));
    check(selection.focusKey().empty() && selection.anchorKey().empty());
    check(selection.effectiveSelectedCount() == 3 && selection.frozenTotalCount() == 4);
    check(model->erase("2"));
    check(selection.effectiveSelectedCount() == 2 && selection.frozenTotalCount() == 3);
    check(model->insert({"child", {}, "0"}, 0));
    check(model->insert({"leaf", {}, "child"}, 0));
    check(model->erase("0"));
    check(model->indexOf("3") == 0 && !model->find("leaf"));
    check(selection.effectiveSelectedCount() == 1 && selection.frozenTotalCount() == 2);
}

void equalSelectionOnAttach() {
    auto model = numberedRows(4);
    check(model->move("0", 2));
    model->selection().selectOnly("0");
    TableView table;
    table.setVirtualModel(1, {});
    table.selectRow(0);
    const auto revision = table.selectionModel().revision();
    ItemBinding binding(model, table);
    check(table.selectionModel().revision() == revision);
    check(table.selectedRow() == 2 && table.value == "2");
    check(table.rowKey(table.selectedRow()) == "0");
}

void anchorFallbacks() {
    auto model = numberedRows(40);
    TableView table;
    ItemBinding binding(model, table);
    table.arrange({0, 0, 240, 140});
    table.scrollTo(0, 10 * table.rowHeight() + 3.25f);
    binding.setFilter([](const ItemRow& row) {
        return row.key != "10" && row.key != "11" && row.key != "12";
    });
    check(table.rowKey(table.visibleRowRange().first) == "9");
    check(table.scrollY() == 9 * table.rowHeight() + 3.25f);
    // The next projection loses all four candidates and the old index.
    binding.setFilter([](const ItemRow& row) { return row.key.size() == 1 && row.key < "8"; });
    check(table.maxScrollY() > 0 && table.scrollY() == table.maxScrollY());
    check(table.visibleRowRange().second == 8);
}

void anchorEdits() {
    auto model = numberedRows(40);
    TableView table;
    VirtualList list;
    TreeView tree;
    ItemBinding a(model, table), b(model, list), c(model, tree);
    model->selection().selectOnly("30");
    table.scrollTo(0, 180);
    list.scrollTo(180);
    tree.scrollTo(180);
    check(model->insert({"initial", {}}, 0));
    check(table.scrollY() == 180 && list.offset() == 180 && tree.scrollY() == 180);
    for (Widget* view : std::vector<Widget*>{&table, &list, &tree}) view->arrange({0, 0, 240, 140});
    table.scrollTo(0, 11 * table.rowHeight() + 3.25f);
    list.scrollTo(11 * list.listStride + 3.25f);
    tree.scrollTo(11 * tree.rowHeight() + 3.25f);
    check(model->erase("10"));
    check(a.keys()[table.visibleRowRange().first] == "11");
    check(b.keys()[list.visibleRange().first] == "11");
    check(tree.visibleRows()[tree.visibleRange().first].id == "11");
    for (auto* binding : {&a, &b, &c})
        binding->setFilter([](const ItemRow& row) { return row.key != "11" && row.key != "30"; });
    check(a.keys()[table.visibleRowRange().first] == "12");
    check(b.keys()[list.visibleRange().first] == "12");
    check(tree.visibleRows()[tree.visibleRange().first].id == "12");
    check(list.currentIndex() == VirtualList::none && tree.selectedId().empty());
    for (auto* binding : {&a, &b, &c}) binding->setFilter({});
    check(list.items().at(list.currentIndex()).key == "30" && tree.selectedId() == "30");
    check(table.scrollY() == 12 * table.rowHeight() + 3.25f);
    check(list.offset() == 12 * list.listStride + 3.25f);
    check(tree.scrollY() == 12 * tree.rowHeight() + 3.25f);
}

void pageGestures() {
    auto model = numberedRows(40);
    UiContext ctx(gfx::FontFace::loadFile(NUSKI_TEST_FONT).value());
    HeadlessEventLoop loop;
    ThreadPool pool(1);
    VirtualList list;
    ItemBinding binding(model, list);
    list.arrange({0, 0, 240, 160});
    auto fetch = [&](std::size_t i) {
        return model->load(i, 1, pool, loop, [](auto, const auto&) {
            return ItemModel::Page{{"received"}};
        }, unexpected, "viewport");
    };
    const auto* storage = list.items().data();
    auto thumb = list.handle();
    check(list.onPointer({thumb.x + 1, thumb.y + 1, MouseButton::Left, true}, ctx));
    auto stale = fetch(0);
    check(stale.posted.get());
    auto current = fetch(1);
    check(current.posted.get() && stale.source.stop_requested());
    loop.run();
    check(list.items()[0].title == "0" && list.items()[1].title == "received");
    check(list.onMove({thumb.x + 1, thumb.y + 25}, ctx) && list.offset() > 0);
    check(list.onPointer({thumb.x + 1, thumb.y + 25, MouseButton::Left, false}, ctx));
    list.scrollTo(0);
    check(list.onPointer({10, 10, MouseButton::Left, true}, ctx));
    check(list.onMove({10, 100}, ctx) && list.dragging());
    auto next = fetch(0);
    check(next.posted.get());
    loop.run();
    check(list.items().data() == storage && list.items()[0].title == "received");
    check(list.dragging() && list.insertionIndex() == 2);
    check(model->insert({"before", {}}, 0));
    check(list.dragging() && list.insertionIndex() == 3);
    check(list.onPointer({10, 100, MouseButton::Left, false}, ctx));
    check(model->indexOf("0") == 2);
}

void erasedDrag() {
    auto model = numberedRows(8);
    UiContext ctx(gfx::FontFace::loadFile(NUSKI_TEST_FONT).value());
    VirtualList list;
    ItemBinding binding(model, list);
    list.arrange({0, 0, 240, 160});
    int drops = 0;
    auto watch = list.reorderRequested.connect([&](auto, auto) { ++drops; });
    check(list.onPointer({10, 10, MouseButton::Left, true}, ctx));
    check(list.onMove({10, 100}, ctx) && list.dragging());
    check(model->erase("0"));
    check(!list.dragging() && list.insertionIndex() == VirtualList::none);
    check(list.currentIndex() == VirtualList::none);
    check(list.onPointer({10, 100, MouseButton::Left, false}, ctx));
    check(drops == 0 && model->keys().front() == "1");
}

void noOpMove() {
    auto model = numberedRows(3);
    int changes = 0;
    auto watch = model->changed.connect([&](const ItemChange&) { ++changes; });
    check(model->move("1", 1));
    check(changes == 0);
    check(model->move("1", 0));
    check(changes == 1);
}

void projectedPages() {
    auto model = numberedRows(100);
    HeadlessEventLoop loop;
    ThreadPool pool(1);
    VirtualList list;
    ItemBinding binding(model, list);
    int probes = 0;
    binding.setFilter([&](const ItemRow& row) { ++probes; return row.cell(0) != "hidden"; });
    binding.setSort([](const ItemRow& a, const ItemRow& b) { return a.cell(0) < b.cell(0); });
    auto deliver = [&](ItemModel::Page data) {
        probes = 0;
        auto task = model->load(0, 2, pool, loop, [data](auto, const auto&) { return data; }, unexpected);
        check(task.posted.get());
        loop.run();
        check(probes == 2);
    };
    deliver({{"0"}, {"1"}});
    deliver({{"z"}, {"hidden"}});
    check(list.items().size() == 99 && list.items().back().key == "0");
    deliver({{"a"}, {"a"}});
    check(list.items().size() == 100 && list.items()[98].key == "0");
    check(list.items().back().key == "1" && list.items().back().title == "a");
}

void selectionDuringUpdate() {
    auto model = numberedRows(40);
    auto watch = model->changed.connect([&](const ItemChange& change) {
        if (change.kind == ItemChangeKind::Update) model->selection().selectOnly(change.key);
    });
    TableView table;
    VirtualList list;
    ItemBinding a(model, table), b(model, list);
    table.arrange({0, 0, 240, 160});
    list.arrange({0, 0, 240, 160});
    check(model->update("35", {"updated"}));
    check(table.selectedRow() == 35 && list.currentIndex() == 35);
    check(table.scrollY() == 0 && list.offset() == 0);
    const auto* storage = list.items().data();
    b.setFilter([](const ItemRow& row) { return row.key != "35"; });
    check(list.currentIndex() == VirtualList::none);
    b.setFilter({});
    check(list.items().data() == storage);
    check(list.currentIndex() == 35 && list.items()[35].title == "updated");
}

void items() {
    frozenEdits();
    equalSelectionOnAttach();
    anchorFallbacks();
    anchorEdits();
    pageGestures();
    erasedDrag();
    noOpMove();
    projectedPages();
    selectionDuringUpdate();
    auto model = std::make_shared<ItemModel>();
    for (int i = 0; i < 18; ++i) {
        auto key = std::to_string(i);
        check(model->insert({key, {"Row " + key}}));
    }
    check(!model->insert({"0", {}}));
    check(!model->insert({"missing", {}, "absent"}));
    TableView table;
    table.setColumns({{"name", "Name"}});
    VirtualList list;
    TreeView tree;
    for (Widget* view : std::vector<Widget*>{&table, &list, &tree}) view->arrange({0, 0, 320, 160});
    ItemBinding a(model, table), b(model, list), c(model, tree);
    list.select(5);
    check(table.selectedRow() == 5 && tree.selectedId() == "5");
    table.scrollTo(0, 6 * table.rowHeight() + 4);
    float notifiedOffset = 0;
    auto watch = table.selectionChanged.connect([&](auto) { notifiedOffset = table.scrollY(); });
    check(model->insert({"new", {"Before"}}, 0));
    check(notifiedOffset == 7 * table.rowHeight() + 4);
    check(table.selectedRow() == 6 && table.scrollY() == 7 * table.rowHeight() + 4);
    const auto revision = table.modelRevision();
    check(model->update("5", {"Edited"}));
    check(list.items()[6].title == "Edited" && table.modelRevision() != revision);
    check(table.semanticCellText(6, 0, true) == "Edited");
    check(table.semanticCellText(90, 0, true).empty());
    check(model->move("5", 2));
    check(list.currentIndex() == 2 && table.selectedRow() == 2);
    table.setSort(0, SortOrder::Descending);
    check(a.keys()[table.selectedRow()] == "5");
    b.setFilter([](const ItemRow& r) { return r.key != "5"; });
    check(list.currentIndex() == VirtualList::none && tree.selectedId() == "5");
    b.setFilter({});
    check(list.currentIndex() == 2);
    check(model->insert({"child", {"Child"}, "5"}));
    tree.selectId("child");
    check(model->selection().focusKey() == "child");
    check(model->erase("5") && !model->find("child"));
    check(tree.selectedId().empty() && list.currentIndex() == VirtualList::none);
    pages(model);
}

void history(ActionRegistry& commands) {
    UndoStack stack(2);
    stack.bind(commands);
    int n = 0;
    auto add = [&] { return stack.push([&] { ++n; }, [&] { --n; }); };
    check(!commands.trigger("edit.undo"));
    check(add() && add());
    check(commands.trigger("edit.undo") && n == 1);
    check(commands.trigger("edit.redo") && n == 2);
    check(stack.undo() && add() && !stack.canRedo());
    stack.clear();
    check(!commands.trigger("edit.undo"));
}

void historyOwnership() {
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
    check(aVal == 1);
    check(enableSyncs == 1);
    reg1.setEnabled("edit.undo", true);
    check(reg1.trigger("edit.undo"));
    check(aVal == 0);
    check(reg1.trigger("edit.redo"));
    check(aVal == 1);
    check(reg1.find("edit.undo")->enabled);

    stackB.bind(reg1);
    check(!reg1.find("edit.undo")->enabled);
    check(!reg1.find("edit.redo")->enabled);
    check(stackA.push([&] { ++aVal; }, [&] { --aVal; }));
    check(stackA.undo());
    check(!reg1.find("edit.undo")->enabled);
    check(!reg1.find("edit.redo")->enabled);
    check(stackB.push([&] { ++bVal; }, [&] { --bVal; }));
    check(reg1.find("edit.undo")->enabled);
    check(reg1.trigger("edit.undo"));
    check(bVal == 0);
    check(aVal == 1);

    stackA.bind(reg1);
    stackA.bind(reg2);
    check(reg1.find("edit.undo")->enabled);
    check(reg2.find("edit.undo")->enabled);
    check(reg2.trigger("edit.undo"));
    check(aVal == 0);
    check(!reg1.find("edit.undo")->enabled);
    check(reg1.find("edit.redo")->enabled);
    check(!reg2.find("edit.undo")->enabled);
    check(reg2.find("edit.redo")->enabled);
    stackB.bind(reg1);
    check(stackA.push([&] { ++aVal; }, [&] { --aVal; }));
    check(!reg1.find("edit.undo")->enabled);
    check(reg2.find("edit.undo")->enabled);
}

void historyReentrantBind(std::string_view hijackId) {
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

void historyReentrantPushAndDestroy() {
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

void historyReentrantUndoAndOverlap() {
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

void crossRegistryBindings(UiContext& ctx) {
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

    Button btn;
    regA.bind(btn, "act.a");
    regB.bind(btn, "act.b");
    check(btn.states.enabled);
    check(btn.accessibleName == "Beta");
    regA.setEnabled("act.a", false);
    check(btn.states.enabled);
    btn.activate(ctx);
    check(aHits == 0);
    check(bHits == 1);

    OverlayStack root;
    gfx::DrawList frame;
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
    root.push(std::move(crossMenu), ctx);
    ctx.RenderFrame(root, frame, 400, 240, 1);
    ctx.dispatch(root, KeyEvent{Key::Down, 0, true, false, 0, {}});
    ctx.dispatch(root, KeyEvent{Key::Return, 0, true, false, 0, {}});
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
    root.push(std::move(directMenu), ctx);
    ctx.RenderFrame(root, frame, 400, 240, 1);
    ctx.dispatch(root, KeyEvent{Key::Down, 0, true, false, 0, {}});
    ctx.dispatch(root, KeyEvent{Key::Return, 0, true, false, 0, {}});
    check(bHits == 3);
}

void crossRegistryMenuSwap(UiContext& ctx) {
    ActionRegistry regA, regB;
    int saveHits = 0, copyHits = 0;
    regA.registerAction({"save", "Save", {}, {}, Key::Unknown, window::ModNone,
                         true, false, false, [&] { ++saveHits; }});
    regB.registerAction({"copy", "Copy", {}, {}, Key::Unknown, window::ModNone,
                         true, false, false, [&] { ++copyHits; }});

    OverlayStack root;
    gfx::DrawList frame;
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
    root.push(std::move(menu), ctx);
    ctx.RenderFrame(root, frame, 400, 240, 1);
    ctx.dispatch(root, KeyEvent{Key::Down, 0, true, false, 0, {}});
    ctx.dispatch(root, KeyEvent{Key::Down, 0, true, false, 0, {}});
    ctx.dispatch(root, KeyEvent{Key::Return, 0, true, false, 0, {}});
    check(saveHits == 0);
    check(copyHits == 1);

    auto menu2 = std::make_unique<PopupMenu>();
    regA.populate(*menu2, {"save"});
    menu2->addSubmenu("more", "More", [&](PopupMenu& sub) { regB.populate(sub, {"copy"}); });
    regB.populate(*menu2, {"copy"});
    check(menu2->children().size() == 2);
    root.push(std::move(menu2), ctx);
    ctx.RenderFrame(root, frame, 400, 240, 1);
    ctx.dispatch(root, KeyEvent{Key::Down, 0, true, false, 0, {}});
    ctx.dispatch(root, KeyEvent{Key::Right, 0, true, false, 0, {}});
    ctx.dispatch(root, KeyEvent{Key::Return, 0, true, false, 0, {}});
    check(saveHits == 0);
    check(copyHits == 2);
}

void modalReparentKeyClamp(UiContext& ctx) {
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
    OverlayStack root;
    auto& bgParent = root.emplace<SpyParent>();
    auto modal = std::make_unique<Widget>(SemanticRole::Dialog);
    auto& modalRef = *modal;
    auto& panel = modalRef.emplace<SpyParent>();
    auto& child = panel.emplace<ReparentChild>(modalRef, panel, bgParent);
    root.push(std::move(modal), ctx);
    gfx::DrawList frame;
    ctx.RenderFrame(root, frame, 400, 200, 1);
    ctx.focus(&child);
    check(!ctx.dispatch(root, KeyEvent{Key::F4, 0, true, false, 0, {}}));
    check(panel.parent() == &bgParent);
    check(panel.keys == 0);
    check(bgParent.keys == 0);
}

void submenuAndToolbarResets(UiContext& ctx) {
    ActionRegistry reg, empty;
    int boldHits = 0, copyHits = 0;
    reg.registerAction({"fmt.bold", "Bold", {}, std::string(icons::search), Key::Unknown,
                        window::ModNone, true, true, false, [&] { ++boldHits; }});
    reg.registerAction({"fmt.copy", "Copy", {}, {}, Key::Unknown, window::ModNone,
                        true, false, false, [&] { ++copyHits; }});

    Button btn;
    reg.bind(btn, "fmt.bold");
    reg.bind(btn, "fmt.bold");
    btn.activate(ctx);
    check(boldHits == 1);
    check(reg.find("fmt.bold")->checked);
    reg.bind(btn, "fmt.copy");
    btn.activate(ctx);
    check(boldHits == 1);
    check(copyHits == 1);

    OverlayStack root;
    gfx::DrawList frame;
    auto popup = std::make_unique<PopupMenu>();
    reg.populate(*popup, {"fmt.copy"});
    reg.populate(*popup, {""});
    popup->addSubmenu("more", "More", [&](PopupMenu& sub) { reg.populate(sub, {"fmt.bold"}); });
    std::string bubbled;
    auto conn = popup->triggered.connect([&](const std::string& id) { bubbled = id; });
    root.push(std::move(popup), ctx);
    ctx.RenderFrame(root, frame, 400, 240, 1);
    for (Key k : {Key::Down, Key::Down, Key::Right, Key::Return}) {
        ctx.dispatch(root, KeyEvent{k, 0, true, false, 0, {}});
    }
    check(boldHits == 2);
    check(!reg.find("fmt.bold")->checked);
    check(bubbled == "fmt.bold");

    ToolBar bar(&reg);
    auto& tool = bar.addAction("fmt.bold");
    reg.setChecked("fmt.bold", true);
    check(tool.states.enabled);
    check(tool.states.checked);
    check(tool.hasMask());
    check(tool.accessibleName == "Bold");
    bar.setRegistry(&empty);
    check(!tool.states.enabled);
    check(!tool.states.checked);
    check(!tool.hasMask());
    check(tool.accessibleName == "fmt.bold");
    check(tool.tooltip == "fmt.bold");
    bar.setRegistry(&reg);
    check(tool.states.enabled);
    check(tool.states.checked);
    check(tool.hasMask());
    bar.setRegistry(nullptr);
    check(!tool.states.enabled);
    check(!tool.states.checked);
    check(!tool.hasMask());
}

void modalAndReadOnlyHistory(UiContext& ctx) {
    struct SpyStack final : OverlayStack {
        int keys{};
        bool onKey(const KeyEvent& e, UiContext& c) override {
            if (e.key != Key::Escape) ++keys;
            return OverlayStack::onKey(e, c);
        }
    };
    struct CloseReturnFalse final : Widget {
        explicit CloseReturnFalse(OverlayStack& s) : stack(s) { states.focusable = true; }
        OverlayStack& stack;
        bool onKey(const KeyEvent& e, UiContext& c) override {
            if (e.key == Key::S) stack.close(c);
            return false;
        }
    };
    SpyStack root;
    auto& editor = root.emplace<LineEdit>("keep");
    editor.readOnly = true;
    int undoHits = 0, redoHits = 0, saveHits = 0;
    ActionRegistry reg;
    reg.registerAction({"edit.undo", "Undo", {}, {}, Key::Z, window::ModCtrl, true, false, false,
                        [&] { ++undoHits; }});
    reg.registerAction({"edit.redo", "Redo", {}, {}, Key::Z, window::ModCtrl | window::ModShift,
                        true, false, false, [&] { ++redoHits; }});
    reg.registerAction({"edit.redoY", "RedoY", {}, {}, Key::Y, window::ModCtrl, true, false, false,
                        [&] { ++redoHits; }});
    reg.registerAction({"save", "Save", {}, {}, Key::S, window::ModCtrl, true, false, false,
                        [&] { ++saveHits; }});
    reg.bindShortcuts(ctx, root);
    gfx::DrawList frame;
    ctx.RenderFrame(root, frame, 400, 200, 1);
    ctx.focus(&editor);
    check(ctx.dispatch(root, KeyEvent{Key::Z, 0, true, false, window::ModCtrl, {}}));
    check(ctx.dispatch(root, KeyEvent{Key::Z, 0, true, false, window::ModCtrl | window::ModShift, {}}));
    check(ctx.dispatch(root, KeyEvent{Key::Y, 0, true, false, window::ModCtrl, {}}));
    check(undoHits == 1);
    check(redoHits == 2);
    editor.passwordMode = true;
    check(ctx.dispatch(root, KeyEvent{Key::Z, 0, true, false, window::ModCtrl, {}}));
    check(undoHits == 1);
    check(redoHits == 2);

    const int keysBeforeModal = root.keys;
    auto modal = std::make_unique<Widget>(SemanticRole::Dialog);
    auto& closer = modal->emplace<CloseReturnFalse>(root);
    root.push(std::move(modal), ctx);
    ctx.RenderFrame(root, frame, 400, 200, 1);
    ctx.focus(&closer);
    check(!ctx.dispatch(root, KeyEvent{Key::F2, 0, true, false, 0, {}}));
    check(root.keys == keysBeforeModal);
    check(root.top() != nullptr);
    check(ctx.dispatch(root, KeyEvent{Key::S, 0, true, false, window::ModCtrl, {}}));
    check(root.top() == nullptr);
    check(saveHits == 0);
}

void unifiedFiveRouteChromeAndShadowing(UiContext& ctx) {
    OverlayStack root;
    auto& body = root.emplace<FlexBox>(Direction::Column);
    ActionRegistry globalReg, winReg;
    int globalSaveHits = 0;
    int wrapHits = 0;
    bool wrapState = false;
    globalReg.registerAction({"global.save", "Global Save", {}, {}, Key::S, window::ModCtrl,
                              true, false, false, [&] { ++globalSaveHits; }});
    auto& menuBar = body.emplace<MenuBar>(&winReg);
    auto& toolBar = body.emplace<ToolBar>(&winReg);
    auto& editor = body.emplace<TextEdit>();
    WeakRef<TextEdit> activeEditor(editor);

    winReg.registerAction({"file.save", "Save", "Ctrl+S", {}, Key::S, window::ModCtrl,
                           true, false, false, {}});
    winReg.registerAction({"edit.undo", "Undo", "Ctrl+Z", {}, Key::Z, window::ModCtrl,
                           false, false, false, [&] {
                               activeEditor.invoke([](TextEdit& ed) {
                                   if (ed.canUndo()) ed.undo();
                               });
                           }});
    winReg.registerAction({"edit.redo", "Redo", "Ctrl+Shift+Z", {}, Key::Z,
                           static_cast<std::uint8_t>(window::ModCtrl | window::ModShift),
                           false, false, false, [&] {
                               activeEditor.invoke([](TextEdit& ed) {
                                   if (ed.canRedo()) ed.redo();
                               });
                           }});
    winReg.registerAction({"view.wrap", "Word Wrap", "Ctrl+Alt+W", {}, Key::W,
                           static_cast<std::uint8_t>(window::ModCtrl | window::ModAlt),
                           true, true, false, [&] {
                               ++wrapHits;
                               wrapState = winReg.find("view.wrap")->checked;
                           }});
    auto syncHistory = [&] {
        winReg.setEnabled("edit.undo", editor.canUndo());
        winReg.setEnabled("edit.redo", editor.canRedo());
    };
    editor.keep(editor.changed.connect([&](const std::string&) { syncHistory(); }));

    menuBar.addMenu("edit", "Edit", {"edit.undo", "edit.redo"});
    menuBar.addMenu("view", "View", {"view.wrap"});
    auto& undoTool = toolBar.addAction("edit.undo");
    auto& wrapTool = toolBar.addAction("view.wrap");

    globalReg.bindShortcuts(ctx);
    winReg.bindShortcuts(ctx, root);

    gfx::DrawList frame;
    ctx.RenderFrame(root, frame, 640, 400, 1);
    check(!undoTool.states.enabled);

    editor.insert("abc");
    check(editor.canUndo());
    check(undoTool.states.enabled);

    // Transient chrome focus preserves TextEdit target across shortcut, toolbar, menu, palette, semantic click.
    ctx.focus(&wrapTool);
    check(ctx.dispatch(root, KeyEvent{Key::Z, 0, true, false, window::ModCtrl, {}}));
    check(editor.text().empty());
    check(editor.canRedo());
    check(!undoTool.states.enabled);

    check(menuBar.openMenu("edit", ctx));
    ctx.RenderFrame(root, frame, 640, 400, 1);
    ctx.dispatch(root, KeyEvent{Key::Return, 0, true, false, 0, {}});
    check(editor.text() == "abc");

    auto& palette = CommandPalette::open(winReg, root, ctx);
    ctx.RenderFrame(root, frame, 640, 400, 1);
    palette.setQuery("Word Wrap");
    ctx.dispatch(root, KeyEvent{Key::Return, 0, true, false, 0, {}});
    check(wrapHits == 1);
    check(wrapState);
    check(wrapTool.states.checked);

    ctx.RenderFrame(root, frame, 640, 400, 1);
    SemanticActionRequest req;
    req.windowGeneration = ctx.semanticSnapshot()->windowGeneration;
    req.expectedRevision = ctx.semanticSnapshot()->revision;
    req.targetId = wrapTool.nodeId();
    req.action = SemanticAction::Click;
    check(ctx.dispatchSemanticAction(root, req));
    check(wrapHits == 2);
    check(!wrapState);
    check(!wrapTool.states.checked);

    // Disabled local action deterministically shadows global registry and blocks semantic clicks.
    winReg.setEnabled("file.save", false);
    winReg.setEnabled("view.wrap", false);
    ctx.focus(&wrapTool);
    check(ctx.dispatch(root, KeyEvent{Key::S, 0, true, false, window::ModCtrl, {}}));
    check(globalSaveHits == 0);
    ctx.RenderFrame(root, frame, 640, 400, 1);
    req.expectedRevision = ctx.semanticSnapshot()->revision;
    check(!ctx.dispatchSemanticAction(root, req));
    check(wrapHits == 2);
}

void actions() {
    UiContext ctx(gfx::FontFace::loadFile(NUSKI_TEST_FONT).value());
    OverlayStack root;
    auto& panel = root.emplace<FlexBox>(Direction::Column);
    auto& button = panel.emplace<Button>("Old");
    int localHits = 0, globalHits = 0;
    ActionRegistry global, local;
    global.registerAction({"save", "Save", {}, {}, Key::S, window::ModCtrl, true, false, false,
                           [&] { ++globalHits; }});
    local.registerAction({"mark", "Mark", {}, {}, Key::S, window::ModCtrl, true, true, false,
                          [&] { ++localHits; }});
    local.registerAction({"copy", "Copy", {}, {}, Key::C, window::ModCtrl, true, false, false, {}});
    global.bindShortcuts(ctx);
    local.bindShortcuts(ctx, panel);
    local.bind(button, "mark");
    PopupMenu menu;
    local.populate(menu, {"mark", "", "copy"});
    gfx::DrawList frame;
    ctx.RenderFrame(root, frame, 400, 200, 1);
    ctx.focus(&button);
    auto press = [&](Key key) {
        KeyEvent e;
        e.key = key;
        e.mods = window::ModCtrl;
        e.pressed = true;
        ctx.dispatch(root, window::InputEvent(e));
    };
    press(Key::S);
    check(localHits == 1 && globalHits == 0 && button.states.checked);
    check(menu.children().front()->states.checked);
    local.setEnabled("mark", false);
    press(Key::S);
    check(globalHits == 0 && localHits == 1 && !button.states.enabled);
    check(local.shortcutConflict("mark", Key::C, window::ModCtrl) == "copy");
    check(!local.setShortcut("mark", Key::C, window::ModCtrl));
    local.setEnabled("mark", true);
    check(local.setShortcut("mark", Key::M, window::ModCtrl, "Ctrl+M"));
    press(Key::S);
    press(Key::M);
    check(globalHits == 1 && localHits == 2);
    ctx.RenderFrame(root, frame, 400, 200, 1);
    SemanticActionRequest request;
    request.windowGeneration = ctx.semanticSnapshot()->windowGeneration;
    request.expectedRevision = ctx.semanticSnapshot()->revision;
    request.targetId = button.nodeId();
    request.action = SemanticAction::Click;
    check(ctx.dispatchSemanticAction(root, request));
    check(localHits == 3 && button.states.checked);
    auto modal = std::make_unique<Widget>(SemanticRole::Dialog);
    auto& child = modal->emplace<Button>("OK");
    root.push(std::move(modal), ctx);
    ctx.RenderFrame(root, frame, 400, 200, 1);
    ctx.focus(&child);
    press(Key::S);
    check(globalHits == 1);
    check(root.close(ctx));
    history(global);
    historyOwnership();
    historyReentrantBind("edit.undo");
    historyReentrantBind("edit.redo");
    historyReentrantPushAndDestroy();
    historyReentrantUndoAndOverlap();
    submenuAndToolbarResets(ctx);
    crossRegistryBindings(ctx);
    crossRegistryMenuSwap(ctx);
    modalAndReadOnlyHistory(ctx);
    modalReparentKeyClamp(ctx);
    unifiedFiveRouteChromeAndShadowing(ctx);
}

void windowLifetime(HeadlessEventLoop& loop) {
    auto win = window::Window::createHeadless({}, loop);
    auto state = std::make_shared<unsigned>(0);
    std::weak_ptr<unsigned> weak = state;
    win->setEventCallback([state](const auto&) { ++*state; });
    win->requestFrame();
    state.reset();
    check(!weak.expired());
    win->close();
    win.reset();
    loop.run();
    check(weak.expired());
}

void stability(unsigned frames) {
    HeadlessEventLoop loop;
    UiContext ctx(gfx::FontFace::loadFile(NUSKI_TEST_FONT).value());
    ctx.glyphs.atlas = gfx::SkylineAtlas(gfx::AtlasFormat::R8, 1);
    gfx::DrawList frame;
    check(ctx.glyphs.atlas.allocate(2046, 2046).has_value());
    std::weak_ptr<const SemanticSnapshot> previous;
    for (unsigned i = 0; i < frames; ++i) {
        if (i % 10 == 0) windowLifetime(loop);
        FlexBox root(Direction::Row);
        auto& label = root.emplace<Label>("File " + std::to_string(i), float(12 + i % 64));
        ctx.RenderFrame(root, frame, 400, 120, 1);
        check(previous.expired());
        previous = ctx.semanticSnapshot();
        check(ctx.semanticSnapshot()->nodes.size() == 2);
        check(ctx.glyphs.atlas.pageCount() <= 1);
        check(frame.prims().size() < 64);
        check(ctx.semanticSnapshot()->find(label.nodeId()) != nullptr);
    }
    check(ctx.glyphs.pageEvictions > 0);
    check(ctx.glyphs.allocationFailures == 0);
}
} // namespace

int main(int argc, char** argv) {
    try {
        check(argc == 2);
        std::string_view suite(argv[1]);
        if (suite == "tasks") tasks();
        else if (suite == "items") items();
        else if (suite == "actions") actions();
        else if (suite == "stability") stability(5000);
        else if (suite == "soak") stability(100000);
        else check(false);
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
