// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "property_cases.h"

#include <nuski/dock/dock_workspace.h>
#include <nuski/ui/overlays.h>
#include <nuski/window/window_manager.h>

namespace properties {
using namespace nuski;
using namespace nuski::ui;

namespace {
void key(Widget& root, UiContext& ctx, window::Key k) {
    ctx.dispatch(root, window::KeyEvent{k, 0, true, false, window::ModNone, {}});
}

struct Layers {
    UiContext ctx;
    OverlayStack root;
    Button& opener = root.emplace<Button>("Open");
    gfx::DrawList list;
    std::string stack;

    explicit Layers(const gfx::FontFace& font) : ctx(font) {
        ctx.RenderFrame(root, list, 360, 220);
        ctx.focus(&opener);
    }

    void step(char op) {
        if (op == 'm') {
            auto menu = std::make_unique<PopupMenu>();
            menu->addItem("open", "Open");
            menu->addItem("save", "Save");
            root.push(std::move(menu), ctx, RectF{20, 20, 0, 0});
            stack += op;
        } else if (op == 'd') {
            root.push(std::make_unique<ModalDialog>("Edit"), ctx);
            stack += op;
        } else if (op == 'n') {
            key(root, ctx, window::Key::Down);
        } else if (!stack.empty()) {
            if (op == 'e') key(root, ctx, window::Key::Escape);
            else require(root.close(ctx), "close overlay");
            stack.pop_back();
        }
        ctx.RenderFrame(root, list, 360, 220);
        check();
    }

    void check() {
        require((root.top() == nullptr) == stack.empty(), "overlay lifetime");
        if (stack.empty()) {
            require(ctx.focused() == &opener, "restore focus");
            return;
        }
        require(bool(dynamic_cast<PopupMenu*>(root.top())) == (stack.back() == 'm'), "overlay order");
        require(root.focusScope() == root.top(), "focus scope");
        if (auto* focus = ctx.focused()) require(focus->within(*root.top()), "focus escaped overlay");
    }
};

struct Windows {
    HeadlessEventLoop loop;
    window::WindowManager manager{loop};
    std::vector<window::WindowHandle> roots, stale;
    window::WindowHandle popup{};

    void close() {
        const auto handle = roots.back();
        roots.pop_back();
        require(manager.close(handle), "first close");
        require(manager.state(handle) == window::WindowState::Closing, "closing state");
        require(!manager.close(handle), "double close");
        loop.run();
        require(!manager.get(popup), "popup must retire with parent");
        popup = {};
        stale.push_back(handle);
    }

    void step(char op) {
        if (op == 'o' && !popup) roots.push_back(manager.createHeadless());
        if (op == 'c' && !roots.empty()) close();
        if (op == 'p' && !roots.empty() && !popup) {
            popup = manager.createPopup(roots.back());
            require(popup && manager.parent(popup) == roots.back(), "popup parent");
        }
        if (op == 'f') loop.run();
        verify();
    }

    void verify() const {
        require(manager.topLevelCount() == roots.size(), "top-level count");
        for (auto h : stale) require(!manager.get(h), "stale handle became live");
        for (auto h : roots) require(manager.get(h), "missing live window");
    }
};

struct Target final : Widget {
    int drops{};
    window::DragAction onDragEnter(const window::DragEnterEvent&, UiContext&) override {
        return window::DragAction::Move;
    }
    window::DragAction onDragMove(const window::DragMoveEvent&, UiContext&) override {
        return window::DragAction::Move;
    }
    window::DragAction onDragDrop(const window::DragDropEvent& event, UiContext&) override {
        require(event.payload.entries.at(0).mimeType == "text/plain", "drop payload");
        ++drops;
        return window::DragAction::Move;
    }
};

struct Drag {
    UiContext ctx;
    Widget root;
    Target& target = root.emplace<Target>();
    gfx::DrawList list;
    bool active{};
    int drops{};

    explicit Drag(const gfx::FontFace& font) : ctx(font) { ctx.RenderFrame(root, list, 128, 64); }

    void step(char op) {
        if (op == 'b') {
            DragPayload data;
            data.payload.entries.push_back({"text/plain", {'x'}});
            require(ctx.beginDrag(root, std::move(data)) == !active, "begin drag");
            active = true;
        } else if (op == 'm') {
            ctx.dispatch(root, window::PointerMoveEvent{20, 20});
        } else if (op == 'c') {
            ctx.cancelDrag();
            active = false;
        } else {
            const bool inside = op == 'r';
            ctx.dispatch(root, window::PointerButtonEvent{inside ? 20.f : -1.f, 20,
                                                          window::MouseButton::Left, false});
            if (inside && active) ++drops;
            active = false;
        }
        require(ctx.isDragging() == active, "drag session");
        require(target.drops == drops, "exactly one accepted drop");
    }
};

struct Panels {
    dock::DockWorkspace workspace;
    bool tool{};

    Panels() { require(workspace.addPanel("doc", "Document", std::make_unique<Widget>()), "document"); }

    void step(char op) {
        if (op == 'a' && !tool) {
            require(workspace.addPanel("tool", "Tools", std::make_unique<Widget>(), "doc"), "add panel");
            tool = true;
        } else if (op == 'c') {
            require(workspace.closePanel("tool") == tool, "panel close");
            tool = false;
        } else if (op == 's') {
            auto saved = workspace.saveLayoutJson();
            require(workspace.restoreLayoutJson(saved), "restore dock layout");
            require(workspace.saveLayoutJson() == saved, "dock round trip");
        } else if (tool) {
            move(op);
        }
        require(workspace.panelCount() == (tool ? 2u : 1u), "dock count");
        require(workspace.isPanelDocked("tool") == tool, "tool membership");
        require(workspace.isPanelDocked("doc"), "document membership");
    }

    void move(char op) {
        if (op == 'a') {
            require(workspace.setActivePanel("tool"), "activate panel");
            require(workspace.activePanelId() == "tool", "active panel");
            return;
        }
        const auto zone = op == 'l' ? dock::DockZone::West :
                          op == 'r' ? dock::DockZone::East : dock::DockZone::Center;
        require(workspace.movePanel("tool", "doc", zone), "dock panel");
    }
};
} // namespace

void overlays(const gfx::FontFace& font, std::string_view tape) {
    Layers layers(font);
    for (char op : tape) layers.step(op);
    while (!layers.stack.empty()) layers.step('x');
}

void windows(const gfx::FontFace&, std::string_view tape) {
    Windows fixture;
    for (char op : tape) fixture.step(op);
    while (!fixture.roots.empty()) fixture.step('c');
}

void drag(const gfx::FontFace& font, std::string_view tape) {
    Drag fixture(font);
    for (char op : tape) fixture.step(op);
    fixture.step('c');
}

void docking(const gfx::FontFace&, std::string_view tape) {
    Panels fixture;
    for (char op : tape) fixture.step(op);
}

} // namespace properties
