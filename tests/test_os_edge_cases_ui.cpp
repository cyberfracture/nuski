// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include <nuski/a11y/dbus_wire.h>
#include <nuski/core/event_loop.h>
#include <nuski/ui/app_chrome.h>
#include <nuski/ui/controls.h>
#include <nuski/ui/desktop_controls.h>
#include <nuski/ui/layout.h>
#include <nuski/ui/overlays.h>
#include <nuski/ui/rich_controls.h>
#include <nuski/ui/scroll_area.h>
#include <nuski/ui/text_controls.h>
#include <nuski/ui/ui_context.h>
#include <nuski/window/input.h>

#include <cmath>
#include <cstdint>
#include <exception>
#include <functional>
#include <initializer_list>
#include <iostream>
#include <limits>
#include <memory>
#include <source_location>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace nuski;
using namespace nuski::ui;

namespace {

void check(bool ok, std::source_location at = std::source_location::current()) {
    if (!ok) {
        throw std::runtime_error(std::string(at.file_name()) + ":" + std::to_string(at.line()));
    }
}

KeyEvent makeKey(Key key, std::uint8_t mods = window::ModNone, bool pressed = true,
                 std::string text = {}) {
    KeyEvent e;
    e.key = key;
    e.pressed = pressed;
    e.mods = mods;
    e.text = std::move(text);
    return e;
}

PointerButtonEvent makeButton(float x, float y, MouseButton btn, bool pressed,
                              std::uint8_t count = 1, std::uint8_t mods = window::ModNone) {
    PointerButtonEvent e;
    e.x = x;
    e.y = y;
    e.button = btn;
    e.pressed = pressed;
    e.mods = mods;
    e.clickCount = count;
    return e;
}

PointerMoveEvent makeMove(float x, float y, std::uint8_t mods = window::ModNone) {
    PointerMoveEvent e;
    e.x = x;
    e.y = y;
    e.mods = mods;
    return e;
}

ScrollEvent makeScroll(float x, float y, float dx, float dy,
                       std::uint8_t mods = window::ModNone) {
    ScrollEvent e;
    e.x = x;
    e.y = y;
    e.deltaX = dx;
    e.deltaY = dy;
    e.mods = mods;
    return e;
}

gfx::Vec2 centerOf(RectF r) {
    return {r.x + r.width * 0.5f, r.y + r.height * 0.5f};
}

bool allFinite(std::initializer_list<float> values) {
    for (float v : values) {
        if (!std::isfinite(v)) return false;
    }
    return true;
}

void assertCleanDrawList(const gfx::DrawList& list) {
    for (const auto& p : list.prims()) {
        check(allFinite({p.x0, p.y0, p.x1, p.y1, p.p0, p.p1, p.p2, p.p3, p.aux0, p.aux1}));
        check(p.x1 >= p.x0);
        check(p.y1 >= p.y0);
    }
    for (const auto& cl : list.clips()) {
        check(allFinite({cl.x0, cl.y0, cl.x1, cl.y1, cl.r_tl, cl.r_tr, cl.r_br, cl.r_bl}));
        check(cl.x1 >= cl.x0);
        check(cl.y1 >= cl.y0);
    }
}

void assertValidBoundsTree(const Widget& w) {
    check(allFinite({w.bounds.x, w.bounds.y, w.bounds.width, w.bounds.height}));
    check(w.bounds.width >= 0.f);
    check(w.bounds.height >= 0.f);
    check(allFinite({w.clippedBounds.x, w.clippedBounds.y, w.clippedBounds.width,
                     w.clippedBounds.height}));
    check(w.clippedBounds.width >= 0.f);
    check(w.clippedBounds.height >= 0.f);
    for (const auto& child : w.children()) assertValidBoundsTree(*child);
}

std::size_t countGlyphMasks(const gfx::DrawList& list) {
    std::size_t count = 0;
    for (const auto& p : list.prims()) {
        if (p.kind == static_cast<std::uint8_t>(gfx::PrimKind::GlyphMask)) ++count;
    }
    return count;
}

struct Scene {
    gfx::DrawList list;
    UiContext c;
    OverlayStack root;

    explicit Scene(const gfx::FontFace& face, EventLoop* loop = nullptr)
        : c(face, themeTokens(), loop) {
        root.role = SemanticRole::Window;
    }

