// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/ui/app_chrome.h>
#include <nuski/ui/item_model.h>
#include <iostream>
#include <random>
#include <source_location>
#include <thread>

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

void items() {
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
    check(model->insert({"new", {"Before"}}, 0));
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
