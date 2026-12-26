// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include "window_base.h"

#include <algorithm>
#include <array>
#include <utility>

namespace nuski::window::detail {

// The v3 serial counts object.commit requests, including disable requests.
// The compositor's pending edit and our published editor state are separate.
class WaylandTextInput {
    using U = std::uint32_t;
    using Rect = std::array<int, 4>;
    struct Batch {
        std::optional<ImePreeditEvent> preview;
        std::optional<std::string> commit;
        U before{}, after{};
        bool hideCursor{};

        bool deletes() const { return before || after; }
        bool empty() const { return !preview && !commit && !deletes(); }
    };
    Batch pending_;
    std::optional<TextInputToken> published_;
    Rect rectangle_{};
    U serial_{}, firstSerial_{};
    bool enabled_{}, showing_{}, deferred_{}, hasContext_{};
    std::optional<TextInputToken> applied_;

    static U hints(const TextInputToken& token) {
        return (token.password ? 0xc0u : token.sensitive ? 0x80u : 0u) |
               (token.multiline ? 0x200u : 0u);
    }
    static bool sameEditor(TextInputToken a, TextInputToken b) {
        a.revision = b.revision;
        return a == b;
    }

    bool continueSession(const TextInputContext& ctx) const {
        if (!published_ || !sameEditor(*published_, ctx.token)) return false;
        return hasContext_ == ctx.surrounding.has_value();
    }

    void commit(auto& send) {
        send(7);
        ++serial_;
    }

    void disable(auto& send) {
        if (!enabled_) return;
        send(2);
        commit(send);
        resetFocus();
    }

    void publishContext(const TextInputContext& ctx, auto& send) {
        if (!enabled_) {
            send(1);
            enabled_ = true;
        } else if (applied_ != ctx.token) {
            send(4, 1u); // text_change_cause.other
        }
        send(5, hints(ctx.token), ctx.token.password ? 8u : 0u);
        hasContext_ = ctx.surrounding.has_value();
        if (auto& s = ctx.surrounding)
            send(3, s->text.c_str(), int(s->cursor), int(s->anchor));
        if (applied_ != ctx.token) firstSerial_ = serial_ + 1;
        published_ = ctx.token;
        applied_.reset();
    }

    void resetFocus() {
        pending_ = {};
        published_.reset();
        applied_.reset();
        enabled_ = showing_ = deferred_ = hasContext_ = false;
        rectangle_ = {};
    }

    static bool deletion(TextInputEdit& edit, const SurroundingText& s, const Batch& batch) {
        const auto [first, last] = std::minmax(s.cursor, s.anchor);
        if (batch.before > first || batch.after > s.text.size() - last) return false;
        edit.replacement = TextInputRange{s.baseByte + first - batch.before, s.baseByte + last + batch.after};
        if (!edit.commit) edit.commit.emplace();
        edit.preserveSelection = first != last && edit.commit->empty();
        return true;
    }

    void submit(WindowBase& window, Batch batch) {
        auto state = window.textInputContext(batch.deletes() ? TextInputQuery::Surrounding
                                                             : TextInputQuery::Identity);
        if (!state || (published_ != state->token && applied_ != state->token)) return;
        TextInputEdit edit{state->token, {}, std::move(batch.commit), std::move(batch.preview), batch.hideCursor};
        if (batch.deletes()) {
            if (!state->surrounding || !deletion(edit, *state->surrounding, batch)) return;
        }
        showing_ = edit.preedit && !edit.preedit->text.empty();
        window.submitTextInput(std::move(edit));
    }

    void legacy(WindowBase& window, const Batch& batch) {
        if (batch.deletes()) return;
        if (batch.commit) window.injectEvent(TextInputEvent{*batch.commit});
        if (batch.preview || showing_) window.injectEvent(batch.preview.value_or(ImePreeditEvent{}));
        showing_ = batch.preview && !batch.preview->text.empty();
    }

    static std::optional<TextInputContext> context(WindowBase& window, TextInputQuery query) {
        if (!window.managesTextInput()) return TextInputContext{};
        auto state = window.textInputContext(query);
        if (!state || state->token.readOnly) return {};
        return state;
    }

    bool prepare(WindowBase& window, auto& send) {
        auto state = context(window, TextInputQuery::Surrounding);
        if (!state || !continueSession(*state)) disable(send);
        if (!state || deferred_) return false;
        publishContext(*state, send);
        return true;
    }

public:
    // A queued commit can be rejected or overtaken by a model update. Only
    // advance the input method's revision while its edit is actually applied.
    void changed(WindowBase& window) {
        if (!published_) return;
        auto previous = applied_.value_or(*published_);
        if (!window.applyingTextInput(previous)) return;
        auto state = window.textInputContext();
        ++previous.revision;
        if (state && state->token == previous) applied_ = previous;
    }

    void leave(WindowBase* previous) {
        if (previous && showing_) {
            auto state = context(*previous, TextInputQuery::Identity);
            if (state && (state->token == published_ || state->token == applied_))
                previous->injectEvent(ImePreeditEvent{});
        }
        resetFocus();
    }

    void update(WindowBase& window, gfx::RectF caret, auto send) {
        const Rect rect{int(caret.x), int(caret.y), int(caret.width), int(caret.height)};
        auto state = context(window, TextInputQuery::Identity);
        if (!state) return disable(send);
        const bool changed = !enabled_ || published_ != state->token;
        if (!changed && (deferred_ || rect == rectangle_)) return;
        if (changed && !prepare(window, send)) return;
        rectangle_ = rect;
        send(6, rect[0], rect[1], rect[2], rect[3]);
        commit(send);
    }

    void preedit(const char* text, int first, int last) {
        pending_.hideCursor = first < 0 && last < 0;
        pending_.preview = ImePreeditEvent{text ? text : "", U(std::max(0, first)), U(std::max(0, last))};
    }
    void commitString(const char* text) {
        pending_.commit = text ? text : "";
    }
    void deleteSurrounding(U before, U after) {
        pending_.before = before;
        pending_.after = after;
    }

    void done(WindowBase& window, U serial) {
        auto batch = std::exchange(pending_, {});
        if (!enabled_) return;
        // An older editor's serial cannot authorize a replacement here.
        if (serial - firstSerial_ >= 0x80000000u) return;
        deferred_ = serial != serial_;
        if (batch.empty() && !showing_) return;
        if (window.managesTextInput()) submit(window, std::move(batch));
        else legacy(window, batch);
    }
};
} // namespace nuski::window::detail
