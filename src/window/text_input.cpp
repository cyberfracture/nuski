// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "window_base.h"
#include <utility>

namespace nuski::window::detail {
namespace {
std::optional<TextInputToken> identity(const WindowBase& window) {
    auto context = window.textInputContext();
    if (!context) return {};
    return context->token;
}
} // namespace

void WindowBase::setTextInputClient(TextInputClient client) {
    if (closed_) return;
    cancelPendingTextInput();
    textClient_ = client.query && client.apply ? std::make_shared<TextInputClient>(std::move(client)) : nullptr;
    textInputChanged();
}

std::optional<TextInputContext> WindowBase::textInputContext(TextInputQuery query) const {
    auto client = textClient_;
    return client ? client->query(query) : std::nullopt;
}

void WindowBase::enqueueText(TextDelivery deliver) {
    sealPendingMove();
    auto token = identity(*this);
    if (textClient_ && !token) return;
    auto queue = textQueue_.lock();
    if (!queue || queue->expected != token) {
        queue = std::make_shared<TextQueue>(TextQueue{textBinding_, token});
        textQueue_ = queue;
    }
    if (!loop_) return dispatchText(queue, deliver);
    loop_->post(WeakRef<WindowBase>(*this), [queue, deliver = std::move(deliver)](WindowBase& w) {
        w.dispatchText(queue, deliver);
    });
}

void WindowBase::dispatchText(const std::shared_ptr<TextQueue>& queue, const TextDelivery& deliver) {
    if (closed_ || queue->binding != textBinding_ || queue->expected != identity(*this)) return;
    WeakRef<WindowBase> self(*this);
    const auto before = queue->expected;
    if (!deliver(*this, before ? &*before : nullptr)) return;
    if (!self.alive() || !before || queue->binding != textBinding_) return;
    // Several characters may have arrived in the same native pump. Advance
    // only across this input's own single mutation, never a reentrant edit.
    auto next = *before;
    ++next.revision;
    if (identity(*this) == next) queue->expected = next;
}

void WindowBase::submitTextInput(TextInputEdit edit) {
    if (closed_ || !textClient_ || identity(*this) != edit.target) return;
    enqueueText([edit = std::move(edit)](WindowBase& w, const TextInputToken* current) mutable {
        auto client = w.textClient_;
        if (!client || !current) return false;
        // Absolute byte ranges are valid only against the exact document
        // supplied to the input method. Relative typing can follow a commit.
        if (edit.replacement && edit.target != *current) return false;
        edit.target = *current;
        struct Restore {
            WeakRef<WindowBase> window;
            std::optional<TextInputToken> previous;
            ~Restore() {
                window.invoke([&](WindowBase& live) { live.activeInput_ = previous; });
            }
        } restore{WeakRef<WindowBase>(w), std::exchange(w.activeInput_, *current)};
        return client->apply(edit);
    });
}
} // namespace nuski::window::detail
