// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/ui/data_views.h>
#include <nuski/ui/overlays.h>
#include "../src/window/platform_logic.h"

#include <algorithm>
#include <iostream>
#include <memory>
#include <source_location>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

using namespace nuski;
using namespace nuski::ui;
using window::DragAction;

namespace {
void check(bool ok, std::source_location at = std::source_location::current()) {
    if (!ok) throw std::runtime_error(std::string(at.file_name()) + ":" + std::to_string(at.line()));
}

DragPayload data() {
    DragPayload d;
    d.payload.entries.push_back({"text/plain", {'a'}});
    d.ghostLabel = "One row";
    return d;
}

TreeView::Node node(std::string id) {
    TreeView::Node item{id, id, {}, {}};
    item.draggable = item.droppable = true;
    return item;
}

struct Views : Widget {
    TableView& table = emplace<TableView>();
    TreeView& tree = emplace<TreeView>();
    std::vector<TreeDropTarget> drops;
    int requests{};

    Views() {
        table.setColumns({{"id", "Title"}});
        table.setRows({{"A"}, {"B"}});
        table.setRowDragProvider([this](std::size_t row) {
            check(row == 0);
            ++requests;
            return data();
        });
        auto folder = node("folder");
        folder.children.push_back(node("child"));
        tree.setRoots({folder, node("second")});
        tree.setDropHandler([this](const TreeDropTarget& target, const window::DragDropEvent& e) {
            check(e.payload == data().payload);
            drops.push_back(target);
        });
    }

