// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/ui/text_input.h>
#include <nuski/ui/ui_context.h>
#include <nuski/core/unicode_norm.h>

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

bool validEdit(const TextInputContext& state, const TextInputEdit& edit) {
    if (state.token != edit.target || state.token.readOnly) return false;
    if (edit.commit && !core::isValidUtf8(*edit.commit)) return false;
    if (edit.preedit && !core::isValidUtf8(edit.preedit->text)) return false;
    if (!edit.replacement) return true;
    return state.surrounding && validRange(*edit.replacement, *state.surrounding);
}

struct Binding {
    WeakRef<UiContext> context;
    Window* window;
    std::uint64_t epoch;
    const std::uint64_t& currentEpoch;
    WeakRef<Widget> target;

    bool active(UiContext& ctx, Widget& w) const {
        if (ctx.window != window || currentEpoch != epoch || ctx.focused() != &w || !w.interactive()) return false;
        auto* root = &w;
        while (root->parent()) root = root->parent();
        return w.within(*root->focusScope());
    }

    std::optional<TextInputContext> query(TextInputQuery kind) const {
        std::optional<TextInputContext> result;
        context.invoke([&](UiContext& ctx) {
            target.invoke([&](Widget& w) {
                if (!active(ctx, w)) return;
                auto doc = dynamic_cast<TextInputTarget&>(w).textInputDocument();
                auto& state = result.emplace();
                state.token = {ctx.windowGeneration, epoch, w.nodeId(), doc.revision, sensitive(w),
                               w.isPasswordProtected(), doc.readOnly, doc.multiline};
                if (kind != TextInputQuery::Identity && !state.token.sensitive && !doc.readOnly)
                    state.surrounding = surrounding(doc, kind);
            });
        });
        return result;
    }

    bool apply(const TextInputEdit& edit) const {
        auto state = query(edit.replacement ? TextInputQuery::Surrounding : TextInputQuery::Identity);
        if (!state || !validEdit(*state, edit)) return false;
        bool handled{};
        context.invoke([&](UiContext& ctx) {
            target.invoke([&](Widget& w) {
                handled = dynamic_cast<TextInputTarget&>(w).applyTextInput(edit, ctx);
            });
        });
        if (handled) context.invoke([&](UiContext& ctx) {
            if (ctx.window == window) window->requestFrame();
        });
        return handled;
    }
};
} // namespace

void UiContext::syncTextInputClient() {
    if (textInputWindow_ == window && textInputEpoch_ == focusEpoch_) {
        if (window && focused()) window->textInputChanged();
        return;
    }
    textInputWindow_ = window;
    textInputEpoch_ = focusEpoch_;
    if (!window) return;
    if (!dynamic_cast<TextInputTarget*>(focused())) {
        window->setTextInputClient({});
        return;
    }
    Binding binding{WeakRef<UiContext>(*this), window, focusEpoch_, focusEpoch_, focus_};
    window->setTextInputClient({
        [binding](TextInputQuery q) { return binding.query(q); },
        [binding](const TextInputEdit& e) { return binding.apply(e); }
    });
}
} // namespace nuski::ui
