// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once

#include <nuski/ui/widget.h>

#include <memory>
#include <string>

namespace nuski::ui {

struct DragPayload {
    window::ClipboardMimeData payload;
    window::DragAction allowedActions{window::DragAction::Move};
    std::string ghostLabel;
    // Only these explicitly public representations may leave the window.
    window::DragAction externalAllowedActions{window::DragAction::None};
    std::vector<std::string> externalDeferredFormats{};
    window::OutboundDragRequest::Provider provideExternal{};
    std::function<void(window::DragOutcome)> onExternalFinished{};
    // Only explicitly supplied public representations may leave the widget tree.
    window::ClipboardMimeData externalImmediate{};
};

enum class DropPosition { OnItem, AboveItem, BelowItem };

// One session per context. Native feedback pointers never outlive dispatch.
class DragManager {
    friend class UiContext;
    friend class TreeView;
    explicit DragManager(UiContext& context) : ctx_(context) {}

    struct Session;
    UiContext& ctx_;
    std::shared_ptr<Session> session_;

    bool active() const;
    bool local() const;
    bool nativeActive() const;
    bool begin(Widget& source, DragPayload data);
    void startExternal(const std::shared_ptr<Session>& session);
    void cancel();
    void validate(Widget& root);
    void remove(Widget& subtree);
    void leave(bool pointerLeft = false);
    void move(Widget& root, float x, float y);
    void release(Widget& root, float x, float y);
    template<class Event> bool offer(Widget& root, const Event& event);
    bool drop(Widget& root, const window::DragDropEvent& event);
    bool hovering(Widget& target) const;
    void refresh(Widget& target);
    window::CursorShape cursor() const;
    void paint(Painter& painter, float width, float height) const;
};

} // namespace nuski::ui