    void arrange(RectF box) override {
        setBounds(box);
        table.arrange({0, 0, 180, 120});
        tree.arrange({180, 0, 180, 120});
    }
};

struct Fixture {
    HeadlessEventLoop loop;
    UiContext ctx;
    Views views;
    gfx::DrawList list;
    explicit Fixture(const gfx::FontFace& font) : ctx(font, themeTokens(), &loop) { frame(); }
    void frame() { ctx.RenderFrame(views, list, 360, 120); }
    void step(int ms) {
        loop.advance(Clock::Time(ms));
        loop.run();
    }
    void press(float x = 40, float y = 50, std::source_location at = std::source_location::current()) {
        check(ctx.dispatch(views, PointerButtonEvent{x, y, MouseButton::Left, true}), at);
    }
    void move(float x, float y) { ctx.dispatch(views, PointerMoveEvent{x, y}); }
    void release(float x, float y) {
        ctx.dispatch(views, PointerButtonEvent{x, y, MouseButton::Left, false});
    }
    bool drawn(Color color, float height) const {
        return std::ranges::any_of(list.prims(), [&](const auto& p) {
            return p.fill_rgba == color.premultipliedRgba8() && p.y1 - p.y0 == height;
        });
    }
    void idle() const {
        check(!ctx.isDragging() && !ctx.captured() && loop.activeTimerCount() == 0);
    }
};

void tableToTree(const gfx::FontFace& font) {
    Fixture f(font);
    f.press();
    f.move(45, 50);
    check(!f.ctx.isDragging() && f.views.requests == 0 && f.views.table.selectedRow() == 0);
    f.move(46, 50);
    check(f.ctx.isDragging() && f.views.requests == 1);
    f.move(240, 15);
    f.step(449);
    check(!f.views.tree.isExpanded("folder"));
    f.move(241, 15);
    f.step(1);
    check(f.views.tree.isExpanded("folder"));
    f.move(240, 45);
    f.frame();
    auto ghost = f.ctx.theme.accent;
    ghost.a = 224;
    check(f.drawn(ghost, 28));
    f.release(240, 45);
    f.idle();
    check(f.views.drops.size() == 1 && f.views.drops.front().targetId == "child");
    check(f.views.drops.front().position == DropPosition::OnItem);
    f.frame();
    check(!f.drawn(ghost, 28));
}

void sourceGuards(const gfx::FontFace& font) {
    Fixture f(font);
    f.press(138, 15);
    f.move(152, 15);
    f.release(152, 15);
    check(f.views.table.columns().front().width == 154);
    f.views.table.setCellHitProvider([](std::size_t, std::size_t, RectF box) {
        return std::vector<CellHitRegion>{{"hit", box}};
    });
    f.press();
    f.move(240, 15);
    f.release(240, 15);
    check(!f.views.requests);
    f.views.table.setCellHitProvider({});
    f.views.table.setRowDragProvider([](std::size_t) { return DragPayload{}; });
    f.press();
    f.move(240, 15);
    f.release(240, 15);
    f.idle();
    check(f.views.drops.empty());
}

void modalPress(const gfx::FontFace& font) {
    UiContext ctx(font);
    OverlayStack root;
    auto& views = root.emplace<Views>();
    views.tree.setNodeDragProvider([&](const std::string&) {
        ++views.requests;
        return data();
    });
    auto open = [&](auto) { root.push(std::make_unique<ModalDialog>("Details"), ctx); };
    views.table.keep(views.table.rowActivated.connect(open));
    views.tree.keep(views.tree.activated.connect(open));
    gfx::DrawList list;
    for (float x : {40.f, 240.f}) {
        ctx.RenderFrame(root, list, 360, 120);
        check(ctx.dispatch(root, PointerButtonEvent{x, 45, MouseButton::Left, true}));
        ctx.dispatch(root, PointerButtonEvent{x, 45, MouseButton::Left, false});
        check(ctx.dispatch(root, PointerButtonEvent{x, 45, MouseButton::Left, true, window::ModNone, 2}));
        check(root.top() && !ctx.captured());
        ctx.dispatch(root, PointerButtonEvent{x, 45, MouseButton::Left, false});
        check(root.close(ctx));
        ctx.RenderFrame(root, list, 360, 120);
        ctx.dispatch(root, PointerMoveEvent{x + 10, 45});
        check(!ctx.isDragging() && views.requests == 0);
    }
}

struct PressSource : Widget {
    bool drag{true};
    int clicks{};
    bool onPointer(const PointerButtonEvent& e, UiContext& ctx) override {
        if (drag && e.pressed) return ctx.beginDrag(*this, data());
        if (!e.pressed) ++clicks;
        return true;
    }
};

void dragOnPress(const gfx::FontFace& font) {
    Fixture f(font);
    auto& source = f.views.emplace<PressSource>();
    source.arrange({0, 0, 100, 100});
    f.press();
    check(f.ctx.isDragging() && !f.ctx.captured());
    f.release(240, 45);
    f.idle();
    check(f.views.drops.size() == 1);
    f.press();
    f.ctx.cancelDrag();
    f.idle();
    source.drag = false;
    f.press();
    check(f.ctx.captured() == &source);
    f.release(40, 50);
    check(source.clicks == 1);
    f.idle();
}

void wheelDuringDrag(const gfx::FontFace& font) {
    Fixture f(font);
    auto first = node("first");
    auto next = node("next");
    first.children.push_back(node("a"));
    next.children.push_back(node("b"));
    auto& tree = f.views.tree;
    tree.setRoots({node("top"), first, next, node("last"), node("end")});
    f.press();
    f.move(240, 31);
    f.step(400);
    check(f.ctx.dispatch(f.views, ScrollEvent{240, 31, 0, TreeView::kRowHeight}));
    f.frame();
    check(f.drawn(f.ctx.theme.accent, 2));
    f.step(50);
    check(!tree.isExpanded("first") && !tree.isExpanded("next"));
    check(f.loop.activeTimerCount() == 1);
    f.release(240, 31);
    f.idle();
    check(f.views.drops.at(0).targetId == "next");
    check(f.views.drops.front().position == DropPosition::AboveItem);
}

void invalidTreeMime(const gfx::FontFace& font) {
    Fixture f(font);
    for (const char* mime : {"text/html", ""}) {
        f.views.tree.setDropValidator([mime](const TreeDropTarget&, const window::DragMoveEvent& e) {
            if (e.y > 32) *e.chosenMime = mime;
            return DragAction::Move;
        });
        f.press();
        f.move(240, 31);
        f.frame();
        check(f.drawn(f.ctx.theme.accent, 2));
        f.move(240, 33);
        f.frame();
        check(!f.drawn(f.ctx.theme.accent, 2));
        f.release(240, 33);
        f.idle();
    }
    check(f.views.drops.empty());
}

void scroll(const gfx::FontFace& font) {
    Fixture f(font);
    std::vector<TreeView::Node> roots;
    for (int i = 0; i < 8; ++i) roots.push_back(node(std::to_string(i)));
    f.views.tree.setRoots(std::move(roots));
    f.press();
    f.move(240, 96);
    check(!f.loop.activeTimerCount());
    f.move(240, 97);
    f.step(49);
    check(f.views.tree.scrollY() == 0);
    f.step(1);
    check(f.views.tree.scrollY() == 15);
    f.step(50);
    check(f.views.tree.scrollY() == 30);
    f.move(240, 24);
    check(!f.loop.activeTimerCount());
    f.move(240, 23);
    f.step(50);
    check(f.views.tree.scrollY() == 15);
    f.step(50);
    check(f.views.tree.scrollY() == 0 && !f.loop.activeTimerCount());
    f.move(240, 115);
    f.step(50);
    f.release(240, 115);
    f.idle();
    check(f.views.drops.at(0).targetId == "4");
}

void reorder(const gfx::FontFace& font) {
    Fixture f(font);
    f.views.tree.setNodeDragProvider([](const std::string& id) {
        check(id == "folder");
        return data();
    });
    for (float y : {31.f, 59.f}) {
        f.press(240, 15);
        f.move(245, 15);
        check(!f.ctx.isDragging());
        f.move(240, y);
        f.frame();
        check(f.drawn(f.ctx.theme.accent, 2));
        f.release(240, y);
        f.idle();
    }
    check(f.views.drops.at(0).position == DropPosition::AboveItem);
    check(f.views.drops.at(1).position == DropPosition::BelowItem);
    f.views.tree.setDropValidator([](const TreeDropTarget& t, const window::DragMoveEvent&) {
        return t.position == DropPosition::OnItem ? DragAction::Move : DragAction::None;
    });
    f.press();
    f.move(240, 31);
    f.release(240, 31);
    check(f.views.drops.at(2).position == DropPosition::OnItem);
    auto line = node("divider");
    line.separator = true;
    f.views.tree.setRoots({line});
    f.press();
    f.move(240, 15);
    f.release(240, 15);
    check(f.views.drops.size() == 3);
}

void cancellation(const gfx::FontFace& font) {
    Fixture f(font);
    KeyEvent escape;
    escape.key = Key::Escape;
    escape.pressed = true;
    auto start = [&] {
        f.press();
        f.move(240, 15);
        check(f.loop.activeTimerCount() == 1);
    };
    start();
    f.move(240, 45);
    check(!f.loop.activeTimerCount());
    f.move(240, 15);
    f.ctx.dispatch(f.views, escape);
    f.idle();
    start();
    f.ctx.dispatch(f.views, window::FocusEvent{false});
    f.idle();
    start();
    f.ctx.dispatch(f.views, window::WindowStateEvent{true});
    f.idle();
    start();
    f.ctx.dispatch(f.views, PointerButtonEvent{240, 15, MouseButton::Right, true});
    f.idle();
    start();
    f.ctx.dispatch(f.views, window::CloseEvent{});
    f.idle();
    f.step(500);
    check(!f.views.tree.isExpanded("folder") && f.views.drops.empty());
}

struct Receiver : Widget {
    int enters{}, moves{}, leaves{}, drops{};
    DragAction answer{DragAction::Copy};
    std::string selected{"text/plain"};
    DragAction onDragEnter(const window::DragEnterEvent& e, UiContext&) override {
        ++enters;
        *e.chosenMime = selected;
        return answer;
    }
    DragAction onDragMove(const window::DragMoveEvent&, UiContext&) override {
        ++moves;
        return answer;
    }
    DragAction onDragLeave(UiContext&) override {
        ++leaves;
        return DragAction::None;
    }
    DragAction onDragDrop(const window::DragDropEvent&, UiContext&) override {
        ++drops;
        return answer;
    }
};

struct FileReceiver : Widget {
    std::vector<std::string> paths;
    bool onFileDrop(const window::FileDropEvent& e, UiContext&) override {
        paths.insert(paths.end(), e.paths.begin(), e.paths.end());
        return true;
    }
};

void legacyFiles(const gfx::FontFace& font) {
    UiContext ctx(font);
    FileReceiver root;
    window::detail::WindowBase win({});
    win.setPlatformEventCallback([&](const window::PlatformEvent& e) { ctx.dispatch(root, e); });
    root.arrange({0, 0, 100, 100});
    const std::vector<std::string> types{"text/plain", "text/uri-list"};
    constexpr auto copy = DragAction::Copy;
    auto choice = window::detail::initialChoice(types, copy);
    choice = window::detail::negotiateDrag<window::DragEnterEvent>(win, 5, 10, types, copy, choice);
    check(choice.action == copy && choice.mime == "text/uri-list");
    choice = window::detail::negotiateDrag<window::DragMoveEvent>(win, 6, 10, types, copy, choice);
    check(choice.action == copy && choice.mime == "text/uri-list");
    constexpr auto uri = "file:///C:/Temp/one%20row.txt\r\n";
    check(window::detail::deliverDrop(win, 6, 10, copy, choice, uri));
    check(root.paths.size() == 1 && root.paths.front().ends_with("one row.txt"));
    check(!ctx.isDragging());

    choice = window::detail::negotiateDrag<window::DragEnterEvent>(win, 5, 10, types, copy, choice);
    check(!window::detail::deliverDrop(win, 5, 10, copy, choice, "https://example.com/\r\n"));
    check(root.paths.size() == 1 && !ctx.isDragging());

    // A widget can accept the offer, then decline the actual payload.
    auto& child = root.emplace<Receiver>();
    child.arrange(root.bounds);
    choice = window::detail::negotiateDrag<window::DragEnterEvent>(win, 5, 10, types, copy, choice);
    check(choice.mime == "text/plain");
    child.answer = DragAction::None;
    check(!window::detail::deliverDrop(win, 5, 10, copy, choice, "plain"));
    check(child.drops == 1 && root.paths.size() == 1);
    child.selected = "text/uri-list";
    child.answer = copy;
    choice = window::detail::initialChoice(types, copy);
    choice = window::detail::negotiateDrag<window::DragEnterEvent>(win, 5, 10, types, copy, choice);
    child.answer = DragAction::None;
    check(window::detail::deliverDrop(win, 5, 10, copy, choice, uri));
    check(child.drops == 2 && root.paths.size() == 2);
}

void fileFallbackAcrossWidgets(const gfx::FontFace& font, DragAction childAction) {
    UiContext ctx(font);
    FileReceiver root;
    auto& child = root.emplace<Receiver>();
    child.answer = childAction;
    if (childAction == DragAction::Move) child.selected = "text/uri-list";
    root.arrange({0, 0, 100, 100});
    child.arrange({0, 0, 50, 100});
    window::detail::WindowBase win({});
    win.setPlatformEventCallback([&](const window::PlatformEvent& e) { ctx.dispatch(root, e); });
    const std::vector<std::string> types{"text/plain", "text/uri-list"};
    const auto allowed = DragAction::Copy | childAction;
    auto choice = window::detail::initialChoice(types, allowed);
    choice = window::detail::negotiateDrag<window::DragEnterEvent>(win, 5, 10, types, allowed, choice);
    check(choice.action == childAction && choice.mime == child.selected);
    choice = window::detail::negotiateDrag<window::DragMoveEvent>(win, 75, 10, types, allowed, choice);
    check(choice.action == DragAction::Copy && choice.mime == "text/uri-list");
    check(window::detail::deliverDrop(win, 75, 10, allowed, choice, "file:///C:/Temp/file.txt\r\n"));
    check(root.paths.size() == 1 && root.paths.front().ends_with("file.txt"));
    check(child.leaves == 1 && child.drops == 0 && !ctx.isDragging());
}

void rejectedUriDrop(const gfx::FontFace& font, bool moveFirst) {
    UiContext ctx(font);
    Receiver root;
    root.arrange({0, 0, 100, 100});
    root.selected = "text/uri-list";
    auto action = DragAction::None;
    std::string mime;
    ctx.dispatch(root, window::DragEnterEvent{5, 10, {root.selected}, DragAction::Copy, &action, &mime});
    check(action == DragAction::Copy && mime == root.selected);
    const float x = moveFirst ? 6.f : 5.f;
    if (moveFirst) {
        ctx.dispatch(root, window::DragMoveEvent{x, 10, {root.selected}, DragAction::Copy, &action, &mime});
        check(action == DragAction::Copy && mime == root.selected);
    }
    root.answer = DragAction::None;
    auto payload = window::detail::singleMime(mime, "file:///C:/Temp/file.txt\r\n");
    ctx.dispatch(root, window::DragDropEvent{x, 10, std::move(payload), DragAction::Copy, &action});
    check(root.drops == 1 && action == DragAction::None && !ctx.isDragging());
}

void staleUriEcho(const gfx::FontFace& font) {
    UiContext ctx(font);
    FileReceiver root;
    auto& child = root.emplace<Receiver>();
    child.selected = "text/uri-list";
    root.arrange({0, 0, 100, 100});
    child.arrange(root.bounds);
    const std::vector<std::string> types{child.selected};
    auto action = DragAction::None;
    std::string mime;
    ctx.dispatch(root, window::DragEnterEvent{5, 10, types, DragAction::Copy, &action, &mime});
    check(action == DragAction::Copy && mime == child.selected);

    // Validation clears the target before the platform echoes its last choice.
    child.visible = false;
    ctx.dispatch(root, window::DragMoveEvent{6, 10, types, DragAction::Copy, &action, &mime});
    check(child.leaves == 1 && action == DragAction::None && mime.empty());

    child.visible = true;
    ctx.dispatch(root, window::DragMoveEvent{7, 10, types, DragAction::Copy, &action, &mime});
    check(action == DragAction::Copy && mime == child.selected);
    child.answer = DragAction::None;
    auto payload = window::detail::singleMime(mime, "file:///C:/Temp/file.txt\r\n");
    ctx.dispatch(root, window::DragDropEvent{7, 10, std::move(payload), DragAction::Copy, &action});
    check(child.drops == 1 && action == DragAction::None && !ctx.isDragging());
}

void invalidFileFallback(const gfx::FontFace& font) {
    UiContext ctx(font);
    FileReceiver root;
    root.arrange({0, 0, 100, 100});
    auto action = DragAction::Copy;
    std::string mime = "text/uri-list";
    ctx.dispatch(root, window::DragEnterEvent{5, 10, {mime}, DragAction::Move, &action, &mime});
    check(action == DragAction::None && mime.empty());
    action = DragAction::Copy;
    mime = "text/uri-list";
    ctx.dispatch(root, window::DragMoveEvent{5, 10, {"text/plain"}, DragAction::Copy, &action, &mime});
    check(action == DragAction::None && mime.empty());
    action = DragAction::Copy;
    auto payload = window::detail::singleMime("text/uri-list", "file:///C:/Temp/file.txt");
    ctx.dispatch(root, window::DragDropEvent{5, 10, std::move(payload), DragAction::Copy, &action});
    check(action == DragAction::None && !ctx.isDragging());
}

void changingFileOffer(const gfx::FontFace& font) {
    UiContext ctx(font);
    FileReceiver root;
    root.arrange({0, 0, 100, 100});
    const std::vector<std::string> types{"text/uri-list"};
    ctx.dispatch(root, window::DragEnterEvent{5, 10, types, DragAction::Move});
    auto action = DragAction::Copy;
    std::string mime = types.front();
    ctx.dispatch(root, window::DragMoveEvent{6, 10, types, DragAction::Copy, &action, &mime});
    check(action == DragAction::Copy && mime == types.front());
    ctx.dispatch(root, window::DragMoveEvent{7, 10, types, DragAction::Move, &action, &mime});
    check(action == DragAction::None && mime.empty());
    ctx.dispatch(root, window::DragMoveEvent{8, 10, {"text/plain"}, DragAction::Copy, &action, &mime});
    check(action == DragAction::None && mime.empty());
    ctx.dispatch(root, window::DragMoveEvent{9, 10, types, DragAction::Copy, &action, &mime});
    check(action == DragAction::Copy && mime == types.front());
    ctx.cancelDrag();
}

struct CursorWindow : window::detail::WindowBase {
    CursorWindow() : WindowBase(window::WindowConfig{}) {}
    window::CursorShape cursor() const { return cursor_; }
};

struct DragWindow : CursorWindow {
    using CursorWindow::startDrag;
    window::OutboundDragRequest request;
    bool active{};
    bool startDrag(window::OutboundDragRequest next) override {
        if (active || !window::detail::validOutbound(next)) return false;
        active = true;
        request = std::move(next);
        return true;
    }
    bool isLocalDragActive() const noexcept override { return active; }
    void cancelDrag() override {
        if (!std::exchange(active, false)) return;
        auto callback = std::move(request.onFinished);
        request = {};
        callback(window::DragOutcome::Cancelled);
    }
};

using Outcome = window::DragOutcome;
DragPayload publicFiles(std::vector<Outcome>& events) {
    auto payload = data();
    payload.externalAllowedActions = DragAction::Copy;
    payload.externalDeferredFormats = {"text/uri-list"};
    payload.provideExternal = [](std::string_view type, auto done) {
        check(type == "text/uri-list");
        done(std::vector<std::uint8_t>{42});
    };
    payload.onExternalFinished = [&](Outcome event) { events.push_back(event); };
    return payload;
}

void immediateOnly(const gfx::FontFace& font) {
    struct Immediate : DragWindow {
        window::TransferCapabilities transferCapabilities() const noexcept override {
            return {true, true, true, true, true, false};
        }
    } win;
    std::vector<Outcome> events;
    Fixture f(font);
    f.ctx.window = &win;
    auto payload = publicFiles(events);
    payload.externalImmediate = window::detail::singleMime("text/plain", "public caption");
    const auto expected = payload.externalImmediate;
    check(f.ctx.beginDrag(f.views.table, std::move(payload)));
    check(win.request.immediate == expected && win.request.deferredFormats.empty());
    check(!win.request.provideDeferred);
    f.ctx.cancelDrag();
    check(events == std::vector{Outcome::Cancelled});
}

void internalAndExternal(const gfx::FontFace& font) {
    std::vector<Outcome> events;
    DragWindow win;
    Fixture f(font);
    f.ctx.window = &win;
    check(f.ctx.beginDrag(f.views.table, publicFiles(events)));
    check(win.request.immediate.entries.empty());
    check(win.request.deferredFormats == std::vector<std::string>{"text/uri-list"});
    check(win.request.allowedActions == DragAction::Copy);
    int requests = 0;
    win.request.provideDeferred("text/plain", [&](auto bytes) { check(!bytes); ++requests; });
    win.request.provideDeferred("text/uri-list", [&](const auto& bytes) {
        check(bytes == std::vector<std::uint8_t>{42});
        ++requests;
    });
    check(requests == 2);
    f.ctx.dispatch(f.views, window::FocusEvent{false});
    f.move(-1e9f, -1e9f);
    check(win.active && f.ctx.isDragging());
    f.move(230, 15);
    check(win.cursor() == window::CursorShape::Move);
    f.release(230, 15);
    check(f.views.drops.size() == 1 && !win.active);
    check(events == std::vector{Outcome::Cancelled});
    f.idle();
}

void selfOffer(const gfx::FontFace& font) {
    std::vector<Outcome> events;
    DragWindow win;
    UiContext ctx(font);
    ctx.window = &win;
    FileReceiver root;
    root.arrange({0, 0, 100, 100});
    win.setPlatformEventCallback([&](const auto& e) { ctx.dispatch(root, e); });
    check(ctx.beginDrag(root, publicFiles(events)));
    const auto copy = DragAction::Copy;
    const std::vector<std::string> types{"text/uri-list"};
    const auto file = window::detail::initialChoice(types, copy);
    auto enter = window::detail::negotiateDrag<window::DragEnterEvent>(win, 4, 4, types, copy, file);
    auto move = window::detail::negotiateDrag<window::DragMoveEvent>(win, 5, 5, types, copy, file);
    check(enter.action == DragAction::None && move.action == DragAction::None);
    check(!window::detail::deliverDrop(win, 5, 5, copy, file, "file:///tmp/self\r\n"));
    check(root.paths.empty() && ctx.isDragging() && win.active);
    window::KeyEvent escape;
    escape.key = window::Key::Escape;
    escape.pressed = true;
    ctx.dispatch(root, escape);
    check(!win.active && !ctx.isDragging());
    check(events == std::vector{Outcome::Cancelled});
}

void outboundSourceRemoved(const gfx::FontFace& font) {
    std::vector<Outcome> events;
    DragWindow win;
    Fixture f(font);
    f.ctx.window = &win;
    check(f.ctx.beginDrag(f.views.table, publicFiles(events)));
    auto provider = win.request.provideDeferred;
    f.views.take(f.views.table).reset();
    bool refused = false;
    provider("text/uri-list", [&](auto bytes) { refused = !bytes; });
    check(refused);
    f.idle();
    check(!win.active && events == std::vector{Outcome::Cancelled});
}

void outboundReentry(const gfx::FontFace& font) {
    std::vector<Outcome> events;
    DragWindow win;
    Fixture f(font);
    f.ctx.window = &win;
    auto files = publicFiles(events);
    files.onExternalFinished = [&](Outcome event) {
        events.push_back(event);
        if (event == Outcome::DropPerformed) f.ctx.cancelDrag();
    };
    check(f.ctx.beginDrag(f.views.table, std::move(files)));
    auto finish = win.request.onFinished;
    finish(Outcome::DropPerformed);
    finish(Outcome::Finished);
    check(!win.active && events == std::vector{Outcome::DropPerformed, Outcome::Cancelled});
    f.idle();
}

void outboundTeardown(const gfx::FontFace& font) {
    std::vector<Outcome> events;
    DragWindow win;
    Widget source;
    {
        UiContext ctx(font);
        ctx.window = &win;
        check(ctx.beginDrag(source, publicFiles(events)));
        auto stale = win.request.onFinished;
        ctx.cancelDrag();
        check(ctx.beginDrag(source, publicFiles(events)));
        stale(Outcome::Finished);
        check(ctx.isDragging() && win.active);
        auto callback = win.request.onFinished;
        callback(Outcome::DropPerformed);
        check(ctx.isDragging());
        win.active = false;
        callback(Outcome::Finished);
        callback(Outcome::Cancelled);
        check(!ctx.isDragging());
        check(ctx.beginDrag(source, publicFiles(events)));
    }
    check(!win.active);
    check(events == std::vector{Outcome::Cancelled, Outcome::DropPerformed,
                                Outcome::Finished, Outcome::Cancelled});
}

void cursorAndGhost(const gfx::FontFace& font) {
    using window::CursorShape;
    CursorWindow win;
    Fixture f(font);
    f.ctx.window = &win;
    auto payload = data();
    payload.allowedActions = DragAction::Move | DragAction::Copy;
    check(f.ctx.beginDrag(f.views.table, std::move(payload)));
    check(win.cursor() == CursorShape::NoDrop);
    f.move(240, 15);
    check(win.cursor() == CursorShape::Move);
    f.views.tree.states.enabled = false;
    f.move(230, 45);
    f.frame();
    auto ghost = f.ctx.theme.accent;
    ghost.a = 224;
    check(f.drawn(ghost, 28) && win.cursor() == CursorShape::NoDrop);
    check(!f.loop.activeTimerCount());
    f.views.tree.states.enabled = true;
    f.views.tree.setDropValidator([](const auto&, const auto&) { return DragAction::Copy; });
    f.move(240, 15);
    check(win.cursor() == CursorShape::Copy && f.loop.activeTimerCount() == 1);
    check(f.ctx.dispatch(f.views, window::PointerLeaveEvent{}));
    f.frame();
    check(!f.drawn(ghost, 28) && f.ctx.isDragging());
    check(!f.loop.activeTimerCount() && win.cursor() == CursorShape::NoDrop);
    f.move(240, 45);
    check(win.cursor() == CursorShape::Copy);
    f.release(240, 45);
    f.idle();
    check(win.cursor() == CursorShape::Default);
}

void deadSource(const gfx::FontFace& font) {
    CursorWindow win;
    Fixture f(font);
    f.ctx.window = &win;
    f.press();
    f.move(240, 15);
    check(f.loop.activeTimerCount() == 1);
    f.views.take(f.views.table).reset();
    auto action = DragAction::Copy;
    f.ctx.dispatch(f.views, window::DragDropEvent{240, 15, data().payload, DragAction::Copy, &action});
    f.idle();
    check(action == DragAction::None && f.views.drops.empty());
    check(win.cursor() == window::CursorShape::Default);
    f.step(500);
    check(!f.views.tree.isExpanded("folder"));
}

void external(const gfx::FontFace& font) {
    UiContext ctx(font);
    Widget root;
    auto& a = root.emplace<Receiver>();
    auto& b = root.emplace<Receiver>();
    root.arrange({0, 0, 240, 100});
    a.arrange({0, 0, 120, 100});
    b.arrange({120, 0, 120, 100});
    DragAction choice{};
    std::string mime;
    window::DragEnterEvent enter{5, 10, {"text/html", "text/plain"}, DragAction::Copy, &choice, &mime};
    ctx.dispatch(root, enter);
    check(choice == DragAction::Copy && mime == "text/plain");
    ctx.dispatch(root, window::DragMoveEvent{6, 10, enter.mimeTypes, DragAction::Copy});
    check(a.moves == 1);
    ctx.dispatch(root, window::DragMoveEvent{130, 10, enter.mimeTypes, DragAction::Copy});
    check(a.leaves == 1 && b.enters == 1);
    ctx.dispatch(root, window::DragLeaveEvent{});
    check(b.leaves == 1 && !ctx.isDragging());
    ctx.dispatch(root, enter);
    ctx.dispatch(root, window::DragDropEvent{5, 10, data().payload, DragAction::Copy, &choice});
    check(choice == DragAction::Copy && a.drops == 1 && !ctx.isDragging());
    a.answer = DragAction::Move;
    ctx.dispatch(root, enter);
    check(choice == DragAction::None && mime.empty());
    a.answer = DragAction::Copy;
    enter.mimeTypes = {"text/html"};
    ctx.dispatch(root, enter);
    check(choice == DragAction::None);
    ctx.dispatch(root, window::FocusEvent{false});
    ctx.dispatch(root, window::DragDropEvent{5, 10, data().payload, DragAction::Copy, &choice});
    check(a.drops == 1 && !ctx.isDragging());
}

void externalTree(const gfx::FontFace& font) {
    Fixture f(font);
    DragAction action{};
    window::DragEnterEvent enter{230, 15, {"text/plain"}, DragAction::Copy, &action, nullptr};
    f.ctx.dispatch(f.views, enter);
    check(action == DragAction::Copy && f.loop.activeTimerCount() == 1);
    f.ctx.dispatch(f.views, window::DragDropEvent{230, 59, data().payload, DragAction::Copy, &action});
    f.idle();
    check(action == DragAction::Copy && f.views.drops.at(0).targetId == "second");
    check(f.views.drops.front().position == DropPosition::BelowItem);
    f.ctx.dispatch(f.views, enter);
    f.ctx.dispatch(f.views, window::DragDropEvent{230, 15, {}, DragAction::Copy, &action});
    f.idle();
    check(action == DragAction::None && f.views.drops.size() == 1);

    // Native release may jump from a disabled widget to a new target without a move.
    f.views.table.states.enabled = false;
    f.ctx.dispatch(f.views, window::DragEnterEvent{40, 50, {"text/plain"}, DragAction::Copy, &action});
    check(action == DragAction::None);
    f.ctx.dispatch(f.views, window::DragDropEvent{230, 15, data().payload, DragAction::Copy, &action});
    f.idle();
    check(action == DragAction::Copy && f.views.drops.at(1).targetId == "folder");
}

void teardown(const gfx::FontFace& font) {
    Fixture f(font);
    f.press();
    f.move(240, 15);
    f.views.take(f.views.tree).reset();
    check(!f.loop.activeTimerCount());
    f.release(240, 15);
    f.idle();
    Fixture g(font);
    g.press();
    g.move(240, 15);
    g.views.take(g.views.table).reset();
    g.step(450);
    g.idle();
    check(!g.views.tree.isExpanded("folder"));
    Fixture h(font);
    h.views.tree.setDropValidator([&](const TreeDropTarget&, const window::DragMoveEvent&) {
        h.ctx.cancelDrag();
        return DragAction::Move;
    });
    h.press();
    h.move(240, 15);
    h.idle();
}

void reentry(const gfx::FontFace& font) {
    Fixture f(font);
    f.views.table.setRowDragProvider([&](std::size_t) {
        f.ctx.dispatch(f.views, window::FocusEvent{false});
        return data();
    });
    f.press();
    f.move(220, 15);
    f.idle();

    Fixture g(font);
    g.loop.setTimerChangedHook([&] {
        if (g.loop.activeTimerCount()) g.ctx.cancelDrag();
    });
    g.press();
    g.move(230, 15);
    g.idle();
    g.loop.setTimerChangedHook({});

    Fixture h(font);
    h.press();
    h.move(230, 15);
    h.ctx.destroyLater(h.views.table);
    h.idle();
}

void breeze() {
    SystemPalette p{false, {250,250,250}, {255,255,255}, {0,0,0}, {60,60,60}, {0,60,140}};
    auto dim = p;
    dim.surface = {112,112,112};
    const auto derived = themeTokensFromPalette(dim);
    check(contrast(derived.text, derived.alternateBase) >= 4.5);
#if !defined(_WIN32) && !defined(__APPLE__)
    std::istringstream config(
        "[Colors:View]\nBackgroundNormal=255,255,255\nForegroundNormal=1,2,3\n"
        "BackgroundAlternate=236,237,238\nForegroundVisited=72,28,111\n"
        "[Colors:Window]\nForegroundNormal=11,12,13\n"
        "[Colors:Button]\nBackgroundNormal=45,46,47\nForegroundNormal=245,246,247\n"
        "ForegroundNormal=999,255,255\n");
    window::SystemThemeInfo info;
    check(window::detail::readKdePalette(config, info));
    p = window::detail::paletteFromThemeInfo(info);
    const auto tokens = themeTokensFromPalette(p);
    check(tokens.text == Color{1,2,3});
    check(tokens.windowText == Color{11,12,13});
    check(tokens.button == Color{45,46,47});
    check(tokens.buttonText == Color{245,246,247});
    check(tokens.alternateBase == Color{236,237,238});
    check(tokens.linkVisited == Color{72,28,111});
    std::istringstream fallback("[Colors:View]\nBackgroundNormal=255,255,255\n"
                                "[Colors:Window]\nForegroundNormal=21,22,23\n");
    window::SystemThemeInfo windowOnly;
    check(window::detail::readKdePalette(fallback, windowOnly));
    check(windowOnly.text == Color{21,22,23} && windowOnly.windowText == windowOnly.text);
#endif
    p.windowText = p.window;
    p.buttonText = p.button = p.surface;
    p.alternateBase = p.text;
    p.linkVisited = p.surface;
    const auto t = themeTokensFromPalette(p);
    check(contrast(t.windowText, t.window) >= 4.5);
    check(contrast(t.buttonText, t.button) >= 4.5);
    check(contrast(t.text, t.alternateBase) >= 4.5);
    check(contrast(t.linkVisited, t.surface) >= 4.5);
}
} // namespace

int main() {
    try {
        auto font = gfx::FontFace::loadFile(NUSKI_TEST_FONT);
        check(font.has_value());
        tableToTree(*font);
        sourceGuards(*font);
        modalPress(*font);
        dragOnPress(*font);
        wheelDuringDrag(*font);
        invalidTreeMime(*font);
        scroll(*font);
        reorder(*font);
        cancellation(*font);
        legacyFiles(*font);
        fileFallbackAcrossWidgets(*font, DragAction::Copy);
        fileFallbackAcrossWidgets(*font, DragAction::Move);
        rejectedUriDrop(*font, false);
        rejectedUriDrop(*font, true);
        staleUriEcho(*font);
        invalidFileFallback(*font);
        changingFileOffer(*font);
        immediateOnly(*font);
        internalAndExternal(*font);
        selfOffer(*font);
        outboundSourceRemoved(*font);
        outboundReentry(*font);
        outboundTeardown(*font);
        cursorAndGhost(*font);
        deadSource(*font);
        external(*font);
        externalTree(*font);
        teardown(*font);
        reentry(*font);
        breeze();
    } catch (const std::exception& ex) {
        std::cerr << ex.what() << '\n';
        return 1;
    }
}
