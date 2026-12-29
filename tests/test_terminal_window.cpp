// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/window/window.h>
#include "../src/window/window_base.h"
#if defined(__linux__) || defined(__FreeBSD__) || defined(__OpenBSD__)
#include "../src/window/xkb_helper.h"
#endif
#ifdef NUSKI_TEST_FONT
#include <nuski/dock/dock_workspace.h>
#include <nuski/ui/ui_context.h>
#endif

#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <limits>

namespace {
using namespace nuski::window;

void check(bool ok, int line) {
    if (ok) return;
    std::fprintf(stderr, "Terminal window check failed on line %d\n", line);
    std::abort();
}
#define CHECK(expr) check((expr), __LINE__)

void headless() {
    static_assert(NativeSurfaceHandle{}.scale120 == 120);
    constexpr auto edges = LayerAnchor::Top | LayerAnchor::Left | LayerAnchor::Right;
    static_assert((edges & LayerAnchor::Left) == LayerAnchor::Left);
    WindowConfig config;
    CHECK(!config.externalPresent);
    config.scale = 1.25f;
    config.externalPresent = true;
    config.role = WindowRole::LayerSurface;
    config.layerShell.anchor = edges;
    auto window = Window::createHeadless(config);
    CHECK(window->surfaceHandle().scale120 == 150);
    window->injectEvent(ResizeEvent{800, 400, 0, 0, 1.5f});
    CHECK(window->surfaceHandle().scale120 == 180);
    CHECK(window->physicalWidth() == 1200);
    window->injectEvent(ResizeEvent{800, 400, 0, 0, std::numeric_limits<float>::quiet_NaN()});
    CHECK(window->surfaceHandle().scale120 == 120);
    CHECK(!window->startInteractiveMove());
    CHECK(!window->startInteractiveResize(3));
    CHECK(!window->setLayerSize(0, 200));
    CHECK(!window->setLayerMargins(1, 2, 3, 4));
    CHECK(!window->setLayerKeyboardInteractivity(LayerKeyboardMode::OnDemand));
    CHECK(!window->unmapLayerSurface());
    CHECK(!window->remapLayerSurface());
    CHECK(!window->pendingConfigureSerial());
    CHECK(window->presentationRefreshNs() == 0);
    CHECK(!window->presentationClockIsMonotonic());
    CHECK(window->flushPendingExternalPresent(800, 400));
    CHECK(!window->flushPendingExternalPresent(799, 400));
    CHECK(!window->flushPendingExternalPresent(800, 399));
    CHECK(window->setAlwaysOnTop(true));
    CHECK(window->setAlwaysOnTop(false));
    CHECK(window->setIdleInhibit(true));
    CHECK(window->setIdleInhibit(false));
    window->hide();
    CHECK(!window->flushPendingExternalPresent(800, 400));
    window->show();
    CHECK(window->flushPendingExternalPresent(800, 400));
    static_assert(static_cast<std::uint8_t>(CursorShape::ResizeNWSE) == 13);
    static_assert(static_cast<std::uint8_t>(CursorShape::Hidden) == 14);
    window->setCursor(CursorShape::Hidden);
    window->setCursor(CursorShape::Default);
    window->close();
    CHECK(!window->setAlwaysOnTop(true));
    CHECK(!window->setIdleInhibit(true));
    CHECK(!window->flushPendingExternalPresent(800, 400));
    auto defaultWindow = Window::createHeadless(WindowConfig{.width = 800, .height = 400});
    CHECK(!defaultWindow->flushPendingExternalPresent(800, 400));
    CHECK(defaultWindow->presentationRefreshNs() == 0);
    CHECK(!defaultWindow->presentationClockIsMonotonic());
    CHECK(!defaultWindow->requestPresentationFeedback([](std::uint64_t) { std::abort(); }));
    defaultWindow->setClipboardText("clipboard");
    defaultWindow->setPrimarySelectionText("primary");
    CHECK(defaultWindow->clipboardText() == "clipboard");
    CHECK(defaultWindow->primarySelectionText() == "primary");
    defaultWindow->setPrimarySelectionText("");
    CHECK(defaultWindow->primarySelectionText().empty());
    CHECK(defaultWindow->clipboardText() == "clipboard");
}

void resizeEdges() {
    constexpr int expected[]{-1, 1, 5, -1, 7, 0, 6, -1, 3, 2, 4, -1};
    for (std::uint32_t edge = 0; edge < std::size(expected); ++edge)
        CHECK(detail::resizeDirection(edge) == expected[edge]);
    CHECK(detail::resizeDirection(UINT32_MAX) == -1);
}

void keys() {
    KeyEvent event{Key::LeftCtrl, 29, true, false, ModCtrl, {}};
    CHECK(event.keysym == 0 && event.baseKeysym == 0);
    PointerButtonEvent x1{1.f, 2.f, MouseButton::X1, true};
    PointerButtonEvent x2{1.f, 2.f, MouseButton::X2, false};
    CHECK(x1.button == MouseButton::X1 && x2.button == MouseButton::X2);
#if defined(__linux__) || defined(__FreeBSD__) || defined(__OpenBSD__)
    CHECK(detail::keyFromXkbKeysym(0x60) == Key::Grave);
    CHECK(detail::keyFromXkbKeysym(0xffb9) == Key::Kp9);
    CHECK(detail::keyFromXkbKeysym(0xff63) == Key::Insert);
    CHECK(detail::keyFromXkbKeysym(0xffec) == Key::RightSuper);
    CHECK(detail::keyFromXkbKeysym(0x1008ff11) == Key::VolumeDown);
    CHECK(detail::keyFromXkbKeysym(0x1008ff12) == Key::VolumeMute);
    CHECK(detail::keyFromXkbKeysym(0x1008ff13) == Key::VolumeUp);
    CHECK(detail::keyFromXkbKeysym(0x1008ff14) == Key::MediaPlayPause);
    CHECK(detail::keyFromXkbKeysym(0x1008ff15) == Key::MediaStop);
    CHECK(detail::keyFromXkbKeysym(0x1008ff16) == Key::MediaPrev);
    CHECK(detail::keyFromXkbKeysym(0x1008ff17) == Key::MediaNext);
    CHECK(detail::keyFromXkbKeysym(0x1008ff31) == Key::MediaPlayPause);
    CHECK(detail::keyFromXkbKeysym(UINT32_MAX) == Key::Unknown);
    detail::XkbHelper xkb;
    CHECK(xkb.key(96, true).key == Key::KpEnter);
    if (!xkb.keymapFromNames("evdev", "pc105", "us", "", "")) return;
    xkb.modifiers(1, 0, 0, 0);
    auto down = xkb.key(30, true);
    CHECK(down.keysym == 'A' && down.baseKeysym == 'a');
    auto up = xkb.key(30, false);
    CHECK(up.keysym == 'A' && up.baseKeysym == 'a');
    CHECK(up.text.empty());
    const auto slash = xkb.key(53, true);
    CHECK(slash.key == Key::Slash);
    CHECK(slash.keysym == '?');
    CHECK(slash.baseKeysym == '/');
    CHECK(slash.text == "?");
    CHECK(xkb.key(96, true).key == Key::KpEnter);
#endif
}

#ifdef NUSKI_TEST_FONT
void dockTabs() {
    auto font = nuski::gfx::FontFace::loadFile(NUSKI_TEST_FONT);
    CHECK(font.has_value());
    nuski::ui::UiContext ctx(std::move(*font));
    nuski::dock::DockWorkspace ws;
    CHECK(ws.addPanel("shell", "sh", std::make_unique<nuski::ui::Widget>()));
    ws.arrange({0, 0, 600, 400});
    const auto before = ws.tabBoundsForPanel("shell");
    CHECK(!ws.setPanelTitle("unknown", "ignored"));
    CHECK(ws.setPanelTitle("shell", "A much longer terminal title"));
    CHECK(ws.panelInfo("shell")->title == "A much longer terminal title");
    nuski::dock::DockChromeStyle style;
    style.colors = ctx.theme;
    style.useCustomColors = true;
    style.tabRadius = 0;
    ws.setChromeStyle(style);
    const auto tab = ws.tabBoundsForPanel("shell");
    CHECK(tab.width > before.width);
    const float x = tab.x + 4, y = tab.y + 4;
    int menus{}, doubles{};
    ws.keep(ws.tabContextMenuRequested.connect([&](std::string id, float px, float py) {
        CHECK(id == "shell" && px == x && py == y);
        ++menus;
    }));
    ws.keep(ws.tabDoubleClicked.connect([&](std::string id) {
        CHECK(ws.setPanelTitle(id, "renamed"));
        ++doubles;
    }));
    CHECK(ws.onPointer({x, y, MouseButton::Right, true}, ctx));
    CHECK(ws.onPointer({x, y, MouseButton::Left, true, ModNone, 2}, ctx));
    CHECK(menus == 1 && doubles == 1);
    CHECK(!ws.isDraggingTab());
    style.useCustomColors = false;
    style.tabFontSize = 11;
    ws.setChromeStyle(style);
    CHECK(!ws.chromeStyle().useCustomColors);
    CHECK(ws.chromeStyle().tabRadius == 0);
    CHECK(ws.chromeStyle().tabFontSize == 11);

    // The double-click handler changed the title and therefore the close target.
    const auto renamed = ws.tabBoundsForPanel("shell");
    const float closeX = renamed.right() - 12, closeY = renamed.y + renamed.height / 2;
    CHECK(ws.onPointer({closeX, closeY, MouseButton::Left, true, ModNone, 2}, ctx));
    CHECK(doubles == 1);
    CHECK(ws.hasPanel("shell"));
    CHECK(ws.onPointer({closeX, closeY, MouseButton::Left, false}, ctx));
    CHECK(!ws.hasPanel("shell"));
}
#endif
} // namespace

int main() {
    headless();
    resizeEdges();
    keys();
#ifdef NUSKI_TEST_FONT
    dockTabs();
#endif
}
