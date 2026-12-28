// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "../src/window/window_base.h"
#include "../src/window/wayland_text_input.h"
#include "../src/window/win32_ime.h"
#include <nuski/core/unicode_norm.h>
#include <nuski/richtext/editor.h>
#include <nuski/ui/text_controls.h>

#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <source_location>
#include <utility>
#include <vector>

namespace {
using namespace nuski;
using namespace nuski::ui;
using namespace nuski::window;

void check(bool ok, std::source_location loc = std::source_location::current()) {
    if (ok) return;
    std::cerr << "Text input check failed on line " << loc.line() << '\n';
    std::abort();
}

struct EditorWindow : window::detail::WindowBase {
    using WindowBase::WindowBase;
    window::detail::WaylandTextInput input;

    unsigned changeCount{};
    void textInputChanged() override {
        ++changeCount;
        input.changed(*this);
    }

    void publish(std::vector<unsigned> expected, float x = 1) {
        std::vector<unsigned> sent;
        input.update(*this, {x, 3, 1, 18}, [&](unsigned opcode, auto...) { sent.push_back(opcode); });
        check(sent == expected);
    }
};

struct Scene {
    HeadlessEventLoop loop;
    EditorWindow window{{}, &loop};
    UiContext ctx;
    Widget root;
    LineEdit& first = root.emplace<LineEdit>("A😀BéC");
    LineEdit& second = root.emplace<LineEdit>("other");

    explicit Scene(gfx::FontFace font) : ctx(std::move(font), themeTokens(), &loop) {
        ctx.window = &window;
        window.setEventCallback([this](const InputEvent& event) { ctx.dispatch(root, event); });
        render();
        ctx.focus(&first);
    }

    void render() {
        gfx::DrawList list;
        ctx.RenderFrame(root, list, 480, 160);
    }

    TextInputContext state(TextInputQuery kind = TextInputQuery::Surrounding) const {
        auto state = window.textInputContext(kind);
        check(state.has_value());
        return *state;
    }

