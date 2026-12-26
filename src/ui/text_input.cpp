// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/ui/text_input.h>
#include <nuski/ui/text_controls.h>
#include <nuski/ui/ui_context.h>
#include <nuski/core/unicode_norm.h>
#include "editor_input.h"

#include <algorithm>
#include <utility>

namespace nuski::ui {
namespace {
using namespace nuski::window;
constexpr std::size_t maxBytes = 4000;

bool boundary(std::string_view text, std::size_t offset) {
    if (offset >= text.size()) return offset == text.size();
    return (static_cast<unsigned char>(text[offset]) & 0xc0u) != 0x80u;
}

std::size_t utf16Length(std::string_view text) {
    std::size_t count{};
    for (std::size_t i = 0; i < text.size();) {
        auto [cp, next] = gfx::decodeUtf8(text, i);
        count += cp >= 0x10000 ? 2 : 1;
        i = next;
    }
    return count;
}

// Always include the entire selection or omit the context. Trim only at
// scalar boundaries, keeping as much text as possible on both sides.
std::optional<SurroundingText> surrounding(const TextInputDocument& doc, TextInputQuery query) {
    const auto [first, last] = std::minmax(doc.anchor, doc.cursor);
    if (!boundary(doc.text, first) || !boundary(doc.text, last) || last - first > maxBytes) return {};
    const auto left = (maxBytes - (last - first)) / 2;
    auto start = first - std::min(first, left);
    auto end = start + std::min(maxBytes, doc.text.size() - start);
    start = end - std::min(end, maxBytes);
    while (!boundary(doc.text, start)) ++start;
    while (!boundary(doc.text, end)) --end;
    const auto slice = doc.text.substr(start, end - start);
    if (slice.find('\0') != slice.npos || !core::isValidUtf8(slice)) return {};
    const auto base = query == TextInputQuery::Utf16 ? utf16Length(doc.text.substr(0, start)) : 0;
    return SurroundingText{std::string(slice), start, base, doc.anchor - start, doc.cursor - start};
}

bool sensitive(const Widget& w) {
    for (auto current = &w; current; current = current->parent())
        if (current->sensitiveData || current->isPasswordProtected()) return true;
    return false;
}

bool validRange(const TextInputRange& range, const SurroundingText& context) {
    if (range.start > range.end || range.start < context.baseByte) return false;
    return boundary(context.text, range.start - context.baseByte) &&
           boundary(context.text, range.end - context.baseByte);
}

bool validDeletion(const TextInputEdit& edit, const SurroundingText& context) {
    const auto [a, b] = std::minmax(context.anchor, context.cursor);
    return edit.commit && edit.commit->empty() && edit.replacement &&
           edit.replacement->start <= context.baseByte + a &&
           edit.replacement->end >= context.baseByte + b;
}

bool validReplacement(const TextInputContext& state, const TextInputEdit& edit) {
    if (!edit.replacement) return !edit.preserveSelection;
    if (!state.surrounding || !validRange(*edit.replacement, *state.surrounding)) return false;
    return !edit.preserveSelection || validDeletion(edit, *state.surrounding);
}

bool validEdit(const TextInputContext& state, const TextInputEdit& edit) {
    if (state.token != edit.target || state.token.readOnly) return false;
    if (edit.commit && !core::isValidUtf8(*edit.commit)) return false;
    if (edit.preedit && !core::isValidUtf8(edit.preedit->text)) return false;
    return validReplacement(state, edit);
}

Widget& inputRoot(Widget& widget) {
    auto* root = &widget;
    while (root->parent()) root = root->parent();
    return *root;
}

bool acceptsText(Widget* w) {
    if (!w) return false;
    return dynamic_cast<TextInputTarget*>(w) || w->role == SemanticRole::TextInput ||
           w->role == SemanticRole::TextArea;
}

NodeId inputRootId(Widget* w) {
    return acceptsText(w) ? inputRoot(*w).nodeId() : kInvalidNodeId;
}

bool legacyEdit(Widget& w, UiContext& ctx, const TextInputEdit& edit) {
    if (edit.replacement) return false;
    if (edit.changesDocument()) return w.onText(TextInputEvent{*edit.commit}, ctx);
    return w.onPreedit(edit.preedit.value_or(ImePreeditEvent{}), ctx);
}

} // namespace

bool detail::EditorInput::dispatch(Widget& widget, const TextInputEdit& edit, UiContext& ctx) {
    if (edit.target.editorId != widget.nodeId()) return false;
    struct Restore {
        WeakRef<UiContext> context;
        const TextInputEdit* previous;
        ~Restore() {
            context.invoke([&](UiContext& live) { live.nativeInput_ = previous; });
        }
    } restore{WeakRef<UiContext>(ctx), std::exchange(ctx.nativeInput_, &edit)};
    if (edit.changesDocument()) return widget.onText(TextInputEvent{*edit.commit}, ctx);
    return widget.onPreedit(edit.preedit.value_or(ImePreeditEvent{}), ctx);
}

bool detail::EditorInput::current(const Widget& w, const TextInputToken& target,
                                  const TextInputDocument& doc, const UiContext& ctx) {
    return !doc.readOnly && doc.revision == target.revision &&
           ctx.focused() == &w && ctx.focusEpoch() == target.focusEpoch &&
           ctx.windowGeneration == target.windowGeneration && ctx.window == ctx.textInputWindow_ &&
           w.interactive() && sensitive(w) == target.sensitive && w.isPasswordProtected() == target.password;
}

std::optional<TextInputEdit> detail::EditorInput::take(const Widget& w, const TextInputEvent& e, UiContext& ctx) {
    auto* input = ctx.nativeInput_;
    if (!input || input->target.editorId != w.nodeId() || !input->changesDocument()) return {};
    // Consume before emitting any signals. Reentrant typing is a new event.
    ctx.nativeInput_ = nullptr;
    return TextInputEdit{input->target, input->replacement, e.text, input->preedit,
                         input->hideCursor, input->preserveSelection};
}

std::optional<TextInputEdit> detail::EditorInput::take(const Widget& w, const ImePreeditEvent& e, UiContext& ctx) {
    auto* input = ctx.nativeInput_;
    if (!input || input->target.editorId != w.nodeId() || input->changesDocument()) return {};
    ctx.nativeInput_ = nullptr;
    return TextInputEdit{input->target, input->replacement, {}, e, input->hideCursor};
}

struct UiContext::TextInputBinding {
    WeakRef<UiContext> context;
    Window* window;
    std::uint64_t epoch;
    WeakRef<Widget> target;
    NodeId rootId;
    bool attached;
    bool legacy;

