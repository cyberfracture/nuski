// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/ui/dnd.h>
#include <nuski/ui/ui_context.h>

#include <algorithm>
#include <cmath>
#include <string_view>
#include <type_traits>
#include <utility>

namespace nuski::ui {
namespace {
using window::DragAction;
constexpr std::string_view uriList = "text/uri-list";

Widget* live(WeakRef<Widget> ref) {
    Widget* result{};
    ref.invoke([&](Widget& widget) { result = &widget; });
    return result;
}

bool valid(Widget* widget, Widget& root) {
    return widget && widget->interactive() && widget->within(*root.focusScope());
}

Widget* dropHit(Widget& root, float x, float y) {
    if (!std::isfinite(x) || !std::isfinite(y)) return nullptr;
    auto* hit = root.hitTest(x, y);
    return valid(hit, root) ? hit : nullptr;
}

bool allowed(DragAction mask, DragAction choice) {
    return (choice == DragAction::Move || choice == DragAction::Copy || choice == DragAction::Link) &&
           window::hasAction(mask, choice);
}

bool offered(const std::vector<std::string>& types, std::string_view mime) {
    return !mime.empty() && std::ranges::find(types, mime) != types.end();
}

bool canCopyFiles(DragAction actions, const std::vector<std::string>& types) {
    return window::hasAction(actions, DragAction::Copy) && offered(types, uriList);
}

template<class Event>
bool isFileCopy(const Event& event) {
    return event.chosenAction && *event.chosenAction == DragAction::Copy &&
           event.chosenMime && *event.chosenMime == uriList &&
           canCopyFiles(event.allowedActions, event.mimeTypes);
}

} // namespace

struct DragManager::Session {
    WeakRef<Widget> root, source, target;
    DragPayload data;
    std::vector<std::string> types;
    std::string mime;
    DragAction action{};
    float x{}, y{};
    bool local{}, positioned{};
    bool fileFallback{};
    bool sentFileCopy{};
    std::uint64_t revision{};

    bool at(float px, float py) const {
        return positioned && x == px && y == py;
    }

    bool needsFinalMove(const window::DragDropEvent& event) const {
        return !local && positioned && !at(event.x, event.y);
    }

    void position(float px, float py) {
        if (!std::isfinite(px) || !std::isfinite(py)) return;
        x = px;
        y = py;
        positioned = true;
    }

    bool validSource(Widget& scope) const {
        return !local || valid(live(source), scope);
    }

    bool offerFileFallback() const {
        return action == DragAction::None && fileFallback && canCopyFiles(data.allowedActions, types);
    }

    // deliverDrop supplies the negotiated MIME as the single payload entry.
    DragAction dropFallback(const window::DragDropEvent& event) const {
        if (!fileFallback || !event.chosenAction || *event.chosenAction != DragAction::Copy ||
            !canCopyFiles(event.allowedActions & data.allowedActions, types))
            return DragAction::None;
        const auto& entries = event.payload.entries;
        if (entries.size() != 1 || entries.front().mimeType != uriList || !event.payload.valid())
            return DragAction::None;
        return DragAction::Copy;
    }

    bool accepts(Widget& scope, const window::DragDropEvent& event) const {
        if (!allowed(event.allowedActions, action) || !event.payload.valid() || !validSource(scope))
            return false;
        return std::ranges::find(event.payload.entries, mime, &window::ClipboardMimeData::Entry::mimeType)
            != event.payload.entries.end();
    }

    DragAction deliver(Widget& scope, UiContext& ctx, const window::DragDropEvent& event,
                       DragAction fallback) {
        auto* hit = live(target);
        if (!hit || !accepts(scope, event) || dropHit(scope, event.x, event.y) != hit) {
            leave(ctx);
            return fallback;
        }
        if (event.chosenAction) *event.chosenAction = action;
        const auto choice = hit->onDragDrop(event, ctx);
        if (choice == DragAction::None) return fallback;
        return choice == action ? choice : DragAction::None;
    }

    void leave(UiContext& ctx) {
        action = DragAction::None;
        mime.clear();
        std::exchange(target, {}).invoke([&](Widget& widget) { widget.onDragLeave(ctx); });
    }