    void submit(TextInputEdit edit) {
        window.submitTextInput(std::move(edit));
        loop.run();
    }
};

void resultEcho() {
    window::detail::ImeResultEcho echo;
    const wchar_t result[] = {wchar_t(0xd83d), wchar_t(0xde00), L'X', 0};
    echo.expect(result);
    for (wchar_t ch : std::wstring_view(result)) {
        check(echo.consume(ch, true));
        check(echo.consume(ch, false));
    }
    check(!echo.consume(L'X', false));
    echo.expect(L"名");
    check(!echo.consume(L'Y', false));
    check(!echo.consume(L'名', false));
    echo.expect(L"名");
    echo.reset();
    check(!echo.consume(L'名', true));
}

KeyEvent pressed(Key key, std::string text = {}) {
    KeyEvent event{};
    event.pressed = true;
    event.key = key;
    event.text = std::move(text);
    return event;
}

void focusOwnership(const gfx::FontFace& font) {
    Scene s(font);
    auto token = s.state().token;
    s.window.injectEvent(ImePreeditEvent{"late"});
    s.window.injectEvent(TextInputEvent{"late"});
    s.window.injectEvent(pressed(Key::Z, "z"));
    s.ctx.focus(&s.second);
    s.loop.run();
    check(s.second.text() == "other" && s.second.preedit().empty());
    s.ctx.focus(&s.first);
    check(s.state().token.focusEpoch != token.focusEpoch);
    s.submit({token, {}, "late"});
    check(s.first.text() == "A😀BéC");
    s.window.injectEvent(TextInputEvent{"late"});
    ++s.ctx.windowGeneration;
    s.loop.run();
    check(s.first.text() == "A😀BéC");
    s.window.injectEvent(TextInputEvent{"late"});
    s.root.take(s.first).reset();
    s.loop.run();
    check(!s.window.textInputContext());
    s.window.injectEvent(pressed(Key::Tab));
    s.loop.run();
    check(s.ctx.focused() == &s.second);
}

void detachedOwnership(const gfx::FontFace& font) {
    Scene s(font);
    s.root.sensitiveData = true;
    s.submit({s.state().token, {}, {}, ImePreeditEvent{"p", 1, 1}});
    s.window.submitTextInput({s.state().token, {}, "late"});
    auto held = s.root.take(s.first);
    check(held && !s.window.textInputContext(TextInputQuery::Surrounding));
    check(!s.ctx.focused() && s.first.preedit().empty() && !s.first.states.focused);
    s.loop.run();
    check(s.first.text() == "A😀BéC");
    Scene other(font);
    auto& moved = other.root.add(std::move(held));
    other.render();
    other.ctx.focus(&moved);
    other.submit({other.state().token, {}, {}, ImePreeditEvent{"new", 3, 3}});
    s.ctx.focus(&s.second);
    check(moved.states.focused && s.first.preedit() == "new");
    s.ctx.focus(nullptr);
    check(!s.window.textInputContext());
    check(other.state().surrounding->text == "A😀BéC");
}

void immediateReattachment(const gfx::FontFace& font) {
    Scene s(font);
    const auto original = s.state().token;
    s.window.submitTextInput({original, {}, "late"});
    s.root.add(s.root.take(s.first));
    s.ctx.focus(&s.first);
    s.loop.run();
    check(s.state().token.focusEpoch != original.focusEpoch);
    check(s.first.text() == "A😀BéC");
}

void focusBeforeAttachment(const gfx::FontFace& font) {
    Scene s(font);
    auto editor = std::make_unique<LineEdit>("start");
    auto& attached = *editor;
    s.ctx.focus(&attached);
    auto token = s.state().token;
    s.window.submitTextInput({token, {}, "obsolete"});
    s.root.add(std::move(editor));
    s.render();
    check(s.ctx.focused() == &attached);
    check(s.state().token != token);
    s.window.submitTextInput({token, {}, "obsolete"});
    s.window.injectEvent(TextInputEvent{"!"});
    s.loop.run();
    check(attached.text() == "start!");
}

void orderedTyping(const gfx::FontFace& font) {
    Scene s(font);
    s.first.setText("abcd");
    s.window.injectEvent(pressed(Key::Left));
    s.window.injectEvent(TextInputEvent{"X"});
    s.loop.run();
    check(s.first.text() == "abcXd");
    s.window.injectEvent(pressed(Key::Backspace));
    s.window.injectEvent(TextInputEvent{"Y"});
    s.loop.run();
    check(s.first.text() == "abcYd");
}

void cancelBeforeQueuedResult(const gfx::FontFace& font) {
    Scene s(font);
    auto cancel = [&] {
        const auto token = s.state().token;
        s.submit({token, {}, {}, ImePreeditEvent{"x", 1, 1}});
        s.window.injectEvent(pressed(Key::Escape));
        s.window.submitTextInput({token, {}, "late"});
        s.loop.run();
        check(s.state().token != token);
    };
    s.first.select(5, 1);
    cancel();
    check(s.first.selectedText() == "😀" && s.first.preedit().empty());
    auto& rich = s.root.emplace<richtext::RichTextEditor>();
    rich.setPlainText("value");
    s.render();
    s.ctx.focus(&rich);
    rich.selectAll();
    cancel();
    check(rich.selectedPlainText() == "value" && !rich.canUndo());
    s.submit({s.state().token, {}, "new"});
    check(rich.plainText() == "new");
}

void unmarkBeforeCommit(const gfx::FontFace& font) {
    Scene s(font);
    s.first.setText("");
    s.window.injectEvent(TextInputEvent{"a"});
    s.loop.run();
    const auto token = s.state().token;
    s.submit({token, {}, {}, ImePreeditEvent{"z", 1, 1}});
    s.submit({token});
    s.window.injectEvent(TextInputEvent{"文"});
    s.window.injectEvent(TextInputEvent{"b"});
    s.loop.run();
    check(s.first.text() == "a文b");
    for (const auto* expected : {"a文", "a", ""}) {
        s.first.undo();
        check(s.first.text() == expected);
    }
    for (const auto* expected : {"a", "a文", "a文b"}) {
        s.first.redo();
        check(s.first.text() == expected);
    }
}

void reentrantPreview(const gfx::FontFace& font) {
    Scene s(font);
    auto conn = s.first.changed.connect([&](const std::string&) {
        s.ctx.focus(&s.second);
        s.ctx.focus(&s.first);
    });
    s.submit({s.state().token, {}, "!", ImePreeditEvent{"late"}});
    check(s.first.text() == "A😀BéC!" && s.first.preedit().empty());
}

struct LegacyEdit : Widget {
    LegacyEdit() : Widget(SemanticRole::TextInput) { states.focusable = true; }
    bool onPreedit(const ImePreeditEvent& e, UiContext&) override {
        pending = e.text;
        return true;
    }
    bool onText(const TextInputEvent& e, UiContext&) override {
        pending.clear();
        value += e.text;
        return true;
    }
    std::string pending;
};

void legacyEditor(const gfx::FontFace& font) {
    Scene s(font);
    auto& edit = s.root.emplace<LegacyEdit>();
    s.render();
    s.ctx.focus(&edit);
    check(!s.state().surrounding);
    auto token = s.state().token;
    s.submit({token, {}, {}, ImePreeditEvent{"n"}});
    check(edit.pending == "n");
    s.submit({token, {}, "名", ImePreeditEvent{"p"}});
    check(edit.value == "名" && edit.pending == "p");
}

template<class Base>
struct FilteredEditor : Base {
    int texts{}, previews{};
    bool onText(const TextInputEvent& e, UiContext& ctx) override {
        ++texts;
        if (e.text == "veto") return false;
        if (e.text == "blur") ctx.focus(nullptr);
        if (e.text == "transform") return Base::onText({"名"}, ctx);
        return Base::onText(e, ctx);
    }
    bool onPreedit(const ImePreeditEvent& e, UiContext& ctx) override {
        ++previews;
        return e.text != "veto" && Base::onPreedit(e, ctx);
    }
};

template<class Base>
void editorOverrides(const gfx::FontFace& font) {
    Scene s(font);
    auto& edit = s.root.emplace<FilteredEditor<Base>>();
    s.render();
    s.ctx.focus(&edit);
    auto token = s.state().token;
    s.submit({token, {}, {}, ImePreeditEvent{"veto"}});
    s.submit({token, {}, "veto"});
    check(edit.texts == 1 && edit.previews == 1 && edit.value.empty());
    s.submit({token, {}, "abcd"});
    check(edit.value == "abcd");
    token = s.state().token;
    s.submit({token, TextInputRange{1, 3}, "veto"});
    check(edit.value == "abcd");
    s.submit({token, TextInputRange{1, 3}, {}, ImePreeditEvent{"n", 1, 1}});
    s.submit({token, {}, "transform"});
    check(edit.texts == 4 && edit.previews == 2 && edit.value == "a名d");
    edit.undo();
    check(edit.value == "abcd");
    s.submit({s.state().token, TextInputRange{1, 3}, "blur"});
    check(edit.value == "abcd" && !s.ctx.focused());
    s.ctx.focus(&edit);
    s.window.injectEvent(TextInputEvent{"!"});
    s.loop.run();
    check(edit.value == "abcd!");
}

void staleModel(const gfx::FontFace& font) {
    Scene s(font);
    s.window.injectEvent(ImePreeditEvent{"pending"});
    s.window.submitTextInput({s.state().token, {}, "late"});
    s.first.setText("model");
    s.loop.run();
    check(s.first.text() == "model" && s.first.preedit().empty());
    s.window.injectEvent(TextInputEvent{"late"});
    s.first.select(5, 1);
    s.loop.run();
    check(s.first.selectedText() == "odel");
    s.window.injectEvent(TextInputEvent{"x"});
    s.window.injectEvent(TextInputEvent{"y"});
    s.window.injectEvent(TextInputEvent{"z"});
    s.loop.run();
    check(s.first.text() == "mxyz");
    auto reset = s.first.changed.connect([&](std::string text) {
        if (text != "reset") s.first.setText("reset");
    });
    s.window.injectEvent(TextInputEvent{"!"});
    s.window.injectEvent(ImePreeditEvent{"late"});
    s.loop.run();
    check(s.first.text() == "reset" && s.first.preedit().empty());
}

void assignedModel(const gfx::FontFace& font) {
    Scene s(font);
    s.first.setText("old");
    const auto old = s.state().token;
    s.submit({old, {}, {}, ImePreeditEvent{"preview", 7, 7}});
    s.window.submitTextInput({old, {}, "late"});
    s.first.value = "new";
    s.loop.run();
    check(s.first.text() == "new" && s.first.preedit().empty());
    check(s.state().token != old);
    s.window.injectEvent(TextInputEvent{"late"});
    s.first.value = "x";
    s.loop.run();
    check(s.first.text() == "x" && s.first.cursor() == 1);
    s.submit({s.state().token, {}, "名"});
    check(s.first.text() == "x名");
    s.first.undo();
    check(s.first.text() == "x");
}

void privateContext(const gfx::FontFace& font) {
    Scene s(font);
    auto publicToken = s.state().token;
    s.root.sensitiveData = true;
    auto state = s.state();
    check(state.token.sensitive && !state.surrounding);
    s.submit({publicToken, {}, "late"});
    s.submit({state.token, TextInputRange{0, 1}, "x"});
    check(s.first.text() == "A😀BéC");
    s.root.sensitiveData = false;
    s.first.passwordMode = true;
    state = s.state();
    check(state.token.password && !state.surrounding);
    s.submit({state.token, {}, {}, ImePreeditEvent{"secret"}});
    check(s.first.preedit().empty());
    s.submit({state.token, {}, "x"});
    check(s.first.text() == "A😀BéCx");
    s.first.passwordMode = false;
    s.first.readOnly = true;
    check(!s.state().surrounding);
    s.submit({s.state().token, {}, "read-only"});
    check(s.first.text() == "A😀BéCx");
}

void waylandPrivacy(const gfx::FontFace& font) {
    Scene s(font);
    auto& w = s.window;
    w.publish({1, 5, 3, 6, 7}); // enable, type, context, cursor, commit
    w.publish({});
    w.input.preedit("stale", 1, 1);
    s.root.sensitiveData = true;
    w.publish({2, 7, 1, 5, 6, 7}); // discard public context before enabling
    w.input.done(w, 3);
    w.input.deleteSurrounding(1, 0);
    w.input.done(w, 3);
    s.loop.run();
    check(s.first.preedit().empty() && s.first.text() == "A😀BéC");
    s.first.readOnly = true;
    w.publish({2, 7});
    s.first.readOnly = false;
    s.root.sensitiveData = false;
    s.first.passwordMode = true;
    w.publish({1, 5, 6, 7});
    s.first.passwordMode = false;
    w.publish({2, 7, 1, 5, 3, 6, 7});
    s.root.take(s.first).reset();
    s.render();
    check(!w.hasTextInputClient());
    w.publish({2, 7});
}

void waylandOwnership(const gfx::FontFace& font) {
    Scene s(font);
    auto& w = s.window;
    w.publish({1, 5, 3, 6, 7});
    w.input.commitString("queued");
    w.input.done(w, 1);
    s.first.setText("model"); // Overtake the queued commit by exactly one revision.
    s.loop.run();
    w.input.commitString("late");
    w.input.done(w, 1);
    s.loop.run();
    check(s.first.text() == "model");
    w.publish({4, 5, 3, 6, 7}); // text_change_cause.other
    w.input.commitString("old");
    w.input.done(w, 1);
    w.input.commitString("!");
    w.input.done(w, 2);
    s.loop.run();
    check(s.first.text() == "model!");
    w.publish({5, 3, 6, 7});
    w.input.preedit("old", 1, 1);
    w.input.done(w, 3);
    s.loop.run();
    s.ctx.focus(&s.second);
    s.window.injectEvent(ImePreeditEvent{"new"});
    w.input.leave(&w);
    s.loop.run();
    check(s.second.preedit() == "new");
}

void waylandBatches(const gfx::FontFace& font) {
    Scene s(font);
    auto& w = s.window;
    s.first.select(5, 5);
    w.publish({1, 5, 3, 6, 7});
    w.input.deleteSurrounding(1, 0); // Mid-scalar UTF-8 offset.
    w.input.done(w, 1);
    w.input.deleteSurrounding(6, 0);
    w.input.done(w, 1);
    s.loop.run();
    check(s.first.text() == "A😀BéC");
    s.first.select(8, 1);
    w.publish({4, 5, 3, 6, 7});
    w.publish({6, 7}, 2);
    w.input.deleteSurrounding(1, 1);
    w.input.done(w, 2); // Earlier cursor serial, same editor and document.
    s.loop.run();
    check(s.first.text() == "😀Bé" && s.first.anchor() == 7 && s.first.cursor() == 0);
    w.publish({}); // Wait for a matching serial before sending more state.
    w.input.preedit("p", -1, -1);
    w.input.commitString("名");
    w.input.done(w, 3);
    s.loop.run();
    check(s.first.text() == "名" && s.first.preedit() == "p");
    w.publish({5, 3, 6, 7});
    w.input.done(w, 4);
    s.loop.run();
    check(s.first.preedit().empty());
}

void queuedWaylandEdits(const gfx::FontFace& font) {
    Scene s(font);
    auto& w = s.window;
    s.first.setText("ab");
    w.publish({1, 5, 3, 6, 7});
    w.input.commitString("名");
    w.input.done(w, 1);
    w.input.deleteSurrounding(3, 0); // Relative to the preceding commit in this pump.
    w.input.commitString("X");
    w.input.preedit("y", 1, 1);
    w.input.done(w, 1);
    s.loop.run();
    check(s.first.text() == "abX" && s.first.preedit() == "y");
    w.input.commitString("Y");
    w.input.done(w, 1);
    w.input.deleteSurrounding(2, 0);
    w.input.done(w, 1);
    s.loop.run();
    check(s.first.text() == "ab" && s.first.preedit().empty());
    s.first.undo();
    check(s.first.text() == "abXY");
}

void queuedRanges(const gfx::FontFace& font) {
    Scene s(font);
    s.first.setText("ab");
    const auto token = s.state().token;
    s.window.submitTextInput({token, {}, "c"});
    s.window.submitTextInput({token, TextInputRange{0, 2}, "old"});
    s.loop.run();
    check(s.first.text() == "abc"); // Never translate a stale absolute byte range.
    auto& w = s.window;
    w.publish({1, 5, 3, 6, 7});
    w.input.commitString("d");
    w.input.done(w, 1);
    w.input.deleteSurrounding(1, 0);
    w.input.done(w, 1);
    s.first.setText("new model");
    s.loop.run();
    check(s.first.text() == "new model");
}

void boundedContext(const gfx::FontFace& font) {
    Scene s(font);
    s.first.select(8, 1);
    auto state = s.state();
    check(state.surrounding && state.surrounding->text == s.first.text());
    check(state.surrounding->anchor == 8 && state.surrounding->cursor == 1);
    check(!s.state(TextInputQuery::Identity).surrounding);
    std::string text;
    for (int i = 0; i < 2500; ++i) text += "😀";
    s.first.setText(text);
    s.first.select(5200, 5004);
    auto slice = *s.state(TextInputQuery::Utf16).surrounding;
    check(slice.text.size() <= 4000 && core::isValidUtf8(slice.text));
    check(slice.baseByte > 0 && slice.baseUtf16 * 2 == slice.baseByte);
    check(slice.cursor + slice.baseByte == 5004 && slice.anchor + slice.baseByte == 5200);
    check(text.substr(slice.baseByte, slice.text.size()) == slice.text);
    s.first.select(0, 4004);
    check(!s.state().surrounding);
    s.first.select(0, 4000);
    check(s.state().surrounding->text.size() == 4000);
}

void richComposition(const gfx::FontFace& font) {
    Scene s(font);
    auto& edit = s.root.emplace<richtext::RichTextEditor>();
    edit.setPlainText("one\n😀two");
    s.render();
    s.ctx.focus(&edit);
    edit.setSelection({1, 4}, {0, 1});
    auto context = s.state();
    check(context.token.multiline && context.surrounding->text == "one\n😀two");
    check(context.surrounding->anchor == 8 && context.surrounding->cursor == 1);
    int changes{};
    auto conn = edit.documentChanged.connect([&] { ++changes; });
    s.submit({context.token, {}, {}, ImePreeditEvent{"仮\n名", 7, 7}});
    s.render();
    check(edit.plainText() == "one\n😀two" && !changes);
    check(edit.selectedPlainText() == "ne\n😀");
    check(edit.layout().text(0) == "o仮" && edit.layout().text(1) == "名two");
    s.submit({context.token, {}, "名"});
    check(edit.plainText() == "o名two" && changes == 1);
    check(edit.undo() && edit.selectedPlainText() == "ne\n😀");
    check(edit.anchor().blockIndex == 1 && edit.caret().blockIndex == 0);
    check(edit.redo() && edit.plainText() == "o名two");
    s.submit({s.state().token, TextInputRange{1, 4}, "x"});
    check(edit.plainText() == "oxtwo");
    check(edit.undo() && edit.plainText() == "o名two");
}

void spellRefreshDuringComposition(const gfx::FontFace& font) {
    Scene s(font);
    auto& edit = s.root.emplace<richtext::RichTextEditor>();
    edit.setPlainText("old");
    s.render();
    s.ctx.focus(&edit);
    edit.selectAll();
    auto token = s.state().token;
    s.submit({token, {}, {}, ImePreeditEvent{"n", 1, 1}});
    s.window.submitTextInput({token, {}, "名"});
    edit.recheckSpell();
    check(s.state().token == token);
    s.loop.run();
    check(edit.plainText() == "名");
    check(edit.undo() && edit.selectedPlainText() == "old" && !edit.canUndo());
}

void richCancel(const gfx::FontFace& font) {
    Scene s(font);
    auto& edit = s.root.emplace<richtext::RichTextEditor>();
    edit.setPlainText("value");
    s.render();
    s.ctx.focus(&edit);
    edit.selectAll();
    auto token = s.state().token;
    s.submit({token, {}, {}, ImePreeditEvent{"x", 1, 1}});
    KeyEvent escape{};
    escape.key = Key::Escape;
    escape.pressed = true;
    check(edit.onKey(escape, s.ctx));
    s.submit({token, {}, "late"});
    check(!edit.canUndo() && edit.selectedPlainText() == "value");
    s.window.injectEvent(ImePreeditEvent{"a"});
    s.window.injectEvent(TextInputEvent{"A"});
    s.window.injectEvent(TextInputEvent{"b"});
    s.loop.run();
    check(edit.plainText() == "Ab");
    check(edit.undo() && edit.plainText() == "A");
    check(edit.undo() && edit.selectedPlainText() == "value");
}

void richPreviewHitTest(const gfx::FontFace& font) {
    using richtext::DocPos;
    Scene s(font);
    auto& edit = s.root.emplace<richtext::RichTextEditor>();
    s.render();
    s.ctx.focus(&edit);
    auto hit = [&](const char* text, DocPos end, const char* preview, DocPos displayed, DocPos expected) {
        edit.setPlainText(text);
        edit.setSelection(end, {0, 2});
        s.submit({s.state().token, {}, {}, ImePreeditEvent{preview}});
        s.render();
        const auto rects = edit.layout().selectionRects(displayed, {displayed.blockIndex, displayed.utf8Offset + 1});
        check(!rects.empty());
        const auto& r = rects.front();
        const gfx::PointF point{r.x + r.width * .2f, r.y + r.height * .5f};
        check(edit.layout().hitTest(point) == displayed);
        PointerButtonEvent click{edit.bounds.x + point.x, edit.bounds.y + point.y, MouseButton::Left, true};
        check(edit.onPointer(click, s.ctx));
        check(edit.caret() == expected && edit.plainText() == text);
        click.pressed = false;
        check(edit.onPointer(click, s.ctx));
    };
    hit("ab0123456789cd", {0, 12}, "x", {0, 4}, {0, 13});
    hit("ab0123\n456789cd", {1, 6}, "x", {0, 4}, {1, 7});
    hit("ab0123456789cd", {0, 12}, "x\ny", {1, 2}, {0, 13});
    hit("ab0123456789cd\nef", {0, 12}, "x\ny", {2, 1}, {1, 1});
}

void richAccessibility(const gfx::FontFace& font) {
    Scene s(font);
    auto& edit = s.root.emplace<richtext::RichTextEditor>();
    edit.setPlainText("one\n😀two");
    s.render();
    s.ctx.focus(&edit);
    edit.setSelection({1, 4}, {1, 0});
    edit.toggleBold();
    s.submit({s.state().token, {}, {}, ImePreeditEvent{"preview", 7, 7}});
    s.render();
    auto snapshot = s.ctx.semanticSnapshot();
    const auto* node = snapshot->find(edit.nodeId());
    check(node && node->text && node->value == "one\n😀two");
    const auto& info = *node->text;
    check(info.multiline && !info.readOnly && info.lengthBytes == 11);
    check(info.anchorByte == 8 && info.caretByte == 4);
    check(info.ranges.size() == 1 && info.ranges.front().bold);
    check(info.ranges.front().startByte == 4 && info.ranges.front().endByte == 8);
    SemanticActionRequest request;
    request.action = SemanticAction::SetTextSelection;
    request.windowGeneration = snapshot->windowGeneration;
    request.expectedRevision = snapshot->revision;
    request.targetId = edit.nodeId();
    request.selAnchor = 6;
    request.selCaret = 1;
    check(!s.ctx.dispatchSemanticAction(s.root, request)); // Inside the emoji.
    request.selAnchor = 8;
    check(s.ctx.dispatchSemanticAction(s.root, request));
    check(edit.selectedPlainText() == "ne\n😀");
    s.render();
    check(edit.layout().text(1) == "😀two");
    check(!s.ctx.dispatchSemanticAction(s.root, request)); // Old snapshot.
}

void plainAccessibility(const gfx::FontFace& font) {
    Scene s(font);
    s.first.select(5, 1);
    s.submit({s.state().token, {}, {}, ImePreeditEvent{"n", 1, 1}});
    s.render();
    auto snapshot = s.ctx.semanticSnapshot();
    SemanticActionRequest request;
    request.action = SemanticAction::SetTextSelection;
    request.windowGeneration = snapshot->windowGeneration;
    request.expectedRevision = snapshot->revision;
    request.targetId = s.first.nodeId();
    request.selAnchor = 2;
    request.selCaret = 5;
    check(!s.ctx.dispatchSemanticAction(s.root, request));
    check(s.first.anchor() == 5 && s.first.cursor() == 1 && s.first.preedit() == "n");
    request.selAnchor = 1;
    check(s.ctx.dispatchSemanticAction(s.root, request));
    check(s.first.anchor() == 1 && s.first.cursor() == 5 && s.first.preedit().empty());
}

void deleteAroundSelection(const gfx::FontFace& font) {
    Scene s(font);
    s.first.setText("abCDxy");
    s.first.select(4, 2);
    s.submit({s.state().token, TextInputRange{1, 5}, "", ImePreeditEvent{"z"}, false, true});
    check(s.first.text() == "aCDy" && s.first.selectedText() == "CD");
    check(s.first.anchor() == 3 && s.first.cursor() == 1);
    s.submit({s.state().token, {}, "z"});
    check(s.first.text() == "azy");
    s.first.undo();
    s.first.undo();
    check(s.first.text() == "abCDxy" && s.first.anchor() == 4 && s.first.cursor() == 2);
    s.first.redo();
    check(s.first.anchor() == 3 && s.first.cursor() == 1);
}

void richDeleteAroundSelection(const gfx::FontFace& font) {
    Scene s(font);
    auto& edit = s.root.emplace<richtext::RichTextEditor>();
    edit.setPlainText("abCDxy");
    s.render();
    s.ctx.focus(&edit);
    edit.setSelection({0, 4}, {0, 2});
    edit.toggleBold();
    s.submit({s.state().token, TextInputRange{1, 5}, "", {}, false, true});
    check(edit.plainText() == "aCDy" && edit.selectedPlainText() == "CD");
    check(edit.anchor().utf8Offset == 3 && edit.caret().utf8Offset == 1);
    const auto& spans = edit.document().blocks[0].spans;
    check(std::any_of(spans.begin(), spans.end(), [](auto& span) {
        return span.style.bold && span.length == 2;
    }));
    check(edit.undo() && edit.plainText() == "abCDxy");
}

void replacement(const gfx::FontFace& font) {
    Scene s(font);
    s.first.select(8, 6);
    const auto token = s.state().token;
    int changes{};
    auto connection = s.first.changed.connect([&](const std::string&) { ++changes; });
    s.submit({token, TextInputRange{1, 3}, "split"});
    s.submit({token, TextInputRange{9, 10}, "overflow"});
    s.submit({token, TextInputRange{6, 0}, "backwards"});
    check(!changes);
    s.submit({token, TextInputRange{1, 6}, {}, ImePreeditEvent{"名", 3, 3}});
    check(s.first.preedit() == "名" && s.first.selectedText() == "é");
    check(s.state().token == token && !changes);
    s.submit({token, {}, "名", ImePreeditEvent{"n", 1, 1}});
    check(s.first.text() == "A名éC" && s.first.preedit() == "n" && changes == 1);
    s.first.undo();
    check(s.first.text() == "A😀BéC" && s.first.anchor() == 8 && s.first.cursor() == 6);
    s.submit({s.state().token, TextInputRange{1, 8}, ""});
    check(s.first.text() == "AC");
    s.first.undo();
    check(s.first.selectedText() == "é");
}

void localGraphemeSteps() {
    // Compare both local scans with the full UAX #29 state machine at every
    // byte, including interior UTF-8 offsets, malformed input and RI parity.
    const std::string text = "a\r\nb\xcc\x81\u0600z🇮🇳🇨🇦🇺👩🏽‍🚀क्‍ष각\xff\x80\xe1\x80";
    const auto offsets = gfx::graphemeBreakOffsets(text);
    for (size_t i = 1; i < offsets.size(); ++i) {
        for (size_t byte = offsets[i - 1]; byte < offsets[i]; ++byte) {
            check(gfx::nextGraphemeCluster(text, byte) == offsets[i]);
            check(gfx::prevGraphemeCluster(text, byte + 1) == offsets[i - 1]);
        }
    }
    check(gfx::nextGraphemeCluster({}, 0) == 0);
    check(gfx::prevGraphemeCluster(text, 0) == 0);
    check(gfx::nextGraphemeCluster(text, std::string::npos) == text.size());
    check(gfx::prevGraphemeCluster(text, std::string::npos) == offsets[offsets.size() - 2]);
}

void keyNotifications(const gfx::FontFace& font) {
    Scene s(font);
    s.first.setText("abc");
    s.window.changeCount = 0;
    s.first.onKey(pressed(Key::Left), s.ctx);
    check(s.window.changeCount == 1 && s.first.cursor() == 2);
    s.first.onKey(pressed(Key::Backspace), s.ctx);
    check(s.window.changeCount == 2 && s.first.text() == "ac");
    auto undo = pressed(Key::Z);
    undo.mods = ModCtrl;
    s.first.onKey(undo, s.ctx);
    check(s.window.changeCount == 3 && s.first.text() == "abc");
}

void sameLengthOverwrite(const gfx::FontFace& font) {
    Scene s(font);
    s.first.setText("abcdef");
    s.first.insert("g");
    check(s.first.canUndo() && s.first.text() == "abcdefg");
    s.first.value[2] = 'Z';
    check(!s.first.canUndo() && !s.first.canRedo());
    s.render();
    check(s.first.text() == "abZdefg" && !s.first.canUndo());

    s.first.value[1] = 'Y';
    s.first.select(1, 3);
    check(s.first.selectedText() == "YZ");
    check(s.state().surrounding->text == "aYZdefg");

    s.first.select(7, 7);
    s.first.insert("x");
    const auto revBeforeMove = s.state().token.revision;
    s.first.value[0] = 'Q';
    s.first.onMove({10.f, 10.f, 0}, s.ctx);
    check(s.state().token.revision != revBeforeMove);
    check(s.state().surrounding->text == "QYZdefgx");
    s.first.select(1, 3);
    s.first.insert("!");
    check(s.first.text() == "Q!defgx");
    s.first.undo();
    check(s.first.text() == "QYZdefgx");

    s.first.value = "0123456789";
    s.first.setText("ok");
    check(s.first.text() == "ok");
    s.first.select(1, 1);
    s.first.insert(s.first.text());
    check(s.first.text() == "ookk");
    s.first.value.back() = 'Z';
    s.first.undo();
    check(s.first.text() == "ookZ" && !s.first.canRedo());
}

void undoByteBudgetEviction(const gfx::FontFace& font) {
    Scene s(font);
    s.ctx.focus(nullptr);
    s.first.setText("");
    const std::string chunkA(1536u * 1024u, 'a');
    const std::string chunkB(1536u * 1024u, 'b');
    const std::string chunkC(1536u * 1024u, 'c');
    s.first.insert(chunkA);
    s.first.insert(chunkB);
    s.first.insert(chunkC);
    s.first.undo();
    check(s.first.text() == chunkA + chunkB);
    s.first.undo();
    check(s.first.text() == chunkA && !s.first.canUndo());
    s.first.redo();
    s.first.redo();
    check(s.first.text() == chunkA + chunkB + chunkC);

    s.first.setText("");
    for (int i = 0; i < 270; ++i) s.first.insert("xy");
    int undone = 0;
    while (s.first.canUndo()) {
        s.first.undo();
        ++undone;
    }
    check(undone == 256 && s.first.text().size() == 28);
    for (int i = 0; i < 256; ++i) s.first.redo();
    check(s.first.text().size() == 540);
    s.first.setText("");
    s.first.insert(std::string(5u * 1024u * 1024u, 'z'));
    check(!s.first.canUndo());
}
} // namespace