    void frame(float w = 480.f, float h = 320.f, float scale = 1.f) {
        c.RenderFrame(root, list, w, h, scale);
    }

    bool send(const window::InputEvent& e) { return c.dispatch(root, e); }

    bool clickAt(float x, float y, MouseButton btn = MouseButton::Left, std::uint8_t count = 1) {
        send(makeButton(x, y, btn, true, count));
        return send(makeButton(x, y, btn, false, count));
    }

    bool click(const Widget& w, MouseButton btn = MouseButton::Left, std::uint8_t count = 1) {
        const auto pt = centerOf(w.bounds);
        return clickAt(pt.x, pt.y, btn, count);
    }
};

class FocusProbe final : public Widget {
public:
    FocusProbe() {
        states.focusable = true;
        preferred = {60.f, 32.f};
    }

    int focusTrueCount{0};
    int focusFalseCount{0};
    std::function<void(bool)> hook;

    void onFocus(bool focused) override {
        if (focused) {
            ++focusTrueCount;
        } else {
            ++focusFalseCount;
        }
        if (hook) hook(focused);
    }
};

class ClickCountButton final : public Button {
public:
    explicit ClickCountButton(std::string caption) : Button(std::move(caption)) {}

    std::uint8_t lastPressClickCount{0};

    bool onPointer(const PointerButtonEvent& e, UiContext& c) override {
        if (e.pressed) lastPressClickCount = e.clickCount;
        return Button::onPointer(e, c);
    }
};

void mutateRadioSiblings(FlexBox& col, WeakRef<RadioButton>& victimRef) {
    victimRef.invoke([&](RadioButton& victim) { (void)col.take(victim); });
    for (int i = 0; i < 32; ++i) {
        col.emplace<Label>("extra");
    }
}

// --- U1a: Mouse chord capture corruption ---

void testU1aMouseChordCapture(const gfx::FontFace& face) {
    Scene s(face);
    auto& col = s.root.emplace<FlexBox>(Direction::Column, 8.f, 8.f);
    auto& slider = col.emplace<Slider>(0.f, 100.f, 0.f);
    slider.preferred = {200.f, 28.f};
    s.frame(320.f, 120.f);

    const float y = slider.bounds.y + slider.bounds.height * 0.5f;
    const float startX = slider.bounds.x + 50.f;
    const float endX = slider.bounds.x + 170.f;

    s.send(makeButton(startX, y, MouseButton::Left, true));
    check(s.c.captured() == &slider);
    check(slider.states.pressed);
    const float valAfterLeftPress = slider.value();

    // Right press and release while Left is held must not abort Left drag or clear capture.
    s.send(makeButton(startX, y, MouseButton::Right, true));
    check(s.c.captured() == &slider);
    check(slider.states.pressed);

    s.send(makeButton(startX, y, MouseButton::Right, false));
    check(s.c.captured() == &slider);
    check(slider.states.pressed);

    s.send(makeMove(endX, y));
    check(s.c.captured() == &slider);
    check(slider.value() > valAfterLeftPress + 20.f);

    s.send(makeButton(endX, y, MouseButton::Left, false));
    check(s.c.captured() == nullptr);
    check(!slider.states.pressed);
}

// --- U1c: UiContext::focus() re-entrancy corruption ---

void testU1cFocusReentrancy(const gfx::FontFace& face) {
    Scene s(face);
    auto& row = s.root.emplace<FlexBox>(Direction::Row, 8.f, 8.f);
    auto& widgetA = row.emplace<FocusProbe>();
    auto& widgetB = row.emplace<FocusProbe>();
    auto& widgetC = row.emplace<FocusProbe>();
    s.frame(320.f, 100.f);

    s.c.focus(&widgetA);
    check(s.c.focused() == &widgetA);
    check(widgetA.focusTrueCount == 1);

    widgetA.hook = [&](bool focused) {
        if (!focused) s.c.focus(&widgetC);
    };

    s.c.focus(&widgetB);

    check(widgetA.focusFalseCount == 1);
    check(!widgetA.states.focused);
    check(widgetB.focusTrueCount == 0);
    check(widgetB.focusFalseCount == 0);
    check(!widgetB.states.focused);
    check(widgetC.focusTrueCount == 1);
    check(widgetC.focusFalseCount == 0);
    check(widgetC.states.focused);
    check(s.c.focused() == &widgetC);
}

// --- U1d: OverlayStack dead/hidden top layer, close() focus theft, FocusEvent{false} ---

void testU1dOverlayHiddenAndDeadTopLayer(const gfx::FontFace& face) {
    Scene s(face);
    auto& bg = s.root.emplace<Button>("Background");
    int bgClicks = 0;
    s.root.keep(bg.clicked.connect([&] { ++bgClicks; }));
    s.frame(480.f, 320.f);

    auto m1 = std::make_unique<ModalDialog>("Modal 1");
    auto& btn1 = m1->buttonBar.emplace<Button>("Apply", ButtonVariant::Primary);
    int modal1Clicks = 0;
    s.root.keep(btn1.clicked.connect([&] { ++modal1Clicks; }));
    auto& modal1 = s.root.push(std::move(m1), s.c);

    auto m2 = std::make_unique<ModalDialog>("Modal 2");
    auto& modal2 = s.root.push(std::move(m2), s.c);
    s.frame(480.f, 320.f);

    // Hiding top modal 2 must allow clicks to reach modal 1 underneath.
    modal2.visible = false;
    s.frame(480.f, 320.f);
    s.click(btn1);
    check(modal1Clicks == 1);

    // Externally removing top modal 3 must also fall back to live visible modal 1.
    auto m3 = std::make_unique<ModalDialog>("Modal 3");
    auto& modal3 = s.root.push(std::move(m3), s.c);
    s.frame(480.f, 320.f);
    (void)s.root.take(modal3);
    s.frame(480.f, 320.f);

    check(s.root.top() == &modal1);
    check(s.root.focusScope() == &modal1);
    s.click(btn1);
    check(modal1Clicks == 2);
    check(bgClicks == 0);
}

void testU1dOverlayCloseFocusChain(const gfx::FontFace& face) {
    Scene s(face);
    auto& bg = s.root.emplace<Button>("Background");
    s.frame(480.f, 320.f);
    s.c.focus(&bg);
    check(s.c.focused() == &bg);

    auto m1 = std::make_unique<ModalDialog>("Step 1");
    auto& modal1 = static_cast<ModalDialog&>(s.root.push(std::move(m1), s.c));
    Button* modal2Btn = nullptr;
    Widget* modal2Ptr = nullptr;
    s.root.keep(modal1.finished.connect([&](bool) {
        auto m2 = std::make_unique<ModalDialog>("Step 2");
        auto& ok = m2->buttonBar.emplace<Button>("Continue", ButtonVariant::Primary);
        modal2Btn = &ok;
        modal2Ptr = &s.root.push(std::move(m2), s.c);
        s.c.focus(&ok);
    }));
    s.frame(480.f, 320.f);

    check(s.root.close(s.c));
    check(modal2Ptr != nullptr);
    check(modal2Btn != nullptr);
    check(s.root.top() == modal2Ptr);
    check(s.c.focused() == modal2Btn);
    check(s.c.focused() != &bg);
}

void testU1dFocusLossDismissesPopup(const gfx::FontFace& face) {
    Scene s(face);
    auto& anchorBtn = s.root.emplace<Button>("Menu");
    s.frame(480.f, 320.f);

    auto popup = std::make_unique<PopupMenu>();
    popup->addItem("open", "Open");
    popup->addItem("save", "Save");
    bool dismissed = false;
    s.root.keep(popup->dismissed.connect([&] { dismissed = true; }));
    s.root.push(std::move(popup), s.c, anchorBtn.bounds);
    s.frame(480.f, 320.f);

    check(s.root.top() != nullptr);
    check(!dismissed);

    s.send(window::FocusEvent{false});
    check(dismissed);
    check(s.root.top() == nullptr);
}

// --- U1e: Background hover suppressed mid-drag & cross-widget multi-click reset ---

void testU1eBackgroundHoverSuppressedMidDrag(const gfx::FontFace& face) {
    Scene s(face);
    auto& col = s.root.emplace<FlexBox>(Direction::Column, 12.f, 12.f);
    auto& slider = col.emplace<Slider>(0.f, 100.f, 25.f);
    slider.preferred = {200.f, 28.f};
    auto& neighbor = col.emplace<Button>("Neighbor");
    neighbor.tooltip = "Background tooltip";
    s.frame(320.f, 160.f);

    const auto sPt = centerOf(slider.bounds);
    const auto nPt = centerOf(neighbor.bounds);

    s.send(makeButton(sPt.x, sPt.y, MouseButton::Left, true));
    check(s.c.captured() == &slider);

    s.send(makeMove(nPt.x, nPt.y));
    check(!neighbor.hovered);
    check(s.c.hovered() != &neighbor);
    check(s.c.captured() == &slider);

    s.send(makeButton(nPt.x, nPt.y, MouseButton::Left, false));
    check(s.c.captured() == nullptr);
}

void testU1eCrossWidgetMultiClickReset(const gfx::FontFace& face) {
    HeadlessEventLoop loop;
    Scene s(face, &loop);
    auto& row = s.root.emplace<FlexBox>(Direction::Row, 0.f, 8.f);
    auto& btnA = row.emplace<ClickCountButton>("Button A");
    auto& btnB = row.emplace<ClickCountButton>("Button B");
    s.frame(320.f, 100.f);

    s.click(btnA, MouseButton::Left, 1);
    check(btnA.lastPressClickCount == 1);

    loop.advance(Clock::Time{50});
    s.click(btnB, MouseButton::Left, 2);
    check(btnB.lastPressClickCount == 1);

    // Same-widget double-click still delivers clickCount == 2.
    loop.advance(Clock::Time{500});
    s.click(btnB, MouseButton::Left, 1);
    check(btnB.lastPressClickCount == 1);
    loop.advance(Clock::Time{50});
    s.click(btnB, MouseButton::Left, 2);
    check(btnB.lastPressClickCount == 2);
}

// --- U2a: LineEdit AltGr, Ctrl+Shift+C, empty Ctrl+C, password IME/undo, ToolBar UTF-8 ---

void testU2aLineEditAltGrShiftCopyEmptyCopy(const gfx::FontFace& face) {
    Scene s(face);
    auto& edit = s.root.emplace<LineEdit>("hello world");
    int shortcutFired = 0;
    s.c.shortcut(Key::C, window::ModCtrl | window::ModShift, [&] { ++shortcutFired; });
    s.frame(320.f, 100.f);

    s.c.focus(&edit);
    edit.select(6, 11);
    check(edit.selectedText() == "world");
    s.c.copy("sentinel");

    // AltGr (ModCtrl | ModAlt) must not trigger Ctrl+X cut or Ctrl+A select-all.
    s.send(makeKey(Key::X, window::ModCtrl | window::ModAlt));
    check(edit.text() == "hello world");
    check(edit.selectedText() == "world");
    check(s.c.paste() == "sentinel");

    s.send(makeKey(Key::A, window::ModCtrl | window::ModAlt));
    check(edit.selectedText() == "world");
    check(edit.anchor() == 6u);
    check(edit.cursor() == 11u);

    // Ctrl+Shift+C must return false from LineEdit::onKey and bubble to app shortcuts.
    const auto ctrlShiftC = makeKey(Key::C, window::ModCtrl | window::ModShift);
    check(!edit.onKey(ctrlShiftC, s.c));
    check(s.send(ctrlShiftC));
    check(shortcutFired == 1);
    check(s.c.paste() == "sentinel");

    // Empty-selection Ctrl+C must preserve existing clipboard contents.
    s.c.copy("keep-me");
    edit.select(5, 5);
    check(edit.anchor() == edit.cursor());
    s.send(makeKey(Key::C, window::ModCtrl));
    check(s.c.paste() == "keep-me");
}

void testU2aPasswordImeAndUndoSafety(const gfx::FontFace& face) {
    Scene s(face);
    auto& edit = s.root.emplace<LineEdit>();
    edit.passwordMode = true;
    s.frame(320.f, 100.f);
    s.c.focus(&edit);

    s.send(window::TextInputEvent{"secret"});
    check(edit.text() == "secret");

    check(!s.send(window::ImePreeditEvent{"pre", 0, 3}));
    check(edit.preedit().empty());

    s.send(makeKey(Key::A, window::ModCtrl));
    s.send(makeKey(Key::Backspace));
    check(edit.text().empty());

    s.send(makeKey(Key::Z, window::ModCtrl));
    check(edit.text().empty());
}

void testU2aToolBarMultibyteFallbackGlyph(const gfx::FontFace& face) {
    check(face.glyphId(0x00D6) != 0);
    check(face.glyphId(0xFFFD) == 0);

    ActionRegistry registry;
    Action openAction;
    openAction.id = "file.open";
    openAction.label = "\xC3\x96" "ffnen";
    registry.registerAction(std::move(openAction));

    Scene s(face);
    auto& bar = s.root.emplace<ToolBar>(&registry);
    bar.addAction("file.open");
    s.frame(320.f, 80.f);

    check(s.c.glyphs.missingGlyphs == 0u);
    check(countGlyphMasks(s.list) >= 1u);

    Action cjkAction;
    cjkAction.id = "settings";
    cjkAction.label = "\xE8\xA8\xAD\xE5\xAE\x9A";
    registry.registerAction(std::move(cjkAction));
    bar.addAction("settings");
    s.frame(320.f, 80.f);
    assertCleanDrawList(s.list);
}

// --- U3a: ScrollArea::measure(+inf), nested Shift+Wheel/diagonal, SpinBox wheel, RenderFrame ---

void testU3aScrollAreaMeasureInfInFlexBox(const gfx::FontFace& face) {
    Scene s(face);
    auto& row = s.root.emplace<FlexBox>(Direction::Row, 8.f, 8.f);
    auto& scroll = row.emplace<ScrollArea>();
    auto& content = scroll.emplace<Widget>();
    content.preferred = {120.f, 400.f};
    auto& sibling = row.emplace<Button>("Side");
    s.frame(400.f, 200.f);

    const float inf = std::numeric_limits<float>::infinity();
    const SizeF measured = row.measure(inf, 200.f);
    check(allFinite({measured.width, measured.height}));
    check(measured.width >= 120.f);

    row.arrange({0.f, 0.f, measured.width, measured.height});
    assertValidBoundsTree(row);
    check(sibling.bounds.width > 0.f);

    const SizeF unconstrained = row.measure(inf, inf);
    check(allFinite({unconstrained.width, unconstrained.height}));
}

void testU3aNestedScrollShiftWheelAndDiagonal(const gfx::FontFace& face) {
    Scene s(face);
    auto& outer = s.root.emplace<ScrollArea>();
    outer.horizontalPolicy = ScrollArea::ScrollPolicy::Auto;
    outer.verticalPolicy = ScrollArea::ScrollPolicy::Never;

    auto& strip = outer.emplace<FlexBox>(Direction::Row, 0.f, 0.f);
    strip.preferred = {800.f, 200.f};

    auto& inner = strip.emplace<ScrollArea>();
    inner.verticalPolicy = ScrollArea::ScrollPolicy::Auto;
    inner.horizontalPolicy = ScrollArea::ScrollPolicy::Never;
    inner.preferred = {200.f, 200.f};
    auto& tall = inner.emplace<Widget>();
    tall.preferred = {180.f, 800.f};

    auto& filler = strip.emplace<Widget>();
    filler.preferred = {600.f, 200.f};

    s.frame(300.f, 200.f);
    check(outer.maximumX() > 100.f);
    check(outer.maximum() == 0.f);
    check(inner.maximum() > 100.f);
    check(inner.maximumX() == 0.f);

    const auto pt = centerOf(inner.bounds);

    // Shift+Wheel over vertical-only inner area must chain to outer horizontal area.
    s.send(makeScroll(pt.x, pt.y, 0.f, 48.f, window::ModShift));
    check(outer.offsetX() > 0.f);
    check(inner.offset() == 0.f);

    // Diagonal scroll must let inner consume Y and chain X to outer horizontal area.
    outer.scrollToX(0.f);
    inner.scrollTo(0.f);
    s.send(makeScroll(pt.x, pt.y, 40.f, 40.f, window::ModNone));
    check(inner.offset() > 0.f);
    check(outer.offsetX() > 0.f);
}

void testIndependentSpinWheels(const gfx::FontFace& face) {
    Scene s(face);
    SpinBox left(0, 100, 50);
    SpinBox right(0, 100, 50);
    auto wheel = [&](SpinBox& spin, float delta) {
        check(spin.onScroll(makeScroll(0, 0, 0, delta), s.c));
    };
    wheel(left, -8);
    wheel(right, -8);
    check(left.value() == 50 && right.value() == 50);
    left.onCancel();
    wheel(left, -4);
    wheel(right, -4);
    check(left.value() == 50 && right.value() == 51);
    wheel(left, 8);
    wheel(left, 4);
    check(left.value() == 49);
    wheel(left, -std::numeric_limits<float>::max());
    check(left.value() == left.max);
}

void testU3aSpinBoxWheelFocusAndAccumulator(const gfx::FontFace& face) {
    Scene s(face);
    auto& scroll = s.root.emplace<ScrollArea>();
    scroll.verticalPolicy = ScrollArea::ScrollPolicy::Auto;
    auto& col = scroll.emplace<FlexBox>(Direction::Column, 8.f, 8.f);
    auto& spin = col.emplace<SpinBox>(0.0, 100.0, 50.0, 1.0, 0);
    auto& spacer = col.emplace<Widget>();
    spacer.preferred = {200.f, 600.f};
    s.frame(300.f, 200.f);

    check(scroll.maximum() > 100.f);
    check(!spin.states.focused);

    // Unfocused SpinBox must not hijack wheel events; small delta bubbles to ScrollArea.
    const auto pt = centerOf(spin.bounds);
    s.send(makeScroll(pt.x, pt.y, 0.f, 2.0f));
    check(spin.value() == 50.0);
    check(scroll.offset() > 0.f);

    // Even when focused, a tiny trackpad delta must accumulate instead of stepping immediately.
    scroll.scrollTo(0.f);
    s.c.focus(&spin);
    const auto focusedPt = centerOf(spin.bounds);
    s.send(makeScroll(focusedPt.x, focusedPt.y, 0.f, -2.0f));
    check(spin.value() == 50.0);

    s.send(makeScroll(focusedPt.x, focusedPt.y, 0.f, -48.f));
    check(spin.value() > 50.0);
}

void testU3aRenderFrameNanAndZero(const gfx::FontFace& face) {
    Scene s(face);
    auto& col = s.root.emplace<FlexBox>(Direction::Column, 6.f, 6.f);
    auto& btn = col.emplace<Button>("Action", ButtonVariant::Ghost);
    btn.states.selected = true;
    btn.tooltip = "Action tip";
    col.emplace<ToggleSwitch>("Feature", true);
    col.emplace<ComboBox>(std::vector<std::string>{"Alpha", "Beta"}, 0);
    col.emplace<SpinBox>(0.0, 100.0, 25.0, 1.0, 0);

    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();

    s.frame(nan, -50.0f, 1.0f);
    assertCleanDrawList(s.list);
    assertValidBoundsTree(s.root);

    s.frame(0.0f, 0.0f, 1.0f);
    assertCleanDrawList(s.list);
    assertValidBoundsTree(s.root);

    s.frame(12.0f, 12.0f, 1.0f);
    assertCleanDrawList(s.list);
    assertValidBoundsTree(s.root);

    s.frame(inf, nan, 1.0f);
    assertCleanDrawList(s.list);
    assertValidBoundsTree(s.root);
}

// --- U4: dbus_wire multi-address DBUS_SESSION_BUS_ADDRESS parsing resilience ---

void testU4DbusMultiAddressParsing(const gfx::FontFace&) {
    const auto a1 = a11y::dbus::parseUnixAddress("unix:path=%ZZ;unix:path=/tmp/good.sock");
    check(a1.has_value());
    check(!a1->abstract);
    check(a1->name == "/tmp/good.sock");

    const auto a2 = a11y::dbus::parseUnixAddress("unix:abstract=%00;unix:path=/tmp/good.sock");
    check(a2.has_value());
    check(!a2->abstract);
    check(a2->name == "/tmp/good.sock");

    const auto a3 = a11y::dbus::parseUnixAddress("unix:path=;unix:abstract=good_bus");
    check(a3.has_value());
    check(a3->abstract);
    check(a3->name == "good_bus");

    const auto a4 = a11y::dbus::parseUnixAddress("unix:bad=%ZZ;unix:path=/tmp/good.sock");
    check(a4.has_value());
    check(!a4->abstract);
    check(a4->name == "/tmp/good.sock");

    check(!a11y::dbus::parseUnixAddress("unix:path=%ZZ;unix:abstract=%00").has_value());
}

// --- U1b + U1d clamp UB: Re-entrancy UAF & std::clamp UB tests ---

void testU1bBreadcrumbReentrantSetItems(const gfx::FontFace& face) {
    Scene s(face);
    auto& col = s.root.emplace<FlexBox>(Direction::Column, 6.f, 6.f);
    auto& crumbs = col.emplace<Breadcrumb>();
    crumbs.semanticId = "nav";
    crumbs.setItems({"Home", "Projects", "Nuski"});
    s.frame(400.f, 100.f);

    auto* item2 = crumbs.find("nav/item_2");
    check(item2 != nullptr);
    WeakRef<Widget> item2Ref(*item2);
    bool aliveOnStack = false;
    std::size_t clickedIdx = 999;
    col.keep(crumbs.itemClicked.connect([&](std::size_t idx) {
        clickedIdx = idx;
        crumbs.setItems({"Home"});
        aliveOnStack = item2Ref.alive();
    }));

    const auto pt = centerOf(item2->bounds);
    s.send(makeButton(pt.x, pt.y, MouseButton::Left, true));
    const bool releaseHandled = s.send(makeButton(pt.x, pt.y, MouseButton::Left, false));

    check(clickedIdx == 2u);
    check(aliveOnStack);
    check(releaseHandled);

    s.frame(400.f, 100.f);
    check(!item2Ref.alive());
    check(crumbs.items().size() == 1u);
    check(crumbs.items()[0] == "Home");
}

void testU1dOverlayPositionClampNonZeroOrigin(const gfx::FontFace& face) {
    Scene s(face);
    // In IEEE-754 float32, (100.0f + 200.3f) - 200.3f < 100.0f and (200.0f + 80.3f) - 80.3f < 200.0f.
    const RectF area{100.0f, 200.0f, 200.3f, 80.3f};
    s.frame(480.f, 320.f);

    auto popup = std::make_unique<PopupMenu>();
    popup->minimumWidth = 320.0f;
    for (int i = 0; i < 6; ++i) {
        popup->addItem("item" + std::to_string(i), "Wide Popup Menu Entry " + std::to_string(i));
    }
    s.root.arrange(area);

    const RectF anchor{260.0f, 290.0f, 50.0f, 20.0f};
    auto& pushed = s.root.push(std::move(popup), s.c, anchor);
    s.root.arrange(area);

    check(allFinite({pushed.bounds.x, pushed.bounds.y, pushed.bounds.width, pushed.bounds.height}));
    check(pushed.bounds.x >= area.x);
    check(pushed.bounds.y >= area.y);
    check(pushed.bounds.width <= area.width);
    check(pushed.bounds.height <= area.height);
}

void testU1bBlurDestroysHitTarget(const gfx::FontFace& face) {
    Scene s(face);
    auto& row = s.root.emplace<FlexBox>(Direction::Row, 8.f, 8.f);
    auto& widgetA = row.emplace<FocusProbe>();
    auto& widgetB = row.emplace<Button>("Target");
    int bClicks = 0;
    row.keep(widgetB.clicked.connect([&] { ++bClicks; }));
    s.frame(320.f, 100.f);

    s.c.focus(&widgetA);
    check(s.c.focused() == &widgetA);

    WeakRef<Widget> bRef(widgetB);
    const RectF bRect = widgetB.bounds;
    widgetA.hook = [&](bool focused) {
        if (!focused) {
            bRef.invoke([&](Widget& target) { (void)row.take(target); });
        }
    };

    const auto pt = centerOf(bRect);
    s.send(makeButton(pt.x, pt.y, MouseButton::Left, true));
    s.send(makeButton(pt.x, pt.y, MouseButton::Left, false));

    check(!bRef.alive());
    check(bClicks == 0);
    check(s.c.captured() == nullptr);
}

void testU1bToggleSelfDestruct(const gfx::FontFace& face) {
    Scene s(face);
    auto& col = s.root.emplace<FlexBox>(Direction::Column, 8.f, 8.f);
    auto& toggle = col.emplace<ToggleSwitch>("Self-destruct", false);
    WeakRef<ToggleSwitch> toggleRef(toggle);
    int toggledCalls = 0;
    int clickedCalls = 0;
    col.keep(toggle.toggled.connect([&](bool) {
        ++toggledCalls;
        toggleRef.invoke([&](ToggleSwitch& target) { (void)col.take(target); });
    }));
    col.keep(toggle.clicked.connect([&] { ++clickedCalls; }));
    s.frame(320.f, 100.f);

    s.click(toggle);
    check(toggledCalls == 1);
    check(!toggleRef.alive());
    check(clickedCalls == 0);
}

void testU1bRadioSiblingMutation(const gfx::FontFace& face) {
    Scene s(face);
    auto& col = s.root.emplace<FlexBox>(Direction::Column, 4.f, 4.f);
    auto& r1 = col.emplace<RadioButton>("One", "grp", true);
    auto& r2 = col.emplace<RadioButton>("Two", "grp", false);
    auto& r3 = col.emplace<RadioButton>("Three", "grp", false);
    WeakRef<RadioButton> r3Ref(r3);
    col.keep(r1.toggled.connect([&](bool checked) {
        if (!checked) mutateRadioSiblings(col, r3Ref);
    }));
    s.frame(320.f, 200.f);

    s.click(r2);
    check(!r1.states.checked);
    check(r2.states.checked);
    check(!r3Ref.alive());
    check(col.children().size() == 34u);
}

struct TestCase {
    std::string_view name;
    void (*fn)(const gfx::FontFace&);
};

void runCase(const TestCase& tc, const gfx::FontFace& face, std::string_view filter,
             int& failures) {
    if (!filter.empty() && tc.name.find(filter) == std::string_view::npos) return;
    try {
        tc.fn(face);
    } catch (const std::exception& e) {
        std::cerr << "FAIL " << tc.name << ": " << e.what() << '\n';
        ++failures;
    }
}

} // namespace