    void negotiate(Widget& widget, UiContext& ctx, bool entering) {
        const auto before = revision;
        auto selected = offered(types, mime) ? mime : types.front();
        DragAction feedback{};
        const auto mask = data.allowedActions;
        const auto choice = entering
            ? widget.onDragEnter({x, y, types, mask, &feedback, &selected}, ctx)
            : widget.onDragMove({x, y, types, mask, &feedback, &selected}, ctx);
        if (before != revision) return;
        action = DragAction::None;
        mime.clear();
        if (!target.alive() || !allowed(mask, choice) || !offered(types, selected)) return;
        action = choice;
        mime = std::move(selected);
    }
};

bool DragManager::active() const {
    return session_ && (!session_->local || session_->source.alive());
}

bool DragManager::local() const {
    return active() && session_->local;
}

bool DragManager::begin(Widget& source, DragPayload data) {
    constexpr auto actions = DragAction::Copy | DragAction::Move | DragAction::Link;
    if (session_ && !active()) cancel();
    if (session_ || ctx_.isBlurring() || !source.interactive() || !data.payload.valid() ||
        !window::hasAction(actions, data.allowedActions)) return false;
    auto s = std::make_shared<Session>();
    s->local = true;
    s->source = WeakRef<Widget>(source);
    s->data = std::move(data);
    for (const auto& entry : s->data.payload.entries) s->types.push_back(entry.mimeType);
    session_ = s;
    ctx_.cancelCapture();
    ctx_.hover(nullptr);
    ctx_.cancelTooltip();
    ctx_.invalidateRetained();
    ctx_.syncCursor();
    return session_ == s;
}

void DragManager::cancel() {
    auto old = std::exchange(session_, {});
    if (!old) return;
    old->leave(ctx_);
    ctx_.invalidateRetained();
    ctx_.syncCursor();
    if (ctx_.window) ctx_.window->requestFrame();
}

void DragManager::validate(Widget& root) {
    if (!session_) return;
    if (!session_->validSource(root)) return cancel();
    if ((session_->target.alive() || session_->action != DragAction::None) &&
        !valid(live(session_->target), root)) leave();
}

void DragManager::remove(Widget& subtree) {
    if (!session_) return;
    if (auto* source = live(session_->source); source && source->within(subtree)) return cancel();
    if (auto* target = live(session_->target); target && target->within(subtree)) leave();
}

void DragManager::leave(bool pointerLeft) {
    if (auto s = session_) {
        ++s->revision;
        if (pointerLeft) s->positioned = false;
        s->leave(ctx_);
    }
}

void DragManager::move(Widget& root, float x, float y) {
    const auto s = session_;
    if (!s) return;
    if (!s->validSource(root)) return cancel();
    if (s->types.empty()) return leave();
    const auto revision = ++s->revision;
    auto* hit = dropHit(root, x, y);
    if (!hit) {
        s->position(x, y);
        return leave();
    }
    const bool entering = hit != live(s->target);
    if (entering) {
        WeakRef<Widget> next(*hit);
        s->leave(ctx_);
        if (session_ != s || revision != s->revision || !valid(live(next), root)) return;
        s->target = next;
    }
    s->root = WeakRef<Widget>(root);
    s->position(x, y);
    s->negotiate(*hit, ctx_, entering);
}

namespace {
template<class Event>
void feedback(const Event& event, DragAction action, const std::string& mime) {
    if (event.chosenAction) *event.chosenAction = action;
    if (event.chosenMime) *event.chosenMime = mime;
}
} // namespace

template<class Event>
bool DragManager::offer(Widget& root, const Event& event) {
    const bool incomingFileCopy = isFileCopy(event);
    feedback(event, DragAction::None, {});
    if constexpr (std::is_same_v<Event, window::DragEnterEvent>) {
        cancel();
        if (session_ || ctx_.isBlurring()) return false;
        session_ = std::make_shared<Session>();
        ctx_.cancelCapture();
        ctx_.hover(nullptr);
        ctx_.invalidateRetained();
    }
    const auto s = session_;
    if (!s || s->local) return false;
    // A move can echo our last reply even after leave() cleared the target.
    const bool fallback = incomingFileCopy && !s->sentFileCopy;
    s->fileFallback |= fallback;
    s->types = event.mimeTypes;
    s->data.allowedActions = event.allowedActions;
    move(root, event.x, event.y);
    if (session_ != s) return false;
    if (s->offerFileFallback()) {
        feedback(event, DragAction::Copy, std::string(uriList));
        s->sentFileCopy = true;
    } else {
        feedback(event, s->action, s->mime);
        s->sentFileCopy = s->action == DragAction::Copy && s->mime == uriList;
    }
    return true;
}

template bool DragManager::offer(Widget&, const window::DragEnterEvent&);
template bool DragManager::offer(Widget&, const window::DragMoveEvent&);

void DragManager::release(Widget& root, float x, float y) {
    auto s = session_;
    if (!local()) return;
    if (!s->at(x, y)) move(root, x, y);
    if (session_ != s) return;
    DragAction action = s->action;
    drop(root, {x, y, std::move(s->data.payload), s->data.allowedActions, &action});
}

bool DragManager::drop(Widget& root, const window::DragDropEvent& event) {
    auto s = session_;
    const auto fallback = s ? s->dropFallback(event) : DragAction::None;
    if (event.chosenAction) *event.chosenAction = DragAction::None;
    if (!s) return false;
    // Native releases may carry a final coordinate without a preceding motion.
    if (s->needsFinalMove(event)) move(root, event.x, event.y);
    if (session_ != s) return false;
    session_.reset();
    ctx_.invalidateRetained();
    const auto choice = s->deliver(root, ctx_, event, fallback);
    if (event.chosenAction) *event.chosenAction = choice;
    return true;
}

bool DragManager::hovering(Widget& target) const {
    if (!active() || live(session_->target) != &target) return false;
    auto* root = live(session_->root);
    return root && valid(&target, *root) && root->hitTest(session_->x, session_->y) == &target &&
           session_->validSource(*root);
}

void DragManager::refresh(Widget& target) {
    if (!hovering(target)) return;
    move(*live(session_->root), session_->x, session_->y);
    ctx_.syncCursor();
    if (ctx_.window) ctx_.window->requestFrame();
}

window::CursorShape DragManager::cursor() const {
    if (session_->action == DragAction::Move) return window::CursorShape::Move;
    if (session_->action == DragAction::None) return window::CursorShape::NoDrop;
    return window::CursorShape::Copy;
}

void DragManager::paint(Painter& painter, float width, float height) const {
    if (!local() || !session_->positioned || session_->data.ghostLabel.empty()) return;
    const auto& label = session_->data.ghostLabel;
    const float w = std::min({width, 280.f, ctx_.width(label, 13.f) + 24.f});
    if (w <= 24.f || height < 28.f) return;
    RectF pill{std::clamp(session_->x + 14.f, 0.f, width - w),
               std::clamp(session_->y + 16.f, 0.f, height - 28.f), w, 28.f};
    auto bg = ctx_.theme.accent;
    bg.a = 224;
    painter.setSemanticId(0);
    ctx_.fill(painter, pill, bg, 14.f);
    ctx_.text(painter, inset(pill, 12.f, 0.f), label, ctx_.theme.onAccent, 13.f, true);
}

} // namespace nuski::ui
