// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/core/event_loop.h>
#include <nuski/ui/app_chrome.h>
#include <nuski/ui/dsl.h>
#include <nuski/ui/overlays.h>
#include <nuski/ui/text_controls.h>

#include <array>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <source_location>
#include <stdexcept>
#include <tuple>

using namespace nuski;
using namespace nuski::ui;
using namespace nuski::window;

namespace {
void check(bool ok, std::source_location here = std::source_location::current()) {
    if (!ok) throw std::runtime_error(std::string(here.file_name()) + ":" + std::to_string(here.line()));
}

KeyEvent press(Key key) {
    return {key, 0, true, false, ModNone, {}};
}

struct Scene {
    HeadlessEventLoop loop;
    std::unique_ptr<Window> window = Window::createHeadless({}, loop);
    UiContext ctx;
    gfx::DrawList list;

    explicit Scene(gfx::FontFace face) : ctx(std::move(face), themeTokens(), &loop) {
        ctx.window = window.get();
    }

    void focus(Widget& edit) {
        ctx.RenderFrame(edit, list, 320, 180);
        ctx.focus(&edit);
        window->setEventCallback([this, &edit](const InputEvent& event) { ctx.dispatch(edit, event); });
    }

    void send(const InputEvent& event) {
        window->injectEvent(event);
        loop.run();
    }
};

void assignedValue(const gfx::FontFace& face) {
    Scene s(face);
    LineEdit edit("old");
    s.focus(edit);
    s.send(TextInputEvent{"!"});
    unsigned changes{};
    auto conn = edit.changed.connect([&](const std::string&) { ++changes; });
    edit.value = "x";
    s.send(ImePreeditEvent{"n", 1, 1});
    check(!changes && edit.text() == "x" && edit.cursor() == 1 && edit.anchor() == 1);
    s.send(TextInputEvent{"名"});
    check(changes == 1 && edit.text() == "x名");
    edit.undo();
    edit.undo();
    check(edit.text() == "x");
    edit.value = "y";
    s.send(ImePreeditEvent{"n", 1, 1});
    s.send(TextInputEvent{"名"});
    check(edit.text() == "y名");
    edit.value = "z";
    s.ctx.RenderFrame(edit, s.list, 320, 180);
    check(edit.selectedText().empty() && edit.cursor() == 1);
    edit.undo();
    check(edit.text() == "z");
}

enum class Order { ClearBefore, ClearAfter, CommitOnly, NextPreview };

void postCommit(Scene& s, Order order) {
    if (order == Order::ClearBefore) s.window->injectEvent(ImePreeditEvent{});
    s.window->injectEvent(TextInputEvent{"名"});
    if (order == Order::ClearAfter) s.window->injectEvent(ImePreeditEvent{});
    if (order == Order::NextPreview) s.window->injectEvent(ImePreeditEvent{"x", 1, 1});
    s.loop.run();
}

template<class Editor>
void replacement(const gfx::FontFace& face, Order order, bool reverse, std::string selected) {
    Scene s(face);
    const std::string original = "New " + selected + "!";
    Editor edit(original);
    s.focus(edit);
    const auto left = std::size_t{4}, right = left + selected.size();
    const auto a = reverse ? right : left, b = reverse ? left : right;
    edit.select(a, b);
    int changes{};
    auto conn = edit.changed.connect([&](const std::string&) { ++changes; });
    s.send(ImePreeditEvent{"n", 1, 1});
    s.send(ImePreeditEvent{"na", 0, 2});
    check(edit.text() == original && edit.selectedText() == selected);
    check(changes == 0);
    check(edit.anchor() == a && edit.cursor() == b);
    postCommit(s, order);
    check(edit.text() == "New 名!" && changes == 1);
    check(edit.preedit() == (order == Order::NextPreview ? "x" : ""));
    s.send(ImePreeditEvent{});
    edit.undo();
    check(edit.text() == original && edit.anchor() == a && edit.cursor() == b);
    edit.redo();
    check(edit.text() == "New 名!" && changes == 3);
}

void nativeOrders(const gfx::FontFace& face) {
    for (auto order : {Order::ClearBefore, Order::ClearAfter, Order::CommitOnly, Order::NextPreview}) {
        for (bool reverse : {false, true}) {
            replacement<LineEdit>(face, order, reverse, "name");
            replacement<TextEdit>(face, order, reverse, "é\n👩‍💻");
        }
    }
}

void cancelBound(const gfx::FontFace& face) {
    for (const InputEvent& cancel : std::array<InputEvent, 4>{
             ImePreeditEvent{}, press(Key::Escape), FocusEvent{false}, TextInputEvent{}}) {
        Scene s(face);
        Observable<std::string> model("New name");
        auto edit = dsl::input().bind(model).build();
        s.focus(*edit);
        edit->select(8, 4);
        edit->insert("other");
        edit->undo();
        int notifications{};
        auto sub = model.subscribe([&](const std::string&) { ++notifications; });
        s.send(ImePreeditEvent{"n", 1, 1});
        s.send(cancel);
        check(edit->preedit().empty() && edit->text() == "New name");
        check(edit->anchor() == 8 && edit->cursor() == 4);
        check(notifications == 0 && model.get() == edit->text());
        edit->redo();
        check(notifications == 1 && model.get() == "New other");
    }
}

void emptyAndProtected(const gfx::FontFace& face) {
    Scene s(face);
    LineEdit edit("original");
    s.focus(edit);
    edit.select(0, 8);
    s.send(TextInputEvent{});
    check(edit.selectedText() == "original");
    edit.readOnly = true;
    s.send(ImePreeditEvent{"draft", 0, 5});
    s.send(TextInputEvent{"replacement"});
    check(edit.text() == "original" && edit.preedit().empty());
    edit.readOnly = false;
    edit.passwordMode = true;
    s.send(ImePreeditEvent{"secret", 0, 6});
    check(edit.preedit().empty() && edit.text() == "original");
    s.send(TextInputEvent{"replacement"});
    edit.undo();
    check(edit.text() == "replacement");
}

void isolatedUndo(const gfx::FontFace& face) {
    for (bool clearBefore : {false, true}) {
        Scene s(face);
        LineEdit edit;
        s.focus(edit);
        s.send(TextInputEvent{"a"});
        s.send(ImePreeditEvent{"z", 1, 1});
        if (clearBefore) s.send(ImePreeditEvent{});
        s.send(TextInputEvent{"文"});
        s.send(TextInputEvent{"b"});
        for (auto expected : {"a文", "a", ""}) {
            edit.undo();
            check(edit.text() == expected);
        }
        for (auto expected : {"a", "a文", "a文b"}) {
            edit.redo();
            check(edit.text() == expected);
        }
    }
}

void commandPalette(const gfx::FontFace& face) {
    Scene s(face);
    OverlayStack root;
    int ran{};
    ActionRegistry registry;
    Action action;
    action.id = "save";
    action.label = "Save";
    action.trigger = [&] { ++ran; };
    registry.registerAction(std::move(action));
    auto& palette = CommandPalette::open(registry, root, s.ctx);
    s.ctx.RenderFrame(root, s.list, 640, 420);
    s.ctx.dispatch(root, ImePreeditEvent{"s", 1, 1});
    check(palette.filter().preedit() == "s");
    s.ctx.dispatch(root, press(Key::Return));
    check(!ran && root.top() == &palette);
    s.ctx.dispatch(root, press(Key::Escape));
    check(root.top() == &palette && palette.filter().preedit().empty());
    s.ctx.dispatch(root, press(Key::Return));
    check(ran == 1 && !root.top());
}

void dialog(const gfx::FontFace& face) {
    Scene s(face);
    OverlayStack root;
    auto popup = std::make_unique<ModalDialog>("Save as");
    auto& edit = popup->body.emplace<LineEdit>("name");
    int submitted{};
    edit.keep(edit.enterPressed.connect([&] { ++submitted; }));
    root.push(std::move(popup), s.ctx);
    s.ctx.RenderFrame(root, s.list, 640, 420);
    s.ctx.focus(&edit);
    s.ctx.dispatch(root, ImePreeditEvent{"n", 0, 1});
    s.ctx.dispatch(root, press(Key::Return));
    check(!submitted && root.top());
    s.ctx.dispatch(root, press(Key::Escape));
    check(root.top() && edit.preedit().empty());
    s.ctx.dispatch(root, press(Key::Return));
    check(submitted == 1);
}

auto glyphs(Scene& s, LineEdit& edit) {
    s.ctx.RenderFrame(edit, s.list, 96, 72, 1.25f);
    std::vector<std::tuple<float, float, float, float, std::uint32_t>> result;
    for (const auto& p : s.list.prims()) {
        if (p.kind == std::uint8_t(gfx::PrimKind::GlyphMask))
            result.emplace_back(p.x0, p.y0, p.p0, p.p1, p.fill_rgba);
    }
    return result;
}

void projectedLayout(const gfx::FontFace& face) {
    for (auto direction : {gfx::BidiDirection::Ltr, gfx::BidiDirection::Rtl}) {
        Scene s(face);
        TextEdit edit("start dear\nreader end");
        edit.baseDirection = direction;
        edit.wordWrap = true;
        s.focus(edit);
        edit.select(17, 6);
        const auto before = glyphs(s, edit);
        check(!before.empty());
        s.send(ImePreeditEvent{"wide words\r\nmore", 0, 16});
        check(edit.preedit() == "wide words\nmore");
        const auto preview = glyphs(s, edit);
        const float height = edit.contentHeight(s.ctx);
        s.send(press(Key::Escape));
        check(glyphs(s, edit) == before);
        s.send(ImePreeditEvent{"wide words\nmore", 0, 15});
        s.send(TextInputEvent{"wide words\nmore"});
        check(glyphs(s, edit) == preview);
        check(edit.contentHeight(s.ctx) == height);
    }
}
#ifdef __linux__
bool privateDisplay() {
    const auto* display = std::getenv("WAYLAND_DISPLAY");
    return display && std::string_view(display) == "nuski-virt-input" && std::getenv("WAYLAND_SOCKET");
}

// Ask the independent peer to advance focus with commits. No receipt containing
// a field value is sent in this scenario, even for these synthetic secrets.
int waylandPrivacy(const gfx::FontFace& face) {
    if (!privateDisplay()) return 2;
    EventLoop loop;
    WindowConfig config;
    config.decorated = false;
    auto window = Window::createNative(config, loop);
    check(window && window->surfaceHandle().kind == SurfaceKind::Wayland);
    UiContext ctx(face, themeTokens(), &loop);
    ctx.window = window.get();
    Widget root;
    auto& visible = root.emplace<LineEdit>("public");
    auto& panel = root.emplace<Widget>();
    panel.sensitiveData = true;
    auto& hidden = panel.emplace<LineEdit>("private");
    auto& password = root.emplace<LineEdit>("password");
    auto& locked = root.emplace<LineEdit>("locked");
    password.passwordMode = true;
    locked.readOnly = true;
    visible.keep(visible.changed.connect([&](const std::string&) { ctx.focus(&hidden); }));
    hidden.keep(hidden.changed.connect([&](const std::string&) { ctx.focus(&password); }));
    password.keep(password.changed.connect([&](const std::string&) { ctx.focus(&locked); }));
    gfx::DrawList list;
    ctx.RenderFrame(root, list, 320, 100);
    ctx.focus(&visible);
    window->setEventCallback([&](const InputEvent& event) { ctx.dispatch(root, event); });
    window->setTitle("ready");
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
    while (!window->isClosed() && std::chrono::steady_clock::now() < deadline) loop.runOnce(20);
    check(window->isClosed());
    check(visible.text() == "publicA" && hidden.text() == "privateB");
    check(password.text() == "passwordC" && locked.text() == "locked");
    return 0;
}

// Run against the private protocol fixture. Send a receipt back on the same
// socket only after the queued event has been applied to the focused editor.
int wayland(const gfx::FontFace& face) {
    if (!privateDisplay()) return 2;
    EventLoop loop;
    WindowConfig config;
    config.decorated = false;
    auto window = Window::createNative(config, loop);
    check(window && window->surfaceHandle().kind == SurfaceKind::Wayland);
    UiContext ctx(face, themeTokens(), &loop);
    ctx.window = window.get();
    LineEdit edit("New name");
    gfx::DrawList list;
    ctx.RenderFrame(edit, list, 320, 100);
    ctx.focus(&edit);
    edit.select(8, 4);
    unsigned changes{};
    auto conn = edit.changed.connect([&](const std::string&) { ++changes; });
    window->setEventCallback([&](const InputEvent& event) { ctx.dispatch(edit, event); });
    window->setTitle("ready");
    std::string previous = "New name||0";
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
    while (!window->isClosed() && std::chrono::steady_clock::now() < deadline) {
        loop.runOnce(20);
        auto receipt = edit.text() + "|" + edit.preedit() + "|" + std::to_string(changes);
        if (!window->isClosed() && previous != receipt) window->setTitle(previous = receipt);
    }
    check(window->isClosed() && changes == 4);
    edit.undo();
    check(edit.text() == "New 山");
    edit.undo();
    check(edit.text() == "New 名!");
    edit.undo();
    check(edit.text() == "New 名");
    edit.undo();
    check(edit.text() == "New name" && edit.selectedText() == "name");
    return 0;
}
#endif
} // namespace

int main(int argc, char** argv) {
    auto font = gfx::FontFace::loadFile(NUSKI_TEST_FONT);
    if (!font) return 2;
#ifdef __linux__
    if (argc == 2 && std::string_view(argv[1]) == "--wayland-ime") return wayland(*font);
    if (argc == 2 && std::string_view(argv[1]) == "--wayland-private") return waylandPrivacy(*font);
#else
    (void)argc;
    (void)argv;
#endif
    bool passed = true;
    for (auto test : {nativeOrders, cancelBound, emptyAndProtected, isolatedUndo, assignedValue,
                      commandPalette, dialog, projectedLayout}) {
        try {
            test(*font);
        } catch (const std::exception& problem) {
            std::cerr << "Composition check failed at " << problem.what() << '\n';
            passed = false;
        }
    }
    return passed ? 0 : 1;
}
