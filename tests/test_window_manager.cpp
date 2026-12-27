// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/window/window_manager.h>

#include <cstdlib>
#include <iostream>

namespace {
using namespace nuski;
using namespace nuski::window;

void require(bool value, const char* reason) {
    if (value) return;
    std::cerr << reason << '\n';
    std::abort();
}

void placement() {
    constexpr gfx::RectF area{10, 20, 300, 200};
    constexpr gfx::SizeF size{80, 60};
    constexpr gfx::RectF edge{280, 185, 10, 15};
    auto rect = solvePopupPlacement({30, 40, 5, 10}, size, area);
    require(rect.x == 30 && rect.y == 50, "anchor below left");
    rect = solvePopupPlacement(edge, size, area);
    require(rect.x == 210 && rect.y == 125, "flip both axes");
    rect = solvePopupPlacement(edge, size, area, false, true);
    require(rect.x == 230 && rect.y == 125, "slide x only");
    rect = solvePopupPlacement(edge, size, area, true, false);
    require(rect.x == 210 && rect.y == 160, "slide y only");
    rect = solvePopupPlacement({-20, -10, 1, 1}, size, area, false, false);
    require(rect.x == 10 && rect.y == 20, "clamp negative coordinates");
    rect = solvePopupPlacement(edge, {400, 500}, area);
    require(rect.x == 10 && rect.y == 20 && rect.width == 400 && rect.height == 500,
            "oversize retains requested dimensions");
}

void placementAtLimits() {
    constexpr gfx::RectF area{10, 20, 300, 120};
    constexpr gfx::SizeF size{80, 60};
    auto rect = solvePopupPlacement({-10, 80, 120, 10}, size, area);
    require(rect.x == 30 && rect.y == 20, "flip from left overflow and fit exactly above");
    rect = solvePopupPlacement({-10, -20, 120, 10}, size, area);
    require(rect.x == 30 && rect.y == 20, "flip x and slide down to the top edge");
    rect = solvePopupPlacement({140, 70, 20, 10}, {200, 90}, area);
    require(rect.x == 110 && rect.y == 50, "slide preferred position when neither side fits");
}

void independentWindows() {
    HeadlessEventLoop loop;
    WindowManager manager(loop);
    auto a = manager.createHeadless();
    auto b = manager.createHeadless();
    require(a && b && a != b && manager.topLevelCount() == 2, "two roots");
    require(manager.state(a) == WindowState::Visible, "configured headless window");
    require(manager.close(a) && !manager.close(a), "close once");
    require(manager.state(a) == WindowState::Closing, "closing before dispatch");
    require(!manager.createPopup(a), "reject closing parent");
    loop.run();
    require(!manager.get(a) && manager.state(a) == WindowState::Retired, "retired");
    require(!manager.get(b)->isClosed() && manager.topLevelCount() == 1, "independent root");
}

void staleHandles() {
    HeadlessEventLoop loop;
    WindowManager manager(loop);
    auto a = manager.createHeadless();
    manager.close(a);
    loop.run();
    auto c = manager.createHeadless();
    require(a.index == c.index && a.generation != c.generation, "slot reuse");
    require(!manager.get(a) && !manager.close(a) && !manager.createPopup(a), "stale handle");
    require(!manager.get({UINT32_MAX, 12}) && !manager.close({}), "invalid handles");
    require(!manager.get(c)->isClosed(), "replacement unaffected");
}

void cascadingClose() {
    HeadlessEventLoop loop;
    std::vector<WindowHandle> order;
    WindowManager manager(loop);
    auto root = manager.createHeadless();
    auto first = manager.createPopup(root);
    auto second = manager.createPopup(root);
    auto nested = manager.createPopup(second);
    require(manager.parent(nested) == second && manager.parent(second) == root, "popup parents");
    require(manager.topLevelCount() == 1, "popups excluded");
    for (auto handle : {root, first, second, nested}) {
        manager.get(handle)->setEventCallback([&, handle](const InputEvent& event) {
            if (!std::holds_alternative<CloseEvent>(event)) return;
            require(manager.state(handle) == WindowState::Closing, "callback before retirement");
            order.push_back(handle);
        });
    }
    manager.get(root)->injectEvent(CloseEvent{});
    require(manager.get(nested)->isClosed() && manager.get(first)->isClosed(), "cascade immediate");
    loop.run();
    require(order == std::vector{nested, second, first, root}, "child-first dismissal");
    for (auto handle : order) require(!manager.get(handle), "cascade retirement");
}

void destroyActiveHierarchy() {
    HeadlessEventLoop loop;
    std::vector<WindowHandle> order;
    WindowHandle root, popup, nested;
    struct TrackDestruction {
        std::vector<WindowHandle>& order;
        WindowHandle handle;
        ~TrackDestruction() { order.push_back(handle); }
    };
    {
        WindowManager manager(loop);
        auto spare = manager.createHeadless();
        root = manager.createHeadless();
        manager.close(spare);
        loop.run();
        popup = manager.createPopup(root);
        nested = manager.createPopup(popup);
        require(popup.index == spare.index && nested, "active hierarchy with a reused slot");
        // Each callback holds the last reference to its tracker until window destruction.
        for (auto handle : {root, popup, nested}) {
            auto* window = manager.get(handle);
            auto tracker = std::make_shared<TrackDestruction>(order, handle);
            window->setEventCallback([tracker](const InputEvent&) {
                require(false, "queued event outlived manager");
            });
            window->injectEvent(FocusEvent{true});
        }
    }
    require(order == std::vector{nested, popup, root},
            "destroy descendants before their parents");
    loop.run();
}

void directPopups() {
    HeadlessEventLoop loop, other;
    WindowConfig config;
    config.scale = 2;
    auto parent = Window::createHeadless(config, loop);
    PopupConfig popup{25, 30, 100, 40};
    require(!Window::createPopup(*parent, popup, other), "reject different loop");
    auto child = Window::createHeadlessPopup(*parent, popup, loop);
    require(child && child->physicalWidth() == 200, "inherit parent scale");
    require(child->popupRect()->x == 25 && child->popupRect()->y == 30, "point placement");
    popup.anchorRect = {80, 30, 10, 5};
    popup.width = 30;
    popup.height = 20;
    auto sub = Window::createPopup(*child, popup, loop);
    require(sub && sub->popupRect()->x == 60 && sub->popupRect()->y == 10, "local flip");
    popup.width = 0;
    require(!Window::createPopup(*parent, popup, loop), "reject zero width");
    parent.reset();
    require(child->isClosed() && sub->isClosed(), "owner destruction dismisses descendants");
}

void retiredCallbacks() {
    HeadlessEventLoop loop;
    int calls = 0;
    {
        WindowManager manager(loop);
        auto h = manager.createHeadless();
        auto* w = manager.get(h);
        w->setEventCallback([&](const InputEvent& e) {
            require(manager.get(h) != nullptr, "no retired input");
            if (std::holds_alternative<CloseEvent>(e)) ++calls;
        });
        w->setPlatformEventCallback([&](const PlatformEvent&) { ++calls; });
        w->requestFrame();
        w->close();
        loop.post([&] {
            require(!manager.get(h), "retired before next post");
            auto replacement = manager.createHeadless();
            manager.get(replacement)->requestFrame();
        });
        loop.run();
        require(calls == 1, "exactly one close delivered");
        auto abandoned = manager.createHeadless();
        manager.get(abandoned)->setEventCallback([&](const InputEvent&) { ++calls; });
        manager.get(abandoned)->setPlatformEventCallback([&](const PlatformEvent&) { ++calls; });
        manager.get(abandoned)->injectEvent(FocusEvent{true});
        manager.get(abandoned)->injectPlatformEvent(PointerLeaveEvent{});
    }
    loop.run();
    require(calls == 1, "queued input and platform callbacks expire with manager");
}

void replacementDuringClose() {
    HeadlessEventLoop loop;
    WindowManager manager(loop);
    manager.quitOnLastWindowClosed(true);
    auto original = manager.createHeadless();
    WindowHandle replacement;
    manager.get(original)->setEventCallback([&](const InputEvent& event) {
        if (!std::holds_alternative<CloseEvent>(event)) return;
        replacement = manager.createHeadless();
        require(replacement.index != original.index, "closing slot stays reserved");
    });
    manager.close(original);
    loop.run();
    require(manager.get(replacement) && !manager.get(original), "callback can grow slot table");
    require(manager.topLevelCount() == 1 && loop.post([] {}), "replacement prevents early quit");
}

void notificationToastExclusion() {
    HeadlessEventLoop loop;
    WindowManager manager(loop);
    WindowConfig config;
    config.role = WindowRole::NotificationToast;
    auto toast = manager.createHeadless(config);
    auto root = manager.createHeadless();
    require(toast && root && manager.topLevelCount() == 1, "toast excluded from roots");
    require(manager.state(toast) == WindowState::Visible, "toast configured");
    require(manager.close(toast), "close toast");
    loop.run();
    require(manager.state(toast) == WindowState::Retired && !manager.get(toast), "toast retired");
    require(manager.get(root) && manager.topLevelCount() == 1, "root unaffected by toast");
}

void notificationToastQuitPolicy() {
    HeadlessEventLoop loop;
    WindowManager manager(loop);
    manager.quitOnLastWindowClosed(true);
    WindowConfig config;
    config.role = WindowRole::NotificationToast;
    auto loneToast = manager.createHeadless(config);
    manager.close(loneToast);
    loop.run();
    require(loop.post([] {}), "toast alone never triggers auto quit");
    auto root = manager.createHeadless();
    auto transient = manager.createHeadless(config);
    require(root && transient && manager.topLevelCount() == 1, "mixed root accounting");
    manager.close(root);
    loop.run();
    require(manager.get(transient) && !manager.get(root), "toast survives root retirement");
    require(!loop.post([] {}), "toast does not keep quit policy alive");
}

void roleSupportQuery() {
    HeadlessEventLoop loop;
    WindowManager manager(loop);
    require(manager.supportsRole(WindowRole::TopLevel), "top-level support query");
#if defined(__linux__) || defined(__FreeBSD__) || defined(__OpenBSD__)
    const char* wayland = std::getenv("WAYLAND_DISPLAY");
    const char* x11 = std::getenv("DISPLAY");
    const bool headlessOnly = (!wayland || !*wayland) && (!x11 || !*x11);
    if (headlessOnly) {
        require(manager.supportsRole(WindowRole::NotificationToast), "headless toast support query");
    } else {
        (void)manager.supportsRole(WindowRole::NotificationToast);
    }
#else
    require(!manager.supportsRole(WindowRole::NotificationToast), "non-unix toast unsupported");
#endif
}

void quitPolicy() {
    HeadlessEventLoop loop;
    WindowManager manager(loop);
    manager.quitOnLastWindowClosed(true);
    auto a = manager.createHeadless();
    auto b = manager.createHeadless();
    auto popup = manager.createPopup(a);
    manager.close(popup);
    manager.close(a);
    loop.run();
    require(loop.post([] {}), "surviving root keeps loop alive");
    manager.quitOnLastWindowClosed(false);
    manager.close(b);
    loop.run();
    require(loop.post([] {}), "auto quit disabled");
    manager.quitOnLastWindowClosed(true);
    auto last = manager.createHeadless();
    manager.get(last)->close();
    loop.run();
    require(!loop.post([] {}) && !manager.get(last), "quit on last root retirement");
}

void independentTwoWindowCloseReopenBothOrders() {
    HeadlessEventLoop loop;
    WindowManager manager(loop);
    manager.quitOnLastWindowClosed(true);

    const auto doc1 = manager.createHeadless();
    const auto settings1 = manager.createHeadless();
    require(bool(doc1), "initial document window created");
    require(bool(settings1), "initial settings window created");
    require(manager.topLevelCount() == 2, "both top-level windows tracked");

    // Order 1: close document first, settings survives and reopens document.
    require(manager.close(doc1), "close document first");
    loop.run();
    require(!manager.get(doc1), "document retired");
    require(manager.get(settings1) != nullptr, "settings survived document close");
    require(manager.topLevelCount() == 1, "one top-level survivor after document close");
    require(loop.post([] {}), "loop stays active with surviving settings window");
    loop.run();

    const auto doc2 = manager.createHeadless();
    require(bool(doc2), "reopened document window created");
    require(doc2.generation != doc1.generation, "reopened document gets fresh generation");
    require(manager.topLevelCount() == 2, "both windows active after document reopen");

    // Order 2: close settings first, document survives and reopens settings.
    require(manager.close(settings1), "close settings first");
    loop.run();
    require(!manager.get(settings1), "settings retired");
    require(manager.get(doc2) != nullptr, "document survived settings close");
    require(manager.topLevelCount() == 1, "one top-level survivor after settings close");
    require(loop.post([] {}), "loop stays active with surviving document window");
    loop.run();

    const auto settings2 = manager.createHeadless();
    require(bool(settings2), "reopened settings window created");
    require(settings2.generation != settings1.generation, "reopened settings gets fresh generation");
    require(manager.topLevelCount() == 2, "both windows active after settings reopen");

    // Closing both remaining windows exits the loop cleanly.
    require(manager.close(doc2), "close reopened document");
    require(manager.close(settings2), "close reopened settings");
    loop.run();
    require(manager.topLevelCount() == 0, "all top-level windows retired");
    require(!loop.post([] {}), "loop quit after last top-level retired");
}
} // namespace

int main() {
    placement();
    placementAtLimits();
    independentWindows();
    staleHandles();
    cascadingClose();
    destroyActiveHierarchy();
    directPopups();
    retiredCallbacks();
    replacementDuringClose();
    notificationToastExclusion();
    notificationToastQuitPolicy();
    roleSupportQuery();
    quitPolicy();
    independentTwoWindowCloseReopenBothOrders();
}