int main(int argc, char** argv) {
    const auto face = gfx::FontFace::loadFile(NUSKI_TEST_FONT);
    if (!face) {
        std::cerr << "Failed to load test font: " << NUSKI_TEST_FONT << '\n';
        return 1;
    }
    const std::string_view filter = argc > 1 ? std::string_view(argv[1]) : std::string_view{};
    const TestCase tests[]{
        {"U1aMouseChordCapture", testU1aMouseChordCapture},
        {"U1cFocusReentrancy", testU1cFocusReentrancy},
        {"U1dOverlayHiddenAndDeadTopLayer", testU1dOverlayHiddenAndDeadTopLayer},
        {"U1dOverlayCloseFocusChain", testU1dOverlayCloseFocusChain},
        {"U1dFocusLossDismissesPopup", testU1dFocusLossDismissesPopup},
        {"U1eBackgroundHoverSuppressedMidDrag", testU1eBackgroundHoverSuppressedMidDrag},
        {"U1eCrossWidgetMultiClickReset", testU1eCrossWidgetMultiClickReset},
        {"U2aLineEditAltGrShiftCopyEmptyCopy", testU2aLineEditAltGrShiftCopyEmptyCopy},
        {"U2aPasswordImeAndUndoSafety", testU2aPasswordImeAndUndoSafety},
        {"U2aToolBarMultibyteFallbackGlyph", testU2aToolBarMultibyteFallbackGlyph},
        {"U3aScrollAreaMeasureInfInFlexBox", testU3aScrollAreaMeasureInfInFlexBox},
        {"U3aNestedScrollShiftWheelAndDiagonal", testU3aNestedScrollShiftWheelAndDiagonal},
        {"U3aSpinBoxWheelFocusAndAccumulator", testU3aSpinBoxWheelFocusAndAccumulator},
        {"independentSpinWheels", testIndependentSpinWheels},
        {"U3aRenderFrameNanAndZero", testU3aRenderFrameNanAndZero},
        {"U4DbusMultiAddressParsing", testU4DbusMultiAddressParsing},
        {"U1bBreadcrumbReentrantSetItems", testU1bBreadcrumbReentrantSetItems},
        {"U1dOverlayPositionClampNonZeroOrigin", testU1dOverlayPositionClampNonZeroOrigin},
        {"U1bBlurDestroysHitTarget", testU1bBlurDestroysHitTarget},
        {"U1bToggleSelfDestruct", testU1bToggleSelfDestruct},
        {"U1bRadioSiblingMutation", testU1bRadioSiblingMutation},
    };
    int failures = 0;
    for (const auto& tc : tests) runCase(tc, *face, filter, failures);
    return failures == 0 ? 0 : 1;
}