int main() {
    resultEcho();
    auto font = gfx::FontFace::loadFile(NUSKI_TEST_FONT);
    check(bool(font));
    focusOwnership(*font);
    detachedOwnership(*font);
    immediateReattachment(*font);
    reentrantPreview(*font);
    orderedTyping(*font);
    cancelBeforeQueuedResult(*font);
    unmarkBeforeCommit(*font);
    legacyEditor(*font);
    editorOverrides<LineEdit>(*font);
    editorOverrides<TextEdit>(*font);
    editorOverrides<richtext::RichTextEditor>(*font);
    focusBeforeAttachment(*font);
    staleModel(*font);
    assignedModel(*font);
    privateContext(*font);
    waylandPrivacy(*font);
    waylandOwnership(*font);
    waylandBatches(*font);
    queuedWaylandEdits(*font);
    queuedRanges(*font);
    boundedContext(*font);
    replacement(*font);
    richComposition(*font);
    spellRefreshDuringComposition(*font);
    richAccessibility(*font);
    plainAccessibility(*font);
    richCancel(*font);
    richPreviewHitTest(*font);
    deleteAroundSelection(*font);
    richDeleteAroundSelection(*font);
    localGraphemeSteps();
    keyNotifications(*font);
    sameLengthOverwrite(*font);
    undoByteBudgetEviction(*font);
}