    bool active(UiContext& ctx, Widget& w) const {
        if (ctx.window != window || ctx.focusEpoch() != epoch || ctx.focused() != &w || !w.interactive()) return false;
        if ((attached || w.contextPtr()) && w.contextPtr() != &ctx) return false;
        auto& root = inputRoot(w);
        return root.nodeId() == rootId && w.within(*root.focusScope());
    }

    std::optional<TextInputContext> query(TextInputQuery kind) const {
        std::optional<TextInputContext> result;
        context.invoke([&](UiContext& ctx) {
            target.invoke([&](Widget& w) {
                if (!active(ctx, w)) return;
                // A direct Widget::value assignment bypasses setText. Detect
                // it before comparing the queued revision, even between frames.
                if (auto* plain = dynamic_cast<LineEdit*>(&w)) plain->reconcileValue();
                const auto* editor = dynamic_cast<TextInputTarget*>(&w);
                auto doc = editor ? editor->textInputDocument() : TextInputDocument{};
                auto& state = result.emplace();
                state.token = {ctx.windowGeneration, epoch, w.nodeId(), doc.revision, sensitive(w),
                               w.isPasswordProtected(), doc.readOnly, doc.multiline};
                if (editor && kind != TextInputQuery::Identity && !state.token.sensitive && !doc.readOnly)
                    state.surrounding = surrounding(doc, kind);
            });
        });
        return result;
    }

    bool dispatch(const TextInputEdit& edit) const {
        auto state = query(edit.replacement ? TextInputQuery::Surrounding : TextInputQuery::Identity);
        if (!state || !validEdit(*state, edit)) return false;
        bool handled{};
        context.invoke([&](UiContext& ctx) {
            target.invoke([&](Widget& w) {
                if (auto* editor = dynamic_cast<TextInputTarget*>(&w))
                    handled = editor->applyTextInput(edit, ctx);
                else
                    handled = legacyEdit(w, ctx, edit);
            });
        });
        return handled;
    }

    bool apply(const TextInputEdit& edit) const {
        bool handled{};
        if (edit.changesDocument() && edit.preedit) {
            handled = dispatch({edit.target, edit.replacement, edit.commit, {}, false, edit.preserveSelection});
            // A change handler may transfer focus, replace the model, or
            // switch the editor to a protected state. Revalidate after it.
            auto next = edit.target;
            if (!legacy) ++next.revision;
            if (handled) dispatch({next, {}, {}, edit.preedit, edit.hideCursor});
        } else {
            handled = dispatch(edit);
        }
        if (handled) context.invoke([&](UiContext& ctx) {
            if (ctx.window == window) window->requestFrame();
        });
        return handled;
    }
};

void UiContext::releaseTextFocus(const Widget& subtree) {
    auto* w = focused();
    if (acceptsText(w) && w->within(subtree)) focus(nullptr);
}

void UiContext::syncTextInputClient() {
    auto* editor = focused();
    const auto root = inputRootId(editor);
    // Focus can be assigned before the editor is added to its parent.
    // A queued detached edit cannot follow it into the new tree.
    if (textInputEpoch_ == focusEpoch_ && textInputRoot_ != root) ++focusEpoch_;
    // A weak focus can expire without an explicit focus transition.
    const auto epoch = editor ? focusEpoch_ : 0;
    if (textInputWindow_ == window && textInputEpoch_ == epoch) {
        if (window && editor) window->textInputChanged();
        return;
    }
    textInputWindow_ = window;
    textInputEpoch_ = epoch;
    textInputRoot_ = root;
    if (!window) return;
    if (!root) {
        window->setTextInputClient({});
        return;
    }
    TextInputBinding binding{WeakRef<UiContext>(*this), window, focusEpoch_, focus_,
                             root, editor->contextPtr() != nullptr,
                             !dynamic_cast<TextInputTarget*>(editor)};
    window->setTextInputClient({
        [binding](TextInputQuery q) { return binding.query(q); },
        [binding](const TextInputEdit& e) { return binding.apply(e); }
    });
}
} // namespace nuski::ui
