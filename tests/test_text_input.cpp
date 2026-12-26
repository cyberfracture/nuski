// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "../src/window/window_base.h"
#include "../src/window/win32_ime.h"
#include <nuski/core/unicode_norm.h>
#include <nuski/richtext/editor.h>
#include <nuski/ui/text_controls.h>

#include <cstdlib>
#include <iostream>
#include <source_location>

namespace {
using namespace nuski;
using namespace nuski::ui;
using namespace nuski::window;

void check(bool ok, std::source_location loc = std::source_location::current()) {
    if (ok) return;
    std::cerr << "Text input check failed on line " << loc.line() << '\n';
    std::abort();
}

struct Scene {
    HeadlessEventLoop loop;
    window::detail::WindowBase window{{}, &loop};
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

void focusOwnership(const gfx::FontFace& font) {
    Scene s(font);
    auto token = s.state().token;
    s.window.injectEvent(ImePreeditEvent{"late"});
    s.window.injectEvent(TextInputEvent{"late"});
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
} // namespace

int main() {
    resultEcho();
    auto font = gfx::FontFace::loadFile(NUSKI_TEST_FONT);
    check(bool(font));
    focusOwnership(*font);
    staleModel(*font);
    privateContext(*font);
    boundedContext(*font);
    replacement(*font);
    richComposition(*font);
    richCancel(*font);
}
